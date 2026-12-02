#pragma once

#include "contextranking.h"
#include "mecabanalyzer.h"

namespace continuationranking
{
inline constexpr size_t kCandidateLimit = 16;
inline constexpr ULONGLONG kMaximumAgeMs = 1000;
inline constexpr double kMinimumImprovement = 1.0;

inline bool IsKanaAlternative(const std::wstring& candidate, const std::wstring& reading)
{
    if (reading.size() < 2 || candidate.size() != reading.size()) return false;
    std::wstring katakana = reading;
    for (auto& c : katakana)
    {
        if (c >= 0x3041 && c <= 0x3096) c += 0x60;
        else if (c != L'ー') return false;
    }
    if (candidate == katakana) return true;
    if (candidate != reading) return false;
    const auto* analyzer = MecabAnalyzer::GetGlobal();
    if (!analyzer || !analyzer->IsReady()) return false;
    const auto parts = analyzer->Analyze(candidate);
    std::wstring covered;
    bool negative = false;
    for (const auto& m : parts)
    {
        covered += m.surface;
        if (m.pos == L"形容詞" && m.lemma == L"無い") negative = true;
        else if (m.pos != L"助詞" && m.pos != L"助動詞") return false;
    }
    return negative && covered == candidate;
}

inline std::wstring Previous(const std::wstring& document)
{
    const auto marker = document.find(L"〔入力位置〕");
    if (marker == std::wstring::npos) return {};
    const size_t start = marker > 60 ? marker - 60 : 0;
    return document.substr(start, marker - start);
}

inline std::vector<std::wstring> Reorder(const std::vector<std::wstring>& words,
                                        const std::vector<double>& scores,
                                        const std::wstring& learned = L"",
                                        const std::wstring& reading = L"")
{
    if (scores.size() < 2 || scores.size() > words.size() ||
        !std::all_of(scores.begin(), scores.end(), [](double value) { return std::isfinite(value); })) return words;
    auto adjusted = scores;
    for (size_t i = 0; i < scores.size(); ++i)
        if (!learned.empty() && words[i] == learned) adjusted[i] += contextranking::kLegacyLearningBonus;
    const auto winner = static_cast<size_t>(std::max_element(adjusted.begin(), adjusted.end()) - adjusted.begin());
    if (winner == 0 || adjusted[winner] - adjusted[0] < kMinimumImprovement) return words;
    const auto hasKanji = [](const std::wstring& word) {
        return std::any_of(word.begin(), word.end(), [](wchar_t c) { return c >= 0x4e00 && c <= 0x9fff; });
    };
    // General kana nouns and Latin spellings remain protected from script priors.
    if (hasKanji(words[0]) && !hasKanji(words[winner]) &&
        !IsKanaAlternative(words[winner], reading)) return words;
    const std::vector<std::wstring> prefix(words.begin(), words.begin() + scores.size());
    auto result = contextranking::Reorder(prefix, adjusted, L"");
    result.insert(result.end(), words.begin() + scores.size(), words.end());
    return result;
}
}
