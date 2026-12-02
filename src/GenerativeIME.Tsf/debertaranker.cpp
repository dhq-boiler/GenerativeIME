#include "debertaranker.h"

#include "globals.h"
#include "continuationranking.h"

#include <windows.h>
#include <shlwapi.h>

// Skip the ORT header's static import + auto-init of Ort::GetApi().
// We LoadLibraryEx onnxruntime.dll ourselves from the DLL directory and
// then call Ort::InitApi(...) with the OrtApi* the C API hands us. Reason
// (fix 2026-09-05, Fable second-opinion): the default flow relies on a
// static import of OrtGetApiBase from a bare filename "onnxruntime.dll".
// When the host process already has an older onnxruntime.dll loaded
// (WinAppSDK 2.x's v1.24, System32 v1.17), Windows loader binds our
// import to THAT and OrtGetApiBase()->GetApi(ORT_API_VERSION) returns
// null (version mismatch). Ort::GetApi() dereferences null → the very
// first Ort::Env construction in Impl::Impl AV's → the host process
// crashes at IME activation. Manual init + explicit LoadLibraryEx from
// our own directory pins onnxruntime.dll to the 1.29 we shipped, and
// the version-mismatch case degrades cleanly (IsReady()=false).
#define ORT_API_MANUAL_INIT
#include <onnxruntime_cxx_api.h>
#include <sentencepiece_processor.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <optional>
#include <limits>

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
    constexpr int64_t kMaskId = 4;

    std::string ToUtf8(const std::wstring& w)
    {
        if (w.empty()) return {};
        int n = ::WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
        std::string s((size_t)n, '\0');
        ::WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
        return s;
    }

    // <dll_dir>\models\deberta-v2-tiny-ja
    std::wstring ResolveModelDir(bool continuation = false)
    {
        wchar_t dllPath[MAX_PATH] = {};
        if (::GetModuleFileNameW(g_hInst, dllPath, MAX_PATH) == 0) return {};
        ::PathRemoveFileSpecW(dllPath);
        std::wstring d = dllPath;
        d += continuation ? L"\\models\\continuation-ja" : L"\\models\\deberta-v2-tiny-ja";
        return d;
    }
}

struct DebertaRanker::Impl
{
    // HMODULE for the onnxruntime.dll we explicitly loaded from our own
    // directory. Freed in the dtor after all Ort:: objects are torn down.
    HMODULE hOrtDll = nullptr;

    // Ort::Env / Ort::MemoryInfo used to be member-initialized inline, but
    // they call Ort::GetApi() in their constructors — and under
    // ORT_API_MANUAL_INIT that requires Ort::InitApi(...) to have been
    // called first. Wrap them in std::optional so we can construct them
    // AFTER manual init succeeds, and leave them empty on degrade.
    std::optional<Ort::Env> env;
    std::optional<Ort::MemoryInfo> memInfo;
    std::unique_ptr<Ort::Session> session;
    sentencepiece::SentencePieceProcessor sp;
    bool ready = false;
    bool needsTokenTypeIds = false;

