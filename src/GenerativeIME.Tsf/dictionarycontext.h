#pragma once

#include "mecabanalyzer.h"
#include "skkdictionary.h"
#include <algorithm>
#include <string>
#include <vector>

namespace dictionarycontext
{
inline bool IsKanjiWord(const std::wstring& text)
{
    return !text.empty() && std::all_of(text.begin(), text.end(), [](wchar_t c) {
        return c >= 0x4e00 && c <= 0x9fff;
    });
}

struct Prefix { std::wstring surface; std::wstring reading; };

// Only complete adjacent noun morphemes may supply a compound prefix.
// Do not cross particles, punctuation, kana or an unknown pronunciation.
inline std::vector<Prefix> NounPrefixes(const std::vector<MecabMorpheme>& morphemes)
{
    std::vector<Prefix> result;
    Prefix prefix;
    for (auto i = morphemes.rbegin(); i != morphemes.rend(); ++i)
    {
        if (i->pos != L"名詞" || !IsKanjiWord(i->surface) || i->pronunciation.empty()) break;
        if (prefix.surface.size() + i->surface.size() > 12 ||
            prefix.reading.size() + i->pronunciation.size() > 24) break;
        prefix.surface = i->surface + prefix.surface;
        prefix.reading = i->pronunciation + prefix.reading;
        result.push_back(prefix);
    }
    return result;
}

// Conflicting dictionary evidence abstains. A match must cover the complete
// prefix and candidate; substrings and synthesized okuri entries do not count.
template<class Lookup>
inline std::wstring UniqueCandidate(const std::wstring& reading,
    const std::vector<std::wstring>& candidates, const std::vector<Prefix>& prefixes,
    Lookup lookup)
{
    std::wstring preferred;
    for (const auto& prefix : prefixes)
    {
        const auto entries = lookup(prefix.reading + reading);
        for (size_t i = 0; i < candidates.size() && i < 32; ++i)
        {
            const auto& candidate = candidates[i];
            if (!IsKanjiWord(candidate)) continue;
            if (std::find(entries.begin(), entries.end(), prefix.surface + candidate) == entries.end()) continue;
            if (!preferred.empty() && preferred != candidate) return {};
            preferred = candidate;
        }
    }
    return preferred;
}

inline std::wstring PreferredCandidate(const std::wstring& prev, const std::wstring& reading,
    const std::vector<std::wstring>& candidates, const MecabAnalyzer* analyzer,
    const SkkDictionary* dictionary)
{
    if (!analyzer || !analyzer->IsReady() || !dictionary || !dictionary->IsLoaded() ||
        reading.size() < 2 || reading.size() > 16 || candidates.size() < 2 ||
        dictionary->IsUserDictReading(reading)) return {};
    return UniqueCandidate(reading, candidates, NounPrefixes(analyzer->Analyze(prev)),
        [dictionary](const std::wstring& key) {
            return dictionary->HasDirectEntry(key) ? dictionary->Lookup(key) : std::vector<std::wstring>{};
        });
}

inline std::vector<std::wstring> Promote(const std::vector<std::wstring>& candidates,
                                        const std::wstring& preferred)
{
    auto result = candidates;
    if (preferred.empty()) return result;
    auto found = std::find(result.begin(), result.end(), preferred);
    if (found != result.end()) std::rotate(result.begin(), found, found + 1);
    return result;
}
}
