#pragma once
#include "contextranking.h"
#include "debertaranker.h"
#include <atomic>

namespace contextscoring
{
    inline bool ProtectedVerb(const std::wstring& left, const std::wstring& right)
    {
        return left.ends_with(L"を") && right.starts_with(L"する");
    }

    inline bool Eligible(const std::wstring& reading, const std::vector<std::wstring>& words,
                         const std::wstring& left, const std::wstring& right)
    {
        if (words.size() < 2 || !contextranking::ShouldRank(reading, words)) return false;
        const auto ctx = contextranking::SentenceContext(left, right);
        if (ctx.first.empty() && ctx.second.empty()) return false;
        // A short masked span does not establish whether a homophone can take an object.
        if (ProtectedVerb(ctx.first, ctx.second)) return false;
        auto lexical = [](const std::wstring& word) {
            return std::any_of(word.begin(), word.end(), [](wchar_t c) { return c >= L'一' && c <= L'龯'; });
        };
        return lexical(words.front()) && std::any_of(words.begin() + 1,
            words.begin() + (std::min)(size_t{12}, words.size()), lexical);
    }

    inline std::vector<std::wstring> Rank(DebertaRanker* model,
        const std::vector<std::wstring>& words, const std::wstring& learned,
        const std::wstring& left, const std::wstring& right, bool& scored)
    {
        scored = false;
        if (!model || !model->IsReady()) return contextranking::PreferKatakana(words);
        const auto ctx = contextranking::SentenceContext(left, right);
        const std::vector<std::wstring> prefix(words.begin(), words.begin() + (std::min)(size_t{12}, words.size()));
        std::vector<double> spans;
        std::vector<size_t> counts;
        const auto scores = model->ScoreCandidatePrefix(ctx.first, prefix, ctx.second, &spans, &counts);
        scored = scores.size() >= 2;
        auto ordered = contextranking::ReorderScoredPrefix(words, scores, learned, spans, counts);
        // A tail-only permutation can reset a candidate window without improving the proposal.
        if (ordered.empty() || ordered.front() == words.front()) return contextranking::PreferKatakana(words);
        return ordered;
    }

    inline std::vector<std::wstring> TryRank(const std::wstring& reading,
        const std::vector<std::wstring>& words, const std::wstring& learned,
        const std::wstring& left, const std::wstring& right, bool& scored)
    {
        scored = false;
        if (!Eligible(reading, words, left, right)) return contextranking::PreferKatakana(words);
        // Detached workers from consecutive keystrokes must not queue behind old inference.
        static std::atomic_flag busy = ATOMIC_FLAG_INIT;
        if (busy.test_and_set()) return contextranking::PreferKatakana(words);
        struct Release { ~Release() { busy.clear(); } } release;
        return Rank(DebertaRanker::GetGlobal(), words, learned, left, right, scored);
    }
}
