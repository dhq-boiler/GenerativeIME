#include "debertaranker.h"

#include "globals.h"

#include <windows.h>
#include <shlwapi.h>

#include <onnxruntime_cxx_api.h>
#include <sentencepiece_processor.h>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace
{
    // SentencePiece "▁" (U+2581) prefix, UTF-8 encoded. HF's DebertaV2Tokenizer
    // prepends this before running spm.Encode on the first (only, for JA) segment.
    // We mirror that so token ids match the Python reference in scripts/pll_score_deberta.py.
    constexpr const char* kSpmPrefix = "\xE2\x96\x81";

    // Special token ids for ku-nlp/deberta-v2-tiny-japanese
    // (see third_party/models/deberta-v2-tiny-ja/special_tokens_map.json).
    constexpr int64_t kClsId = 1;
    constexpr int64_t kSepId = 2;

    std::string ToUtf8(const std::wstring& w)
    {
        if (w.empty()) return {};
        int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        std::string s((size_t)n, '\0');
        ::WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
        return s;
    }

    // <dll_dir>\models\deberta-v2-tiny-ja
    std::wstring ResolveModelDir()
    {
        wchar_t dllPath[MAX_PATH] = {};
        if (::GetModuleFileNameW(g_hInst, dllPath, MAX_PATH) == 0) return {};
        ::PathRemoveFileSpecW(dllPath);
        std::wstring d = dllPath;
        d += L"\\models\\deberta-v2-tiny-ja";
        return d;
    }
}

