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
    const bool meanSupports = spanScores[winner] / tokenCounts[winner] + winnerBonus >
                              spanScores[0] / tokenCounts[0] + headBonus;
    return sumSupports || meanSupports ? ranked : candidates;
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