    explicit Impl(bool continuation = false)
    {
        const std::wstring dir = ResolveModelDir(continuation);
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

        // Manual ORT API init. See the ORT_API_MANUAL_INIT comment at the
        // top of this file for the "host has an older onnxruntime.dll
        // already loaded" crash we're avoiding. Path resolution mirrors
        // ResolveModelDir but for the DLL itself, not the model dir.
        wchar_t dllDir[MAX_PATH] = {};
        if (::GetModuleFileNameW(g_hInst, dllDir, MAX_PATH) == 0)
        {
            ::OutputDebugStringW(L"[GenerativeIME] DebertaRanker: GetModuleFileNameW failed\n");
            return;
        }
        ::PathRemoveFileSpecW(dllDir);
        const std::wstring ortPath = std::wstring(dllDir) + L"\\onnxruntime.dll";

        // LOAD_WITH_ALTERED_SEARCH_PATH so ORT's own dependency chain resolves
        // from our directory first (matters if we ever ship provider DLLs).
        hOrtDll = ::LoadLibraryExW(ortPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!hOrtDll)
        {
            const DWORD err = ::GetLastError();
            wchar_t buf[MAX_PATH + 128];
            swprintf_s(buf, L"[GenerativeIME] DebertaRanker: LoadLibraryExW failed err=%lu path=%s\n",
                       err, ortPath.c_str());
            ::OutputDebugStringW(buf);
            return;
        }
        using OrtGetApiBaseFn = const OrtApiBase* (ORT_API_CALL*)();
        auto pGetApiBase = reinterpret_cast<OrtGetApiBaseFn>(
            ::GetProcAddress(hOrtDll, "OrtGetApiBase"));
        if (!pGetApiBase)
        {
            ::OutputDebugStringW(L"[GenerativeIME] DebertaRanker: GetProcAddress OrtGetApiBase failed\n");
            return;
        }
        const OrtApi* pApi = pGetApiBase()->GetApi(ORT_API_VERSION);
        if (!pApi)
        {
            wchar_t buf[200];
            swprintf_s(buf,
                       L"[GenerativeIME] DebertaRanker: GetApi(%d) returned null — onnxruntime.dll "
                       L"too old for our header. Ranker degrading (IsReady=false).\n",
                       ORT_API_VERSION);
            ::OutputDebugStringW(buf);
            return;
        }
        Ort::InitApi(pApi);
        // ---- ORT is initialized, safe to construct Ort:: objects ----

        try
        {
            env.emplace(ORT_LOGGING_LEVEL_WARNING, "GenerativeIME");
            memInfo.emplace(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault));

            Ort::SessionOptions opts;
            // IME lives on the message-pump thread; 1 intra-op thread keeps latency
            // predictable and avoids stealing CPU from foreground app.
            opts.SetIntraOpNumThreads(1);
            opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
            session = std::make_unique<Ort::Session>(*env, modelPath.c_str(), opts);
        }
        catch (const Ort::Exception& e)
        {
            const std::string what = e.what();
            std::wstring wwhat(what.begin(), what.end());
            ::OutputDebugStringW((L"[GenerativeIME] DebertaRanker: ORT session load failed: "
                                  + wwhat + L"\n").c_str());
            session.reset();
            memInfo.reset();
            env.reset();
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

    ~Impl()
    {
        // Tear ORT down BEFORE freeing the DLL, or Ort:: dtors will call
        // through freed function pointers.
        session.reset();
        memInfo.reset();
        env.reset();
        if (hOrtDll) { ::FreeLibrary(hOrtDll); hOrtDll = nullptr; }
    }

    // The reference tokenizer uses Metaspace(prepend_scheme=always) on
    // EACH independently encoded segment, including candidate and suffix.
    std::vector<int> EncodeSegment(const std::wstring& text) const
    {
        std::vector<int> ids;
        if (text.empty()) return ids;
        const std::string input = std::string(kSpmPrefix) + ToUtf8(text);
        const_cast<sentencepiece::SentencePieceProcessor&>(sp).Encode(input, &ids);
        return ids;
    }

    // Mask each candidate token in turn, matching score_pll in the Python
    // reference. Unmasked reconstruction can favor a token regardless of context.
    double ScoreOne(const std::vector<int>& prevIds,
                    const std::vector<int>& candIds,
                    const std::vector<int>& nextIds, double* spanScore = nullptr)
    {
        if (candIds.empty()) return std::numeric_limits<double>::quiet_NaN();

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
            *memInfo, input_ids.data(), input_ids.size(), shape, 2));
        inputNames.push_back("input_ids");
        inputs.emplace_back(Ort::Value::CreateTensor<int64_t>(
            *memInfo, attn.data(), attn.size(), shape, 2));
        inputNames.push_back("attention_mask");
        if (needsTokenTypeIds)
        {
            tti.assign((size_t)seqLen, 0);
            inputs.emplace_back(Ort::Value::CreateTensor<int64_t>(
                *memInfo, tti.data(), tti.size(), shape, 2));
            inputNames.push_back("token_type_ids");
        }
        const char* outputNames[] = {"logits"};