struct DebertaRanker::Impl
{
    // Ort::Env is per-process; keeping it as a member of the singleton
    // means exactly one exists for the lifetime of the DLL.
    Ort::Env env{ORT_LOGGING_LEVEL_WARNING, "GenerativeIME"};
    Ort::MemoryInfo memInfo{Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault)};
    std::unique_ptr<Ort::Session> session;
    sentencepiece::SentencePieceProcessor sp;
    bool ready = false;
    bool needsTokenTypeIds = false;

    Impl()
    {
        const std::wstring dir = ResolveModelDir();
        if (dir.empty())
        {
            ::OutputDebugStringW(L"[GenerativeIME] DebertaRanker: cannot resolve DLL directory\n");
            return;
        }

        const std::wstring modelPath = dir + L"\\model.onnx";
        const std::wstring spmPath   = dir + L"\\spm.model";

        // SentencePiece first — cheaper failure, no ORT session to tear down.
        const auto status = sp.Load(ToUtf8(spmPath));
        if (!status.ok())
        {
            ::OutputDebugStringW((L"[GenerativeIME] DebertaRanker: spm.model load failed: "
                                  + std::wstring(spmPath) + L"\n").c_str());
            return;
        }

        Ort::SessionOptions opts;
        // IME lives on the message-pump thread; 1 intra-op thread keeps latency
        // predictable and avoids stealing CPU from foreground app.
        opts.SetIntraOpNumThreads(1);
        opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);

        try
        {
            session = std::make_unique<Ort::Session>(env, modelPath.c_str(), opts);
        }
        catch (const Ort::Exception& e)
        {
            const std::string what = e.what();
            std::wstring wwhat(what.begin(), what.end());
            ::OutputDebugStringW((L"[GenerativeIME] DebertaRanker: ORT session load failed: "
                                  + wwhat + L"\n").c_str());
            session.reset();
            return;
        }

        // Detect whether the exported graph consumes token_type_ids. The
        // deberta-v2 export from HF/optimum does not, but some other MLM
        // exports do; being flexible costs nothing.
        Ort::AllocatorWithDefaultOptions alloc;
        const size_t nInputs = session->GetInputCount();
        for (size_t i = 0; i < nInputs; ++i)
        {
            auto name = session->GetInputNameAllocated(i, alloc);
            if (std::string(name.get()) == "token_type_ids")
            {
                needsTokenTypeIds = true;
                break;
            }
        }

        ready = true;
        ::OutputDebugStringW(L"[GenerativeIME] DebertaRanker: model loaded, ready\n");
    }

    std::vector<int> EncodePrev(const std::wstring& text) const
    {
        std::vector<int> ids;
        if (text.empty()) return ids;
        std::string u = std::string(kSpmPrefix) + ToUtf8(text);
        const_cast<sentencepiece::SentencePieceProcessor&>(sp).Encode(u, &ids);
        return ids;
    }

    std::vector<int> EncodeNoPrefix(const std::wstring& text) const
    {
        std::vector<int> ids;
        if (text.empty()) return ids;
        const_cast<sentencepiece::SentencePieceProcessor&>(sp).Encode(ToUtf8(text), &ids);
        return ids;
    }

    // Single-pass PLL approximation (no per-position masking): one forward
    // pass per candidate, sum log-softmax at candidate positions. See the
    // Python reference in scripts/pll_score_deberta.py for the rationale.
    // Real masked PLL is more accurate but costs len(cand)-times more
    // inference — a cost we don't need at IME latency budgets.
    double ScoreOne(const std::vector<int>& prevIds,
                    const std::vector<int>& candIds,
                    const std::vector<int>& nextIds)
    {
        if (candIds.empty()) return 0.0;

        std::vector<int64_t> input_ids;
        input_ids.reserve(prevIds.size() + candIds.size() + nextIds.size() + 2);
        input_ids.push_back(kClsId);
        for (int t : prevIds) input_ids.push_back(t);
        const size_t candStart = input_ids.size();
        for (int t : candIds) input_ids.push_back(t);
        const size_t candEnd = input_ids.size();
        for (int t : nextIds) input_ids.push_back(t);
        input_ids.push_back(kSepId);

        const int64_t seqLen = (int64_t)input_ids.size();
        std::vector<int64_t> attn(input_ids.size(), 1);
        std::vector<int64_t> tti;   // populated only if the model asks for it
        const int64_t shape[2] = {1, seqLen};

        std::vector<Ort::Value> inputs;
        std::vector<const char*> inputNames;
        inputs.emplace_back(Ort::Value::CreateTensor<int64_t>(
            memInfo, input_ids.data(), input_ids.size(), shape, 2));
        inputNames.push_back("input_ids");
        inputs.emplace_back(Ort::Value::CreateTensor<int64_t>(
            memInfo, attn.data(), attn.size(), shape, 2));
        inputNames.push_back("attention_mask");
        if (needsTokenTypeIds)
        {
            tti.assign((size_t)seqLen, 0);
            inputs.emplace_back(Ort::Value::CreateTensor<int64_t>(
                memInfo, tti.data(), tti.size(), shape, 2));
            inputNames.push_back("token_type_ids");
        }
        const char* outputNames[] = {"logits"};

        auto outputs = session->Run(Ort::RunOptions{nullptr},
                                    inputNames.data(), inputs.data(), inputs.size(),
                                    outputNames, 1);
        const float* logits = outputs[0].GetTensorData<float>();
        const auto shapeOut = outputs[0].GetTensorTypeAndShapeInfo().GetShape();
        // Expected: [batch=1, seq, vocab]
        if (shapeOut.size() != 3) return 0.0;
        const size_t vocab = (size_t)shapeOut[2];

        double total = 0.0;
        for (size_t p = candStart; p < candEnd; ++p)
        {
            const float* row = logits + p * vocab;
            float maxL = row[0];
            for (size_t v = 1; v < vocab; ++v)
                if (row[v] > maxL) maxL = row[v];
            double sum = 0.0;
            for (size_t v = 0; v < vocab; ++v)
                sum += std::exp((double)(row[v] - maxL));
            const double logZ = (double)maxL + std::log(sum);
            const int trueId = candIds[p - candStart];
            total += (double)row[trueId] - logZ;
        }
        return total;
    }
};

DebertaRanker::DebertaRanker() : m_impl(std::make_unique<Impl>()) {}
DebertaRanker::~DebertaRanker() = default;

bool DebertaRanker::IsReady() const
{
    return m_impl && m_impl->ready;
}

DebertaRanker* DebertaRanker::GetGlobal()
{
    static std::once_flag once;
    static DebertaRanker* pInstance = nullptr;
    std::call_once(once, [] { pInstance = new DebertaRanker(); });
    return pInstance;
}

std::vector<double> DebertaRanker::ScoreCandidates(
    const std::wstring& prevContext,
    const std::vector<std::wstring>& candidates,
    const std::wstring& nextContext)
{
    if (!IsReady() || candidates.empty()) return {};

    const auto prevIds = m_impl->EncodePrev(prevContext);
    const auto nextIds = m_impl->EncodeNoPrefix(nextContext);

    std::vector<double> scores;
    scores.reserve(candidates.size());
    for (const auto& cand : candidates)
    {
        const auto candIds = m_impl->EncodeNoPrefix(cand);
        scores.push_back(m_impl->ScoreOne(prevIds, candIds, nextIds));
    }
    return scores;
}
