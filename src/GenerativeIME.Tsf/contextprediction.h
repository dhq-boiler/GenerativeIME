#pragma once

#include <algorithm>
#include <cmath>
#include <numeric>
#include <string>
#include <vector>

namespace contextprediction
{
inline constexpr size_t kPoolSize = 32;
inline constexpr size_t kVisibleSize = 9;
inline constexpr size_t kMinContext = 40;
inline constexpr unsigned kDelayMs = 250;

inline bool HasContext(size_t contextLength, size_t vocabularySize)
{
    return contextLength >= kMinContext && vocabularySize >= 3;
}

inline size_t ContextLength(const std::wstring& document, const std::wstring& history)
{
    const std::wstring marker = L"〔入力位置〕";
    const auto count = document.find(marker) == std::wstring::npos ? document.size() : document.size() - marker.size();
    return (std::max)(count, history.size());
}

inline std::vector<size_t> Order(size_t count, const std::vector<double>& scores,
                                 const std::vector<size_t>& characterCounts)
{
    std::vector<size_t> order(count);
    std::iota(order.begin(), order.end(), size_t{0});
    if (scores.size() < 2 || scores.size() > count || characterCounts.size() != scores.size()) return order;
    for (size_t i = 0; i < scores.size(); ++i)
        if (!std::isfinite(scores[i]) || characterCounts[i] == 0) return order;
    // Token averages reward fragmented spellings. Character length treats
    // same-length homophones alike without always preferring short completions.
    std::stable_sort(order.begin(), order.begin() + scores.size(), [&](size_t a, size_t b) {
        return scores[a] / characterCounts[a] > scores[b] / characterCounts[b];
    });
    return order;
}
}
