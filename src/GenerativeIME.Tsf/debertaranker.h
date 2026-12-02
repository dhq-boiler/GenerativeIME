#pragma once

#include <memory>
#include <string>
#include <vector>

// MLM-based re-ranker on top of MeCab/SKK candidates.
//
// Wraps a ku-nlp/deberta-v2-tiny-japanese ONNX model + its SentencePiece
// tokenizer. Given a candidate list and prev/next context (both in the
// user's committed surface form), returns a log-likelihood score per
// candidate — higher = more plausible under the LM. Callers reorder the
// candidate list themselves; ScoreCandidates never mutates anything and
// is safe to call concurrently from the async worker.
//
// Model / tokenizer files are looked up next to the IME DLL:
//   <dll_dir>\models\deberta-v2-tiny-ja\model.onnx
//   <dll_dir>\models\deberta-v2-tiny-ja\spm.model
// Missing / broken files degrade gracefully (IsReady() returns false and
// ScoreCandidates() returns an empty vector; the caller keeps the
// original order).
class DebertaRanker
{
public:
    // Process-wide singleton. First call lazily loads the model + spm on
    // the calling thread — expect ~50-100ms cold-load hit.
    static DebertaRanker* GetGlobal();

    bool IsReady() const;

    // Score candidates. Both context strings are in the user's committed
    // surface form (kanji + hiragana as it appears in the composition
    // string). `candidates` are the transliteration options for the
    // bunsetsu being ranked. Returns one score per candidate; empty on
    // any error or when IsReady() is false.
    std::vector<double> ScoreCandidates(
        const std::wstring& prevContext,
        const std::vector<std::wstring>& candidates,
        const std::wstring& nextContext,
        std::vector<double>* maskedSpanScores = nullptr,
        std::vector<size_t>* tokenCounts = nullptr);

    // Explicitly allow a scored prefix (at most 32 candidates / 128 passes).
    // The returned score count identifies that prefix. Callers must preserve
    // the unscored suffix; scores are never assigned to unexamined candidates.
    std::vector<double> ScoreCandidatePrefix(
        const std::wstring& prevContext,
        const std::vector<std::wstring>& candidates,
        const std::wstring& nextContext,
        std::vector<double>* maskedSpanScores = nullptr,
        std::vector<size_t>* tokenCounts = nullptr);

    // Non-copyable, non-movable.
    DebertaRanker(const DebertaRanker&) = delete;
    DebertaRanker& operator=(const DebertaRanker&) = delete;

private:
    friend class ContinuationRanker;
    DebertaRanker();
    ~DebertaRanker();

    std::vector<double> ScoreBounded(
        const std::wstring& prevContext, const std::vector<std::wstring>& candidates,
        const std::wstring& nextContext, std::vector<double>* maskedSpanScores,
        std::vector<size_t>* tokenCounts, bool allowPrefix);

    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

class ContinuationRanker
{
public:
    static void Warmup();
    static ContinuationRanker* GetGlobal();
    bool IsReady() const;
    std::vector<double> ScorePrefix(const std::wstring& previous,
                                    const std::vector<std::wstring>& candidates);

private:
    ContinuationRanker();
    ~ContinuationRanker();
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
