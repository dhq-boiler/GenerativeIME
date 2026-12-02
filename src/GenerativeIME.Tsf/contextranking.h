#pragma once

#include <algorithm>
#include <cmath>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

namespace contextranking
{
// Legacy commits do not distinguish correction from passive acceptance.
// This provisional log-score bonus is bounded: context can always beat it.
inline constexpr double kLegacyLearningBonus = 0.25;

// Prefer Japanese loanword spellings over Latin alternatives. Only exchange
// katakana/Latin slots: kanji, hiragana, symbols and their positions survive.
inline std::vector<std::wstring> PreferKatakana(const std::vector<std::wstring>& candidates)
{
    auto isKatakana = [](const std::wstring& word) {
        bool hasLetter = false;
        for (wchar_t ch : word)
        {
            if ((ch >= 0x30a1 && ch <= 0x30fa) || (ch >= 0xff66 && ch <= 0xff9d && ch != 0xff70))
                hasLetter = true;
            else if (ch != 0x30fc && ch != 0x30fb && ch != 0xff70 && ch != 0xff9e && ch != 0xff9f)
                return false;
        }
        return hasLetter;
    };
    auto isLatin = [](const std::wstring& word) {
        bool hasLetter = false;
        for (wchar_t ch : word)
        {
            if ((ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') ||
                (ch >= 0xff21 && ch <= 0xff3a) || (ch >= 0xff41 && ch <= 0xff5a))
                hasLetter = true;
            else if (!((ch >= L'0' && ch <= L'9') || (ch >= 0xff10 && ch <= 0xff19) ||
                       ch == L' ' || ch == L'-' || ch == L'\'' || ch == L'.'))
                return false;
        }
        return hasLetter;
    };
    std::vector<size_t> slots;
    std::vector<std::wstring> words;
    for (size_t i = 0; i < candidates.size(); ++i)
        if (isKatakana(candidates[i]) || isLatin(candidates[i]))
        {
            slots.push_back(i);
            words.push_back(candidates[i]);
        }
    std::stable_partition(words.begin(), words.end(), isKatakana);
    auto result = candidates;
    for (size_t i = 0; i < slots.size(); ++i) result[slots[i]] = std::move(words[i]);
    return result;
}

inline std::vector<std::wstring> Reorder(
    const std::vector<std::wstring>& candidates, std::vector<double> scores,
    const std::wstring& learned)
{
    if (scores.size() != candidates.size() ||
        !std::all_of(scores.begin(), scores.end(), [](double s) { return std::isfinite(s); }))
        return candidates;
    for (size_t i = 0; i < candidates.size(); ++i)
        if (!learned.empty() && candidates[i] == learned) scores[i] += kLegacyLearningBonus;
    std::vector<size_t> order(candidates.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&scores](size_t a, size_t b) { return scores[a] > scores[b]; });
    std::vector<std::wstring> result;
    result.reserve(candidates.size());
    for (size_t i : order) result.push_back(candidates[i]);
    return result;
}

// Require independent evidence with the entire candidate hidden before
// replacing the dictionary/learning head. Sum and per-token mean are both
// checked: token counts differ, so either length treatment may support a move.
inline std::vector<std::wstring> ReorderConfirmed(
    const std::vector<std::wstring>& candidates, const std::vector<double>& scores,
    const std::wstring& learned, const std::vector<double>& spanScores,
    const std::vector<size_t>& tokenCounts)
{
    auto ranked = Reorder(candidates, scores, learned);
    if (ranked.empty() || ranked.front() == candidates.front()) return ranked;
    if (spanScores.size() != candidates.size() || tokenCounts.size() != candidates.size()) return candidates;
    for (size_t i = 0; i < candidates.size(); ++i)
        if (!std::isfinite(spanScores[i]) || tokenCounts[i] == 0) return candidates;
    const size_t winner = static_cast<size_t>(std::find(candidates.begin(), candidates.end(), ranked.front()) - candidates.begin());
    const double headBonus = candidates[0] == learned ? kLegacyLearningBonus : 0.0;
    const double winnerBonus = candidates[winner] == learned ? kLegacyLearningBonus : 0.0;
    const bool sumSupports = spanScores[winner] + winnerBonus > spanScores[0] + headBonus;
    const auto hasJapanese = [](const std::wstring& word) {
        return std::any_of(word.begin(), word.end(), [](wchar_t c) {
            return (c >= 0x3041 && c <= 0x30ff) || (c >= 0x4e00 && c <= 0x9fff) ||
                   (c >= 0xff66 && c <= 0xff9f);
        });
    };
    const bool latinWinner = std::any_of(candidates[winner].begin(), candidates[winner].end(), [](wchar_t c) {
        return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') ||
               (c >= 0xff21 && c <= 0xff3a) || (c >= 0xff41 && c <= 0xff5a);
    }) && !hasJapanese(candidates[winner]);
    // The Japanese MLM's Latin token prior is not evidence that the user wants
    // a chemical symbol or translation. Explicitly selected Latin heads survive.
    if (hasJapanese(candidates[0]) && latinWinner) return candidates;
    const bool kanaWinner = std::all_of(candidates[winner].begin(), candidates[winner].end(), [](wchar_t c) {
        return c >= 0x3041 && c <= 0x309f;
    });
    const bool kanjiHead = std::any_of(candidates[0].begin(), candidates[0].end(), [](wchar_t c) {
        return c >= 0x4e00 && c <= 0x9fff;
    });
    // Kana fallback splits into easy syllables; its mean alone can defeat a
    // correct lexical token even while the full masked spelling is less likely.
    if (kanjiHead && kanaWinner && !sumSupports) return candidates;
    const bool meanSupports = spanScores[winner] / tokenCounts[winner] + winnerBonus >
                              spanScores[0] / tokenCounts[0] + headBonus;
    return sumSupports || meanSupports ? ranked : candidates;
}

// Model scores reorder only the measured prefix. The final spelling preference
// also applies to unscored candidates so bounded inference cannot undo it.
inline std::vector<std::wstring> ReorderScoredPrefix(
    const std::vector<std::wstring>& candidates, const std::vector<double>& scores,
    const std::wstring& learned, const std::vector<double>& spanScores,
    const std::vector<size_t>& tokenCounts, bool requireConfirmation = true)
{
    if (scores.size() < 2 || scores.size() > candidates.size()) return PreferKatakana(candidates);
    const std::vector<std::wstring> prefix(candidates.begin(), candidates.begin() + scores.size());
    auto result = requireConfirmation ? ReorderConfirmed(prefix, scores, learned, spanScores, tokenCounts)
                                      : Reorder(prefix, scores, learned);
    result.insert(result.end(), candidates.begin() + scores.size(), candidates.end());
    return PreferKatakana(result);
}

// Short grammatical kana remain untouched. Two-kana lexical alternatives
// written entirely in kanji can still benefit from contextual disambiguation.
inline bool ShouldRank(const std::wstring& reading, const std::vector<std::wstring>& candidates)
{
    if (reading.size() >= 3) return true;
    if (reading.size() != 2) return false;
    size_t kanjiWords = 0;
    for (const auto& c : candidates)
        if (!c.empty() && std::all_of(c.begin(), c.end(), [](wchar_t ch) {
            return ch >= 0x4e00 && ch <= 0x9fff;
        })) ++kanjiWords;
    return kanjiWords >= 2;
}

inline std::pair<std::wstring, std::wstring> SentenceContext(std::wstring prev, std::wstring next)
{
    const auto before = prev.find_last_of(L"\r\n。！？!?");
    if (before != std::wstring::npos) prev.erase(0, before + 1);
    const auto after = next.find_first_of(L"\r\n。！？!?");
    if (after != std::wstring::npos) next.resize(after + 1);
    return {std::move(prev), std::move(next)};
}

inline std::pair<std::wstring, std::wstring> Context(
    const std::wstring& document, const std::wstring& recent)
{
    const std::wstring marker = L"〔入力位置〕";
    const auto pos = document.find(marker);
    std::wstring prev = pos == std::wstring::npos ? recent : document.substr(0, pos);
    std::wstring next = pos == std::wstring::npos ? L"" : document.substr(pos + marker.size());
    auto sentence = SentenceContext(std::move(prev), std::move(next));
    prev = std::move(sentence.first);
    next = std::move(sentence.second);
    // Keep inference bounded even for hosts exposing large document slices.
    if (prev.size() > 60) prev.erase(0, prev.size() - 60);
    if (next.size() > 40) next.resize(40);
    return {std::move(prev), std::move(next)};
}
}