        if (spanScore)
        {
            for (size_t p = candStart; p < candEnd; ++p) input_ids[p] = kMaskId;
            auto outputs = session->Run(Ort::RunOptions{nullptr}, inputNames.data(), inputs.data(), inputs.size(), outputNames, 1);
            const auto dimensions = outputs[0].GetTensorTypeAndShapeInfo().GetShape();
            if (dimensions.size() != 3 || dimensions[0] != 1 || dimensions[1] != seqLen || dimensions[2] <= 0)
                return std::numeric_limits<double>::quiet_NaN();
            const size_t vocab = static_cast<size_t>(dimensions[2]);
            const float* logits = outputs[0].GetTensorData<float>();
            *spanScore = 0.0;
            for (size_t p = candStart; p < candEnd; ++p)
            {
                const int id = candIds[p - candStart];
                if (id < 0 || static_cast<size_t>(id) >= vocab) return std::numeric_limits<double>::quiet_NaN();
                const float* row = logits + p * vocab;
                const float maximum = *std::max_element(row, row + vocab);
                double z = 0.0;
                for (size_t v = 0; v < vocab; ++v) z += std::exp(static_cast<double>(row[v] - maximum));
                *spanScore += row[id] - maximum - std::log(z);
                input_ids[p] = id;
            }
        }
        double total = 0.0;
        for (size_t p = candStart; p < candEnd; ++p)
        {
            const auto original = input_ids[p];
            input_ids[p] = kMaskId;
            auto outputs = session->Run(Ort::RunOptions{nullptr},
                                        inputNames.data(), inputs.data(), inputs.size(),
                                        outputNames, 1);
            input_ids[p] = original;
            const float* logits = outputs[0].GetTensorData<float>();
            const auto shapeOut = outputs[0].GetTensorTypeAndShapeInfo().GetShape();
            if (shapeOut.size() != 3 || shapeOut[0] != 1 || shapeOut[1] != seqLen ||
                shapeOut[2] <= original || original < 0)
                return std::numeric_limits<double>::quiet_NaN();
            const size_t vocab = static_cast<size_t>(shapeOut[2]);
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

struct ContinuationRanker::Impl
{
    DebertaRanker::Impl runtime{true};
    std::mutex mutex;
};

ContinuationRanker::ContinuationRanker() : m_impl(std::make_unique<Impl>()) {}
ContinuationRanker::~ContinuationRanker() = default;
ContinuationRanker* ContinuationRanker::GetGlobal()
{
    // Static destruction would shut ORT down under the DLL loader lock.
    static auto* instance = new ContinuationRanker();
    return instance;
}
namespace
{
DWORD WINAPI WarmContinuationRanker(void* parameter)
{
    const auto module = static_cast<HMODULE>(parameter);
    try { ContinuationRanker::GetGlobal(); }
    catch (...) { OutputDebugStringW(L"[GenerativeIME] continuation warmup unavailable\n"); }
    FreeLibraryAndExitThread(module, 0);
}
}
void ContinuationRanker::Warmup()
{
    static std::once_flag once;
    std::call_once(once, [] {
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(&WarmContinuationRanker), &module)) return;
        HANDLE thread = CreateThread(nullptr, 0, WarmContinuationRanker, module, 0, nullptr);
        if (thread) CloseHandle(thread);
        else FreeLibrary(module);
    });
}
bool ContinuationRanker::IsReady() const { return m_impl && m_impl->runtime.ready; }

std::vector<double> ContinuationRanker::ScorePrefix(
    const std::wstring& previous, const std::vector<std::wstring>& candidates)
{
    if (!IsReady() || previous.empty() || previous.size() > 60 || candidates.size() < 2) return {};
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    try
    {
        auto& runtime = m_impl->runtime;
        std::vector<std::vector<int>> rows;
        size_t width = 0;
        for (const auto& word : candidates)
        {
            if (rows.size() == continuationranking::kCandidateLimit) break;
            if (word.empty()) return {};
            if (word.size() > 128) break;
            std::vector<int> ids;
            const auto status = runtime.sp.Encode(ToUtf8(previous + word), &ids);
            if (!status.ok() || ids.empty() || ids.size() + 1 > 128) break;
            ids.insert(ids.begin(), 2);
            width = (std::max)(width, ids.size());
            rows.push_back(std::move(ids));
        }
        if (rows.size() < 2) return {};
        std::vector<int64_t> ids(rows.size() * width, 0), mask(ids.size(), 0);
        for (size_t i = 0; i < rows.size(); ++i)
            for (size_t j = 0; j < rows[i].size(); ++j)
            {
                ids[i * width + j] = rows[i][j];
                mask[i * width + j] = 1;
            }
        const int64_t shape[] = {static_cast<int64_t>(rows.size()), static_cast<int64_t>(width)};
        std::vector<Ort::Value> inputs;
        inputs.emplace_back(Ort::Value::CreateTensor<int64_t>(*runtime.memInfo, ids.data(), ids.size(), shape, 2));
        inputs.emplace_back(Ort::Value::CreateTensor<int64_t>(*runtime.memInfo, mask.data(), mask.size(), shape, 2));
        const char* names[] = {"input_ids", "attention_mask"};
        const char* outputs[] = {"scores"};
        auto result = runtime.session->Run(Ort::RunOptions{nullptr}, names, inputs.data(), 2, outputs, 1);
        const auto dimensions = result[0].GetTensorTypeAndShapeInfo().GetShape();
        if (dimensions.size() != 1 || dimensions[0] != static_cast<int64_t>(rows.size())) return {};
        const float* values = result[0].GetTensorData<float>();
        std::vector<double> scores(values, values + rows.size());
        if (!std::all_of(scores.begin(), scores.end(), [](double s) { return std::isfinite(s); })) return {};
        // The prefix probability is shared; omitting its subtraction preserves the order.
        return scores;
    }
    catch (const Ort::Exception&)
    {
        OutputDebugStringW(L"[GenerativeIME] continuation ranking unavailable; keeping candidate order\n");
        return {};
    }
}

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
    const std::wstring& nextContext, std::vector<double>* maskedSpanScores,
    std::vector<size_t>* tokenCounts)
{
    return ScoreBounded(prevContext, candidates, nextContext, maskedSpanScores, tokenCounts, false);
}

std::vector<double> DebertaRanker::ScoreCandidatePrefix(
    const std::wstring& prevContext, const std::vector<std::wstring>& candidates,
    const std::wstring& nextContext, std::vector<double>* maskedSpanScores,
    std::vector<size_t>* tokenCounts)
{
    return ScoreBounded(prevContext, candidates, nextContext, maskedSpanScores, tokenCounts, true);
}

std::vector<double> DebertaRanker::ScoreBounded(
    const std::wstring& prevContext, const std::vector<std::wstring>& candidates,
    const std::wstring& nextContext, std::vector<double>* maskedSpanScores,
    std::vector<size_t>* tokenCounts, bool allowPrefix)
{
    if (maskedSpanScores) maskedSpanScores->clear();
    if (tokenCounts) tokenCounts->clear();
    if (!IsReady() || candidates.empty()) return {};

    try
    {
        const auto prevIds = m_impl->EncodeSegment(prevContext);
        const auto nextIds = m_impl->EncodeSegment(nextContext);
        std::vector<std::vector<int>> encoded;
        size_t passes = 0;
        for (const auto& cand : candidates)
        {
            if (allowPrefix && encoded.size() >= 32) break;
            auto ids = m_impl->EncodeSegment(cand);
            if (ids.empty()) return {};
            const size_t nextPasses = passes + ids.size() + (maskedSpanScores ? 1 : 0);
            if (nextPasses > 128 || prevIds.size() + ids.size() + nextIds.size() + 2 > 256)
            {
                if (allowPrefix) break;
                return {};
            }
            passes = nextPasses;
            encoded.push_back(std::move(ids));
        }
        std::vector<double> spanResults;
        std::vector<size_t> counts;
        std::vector<double> scores;
        scores.reserve(candidates.size());
        for (const auto& ids : encoded)
        {
            double span = 0.0;
            const double score = m_impl->ScoreOne(prevIds, ids, nextIds, maskedSpanScores ? &span : nullptr);
            if (!std::isfinite(score)) return {};
            scores.push_back(score);
            spanResults.push_back(span);
            counts.push_back(ids.size());
        }
        if (maskedSpanScores) *maskedSpanScores = std::move(spanResults);
        if (tokenCounts) *tokenCounts = std::move(counts);
        return scores;
    }
    catch (const Ort::Exception&)
    {
        OutputDebugStringW(L"[GenerativeIME] DeBERTa: scoring failed, keeping original order\n");
        return {};
    }
}
