#include "bracketedit.h"
#include "textservice.h"
#include "editsession.h"
#include "displayattribute.h"
#include "displayattributesettings.h"
#include "langbaritem.h"
#include "romajitokana.h"
#include "debertaranker.h"
#include "contextprediction.h"
#include "continuationranking.h"
#include "candidatewindow.h"
#include "bunsetsubadgewindow.h"
#include "symboldictionary.h"
#include "skkdictionary.h"
#include "bunsetsu.h"
#include "mecabanalyzer.h"
#include "learningstore.h"
#include "contextranking.h"
#include "contextscoring.h"
#include "dictionarycontext.h"
#include "modernranking.h"
#include "masks.h"
#include "alphaspell.h"
#include <algorithm>
#include <string_view>
#include <stdio.h>
#include <thread>
#include <mutex>
#include <vector>
#include <unordered_map>
#include <ShlObj.h>   // SHGetKnownFolderPath / FOLDERID_RoamingAppData for the misconversion log

constexpr UINT WM_LANGBAR_MENU = WM_USER + 2;
constexpr UINT WM_SET_IME_MODE = WM_USER + 3; // wParam = 1 to turn ON, 0 to turn OFF
constexpr UINT WM_DEBERTA_REORDER_DONE = WM_USER + 7;
constexpr UINT WM_BUNSETSU_DEBERTA_REORDER_DONE = WM_USER + 8;
constexpr UINT WM_CONTEXT_PREDICTION_DONE = WM_USER + 9;
constexpr UINT WM_CONTINUATION_RANKING_DONE = WM_USER + 10;
constexpr UINT WM_DEFERRED_START_COMPOSITION = WM_USER + 11;
constexpr UINT_PTR kPredictionTimer = 1;
// WM_USER + 1, +4, +5, +6 were the Ollama request-done family. Removed in
// Phase 4 (Ollama撤去). Slot ids are not renumbered so a message that
// arrives from an old in-flight DLL after a live-update never gets
// mis-dispatched to a DeBERTa handler on the new side.
constexpr wchar_t kMsgWndClass[] = L"GenerativeIME_MsgWnd_v1";

struct PendingContextPrediction
{
    unsigned seq;
    std::wstring buffer;
    std::vector<std::wstring> words;
    std::vector<std::wstring> readings;
    std::wstring prev;
    std::wstring next;
    std::vector<size_t> order;
    size_t contextualCount = 0;
};

struct ContextPredictionMailbox
{
    std::mutex mutex;
    HWND receiver = nullptr;
    bool busy = false;
};

struct ContextPredictionWork
{
    PendingContextPrediction* request;
    std::shared_ptr<ContextPredictionMailbox> mailbox;
    HMODULE module;
};

struct PendingContinuationRanking
{
    unsigned seq = 0;
    ULONGLONG started = 0;
    ITfContext* context = nullptr;
    std::wstring document, buffer, reading;
    bool bunsetsu = false;
    std::vector<std::wstring> readings, previous, learned;
    std::vector<std::vector<std::wstring>> snapshot, result;
    size_t reorderableCount = SIZE_MAX;
};

struct ContinuationRankingWork
{
    PendingContinuationRanking* request;
    std::shared_ptr<ContextPredictionMailbox> mailbox;
    HMODULE module;
};

static DWORD WINAPI RunContinuationRanking(void* parameter)
{
    HMODULE module;
    {
        std::unique_ptr<ContinuationRankingWork> work(static_cast<ContinuationRankingWork*>(parameter));
        module = work->module;
        std::unique_ptr<PendingContinuationRanking> req(work->request);
        try
        {
            auto* ranker = ContinuationRanker::GetGlobal();
            if (ranker->IsReady())
                for (size_t i = 0; i < req->snapshot.size(); ++i)
                {
                    if (GetTickCount64() - req->started > continuationranking::kMaximumAgeMs) break;
                    const auto& words = req->snapshot[i];
                    const auto count = (std::min)(words.size(), req->reorderableCount);
                    const std::vector<std::wstring> eligible(words.begin(), words.begin() + count);
                    if (!contextranking::ShouldRank(req->readings[i], eligible) ||
                        !dictionarycontext::PreferredCandidate(req->previous[i], req->readings[i], eligible,
                            MecabAnalyzer::GetGlobal(), SkkDictionary::GetGlobal()).empty()) continue;
                    const auto scores = ranker->ScorePrefix(req->previous[i], eligible);
                    req->result[i] = continuationranking::Reorder(words, scores, req->learned[i], req->readings[i]);
                }
        }
        catch (...) { OutputDebugStringW(L"[GenerativeIME] continuation worker unavailable; keeping candidate order\n"); }
        const auto mailbox = work->mailbox;
        std::lock_guard<std::mutex> lock(mailbox->mutex);
        mailbox->busy = false;
        if (mailbox->receiver && PostMessageW(mailbox->receiver, WM_CONTINUATION_RANKING_DONE, 0, reinterpret_cast<LPARAM>(req.get())))
            req.release();
    }
    FreeLibraryAndExitThread(module, 0);
}

static DWORD WINAPI RunContextPrediction(void* parameter)
{
    HMODULE module;
    {
        std::unique_ptr<ContextPredictionWork> work(static_cast<ContextPredictionWork*>(parameter));
        module = work->module;
        std::unique_ptr<PendingContextPrediction> req(work->request);
        try
        {
            auto* ranker = DebertaRanker::GetGlobal();
            if (ranker && ranker->IsReady())
            {
                const std::vector<std::wstring> retrieved(req->words.begin(), req->words.begin() + req->contextualCount);
                const auto scores = ranker->ScoreCandidatePrefix(req->prev, retrieved, req->next);
                std::vector<size_t> lengths;
                for (size_t i = 0; i < scores.size(); ++i)
                    lengths.push_back(std::count_if(req->words[i].begin(), req->words[i].end(),
                        [](wchar_t c) { return c < 0xdc00 || c > 0xdfff; }));
                if (scores.size() >= 2) req->order = contextprediction::Order(req->words.size(), scores, lengths);
            }
        }
        catch (...) { OutputDebugStringW(L"[GenerativeIME] context prediction unavailable; keeping dictionary predictions\n"); }
        const auto mailbox = work->mailbox;
        std::lock_guard<std::mutex> lock(mailbox->mutex);
        mailbox->busy = false;
        if (mailbox->receiver && PostMessageW(mailbox->receiver, WM_CONTEXT_PREDICTION_DONE, 0, reinterpret_cast<LPARAM>(req.get())))
            req.release();
    }
    // Returning through DLL code after FreeLibrary can race the host's unload.
    FreeLibraryAndExitThread(module, 0);
}

// 前方宣言: 定義は IsAlphaKey 近く (~L3730)。使用は commit 系関数
// (CommitConvertedIfAny 等) から先に呼ばれるため、ここで宣言だけしておく。
static size_t BracketPairCaretBackShift(const std::wstring& text);
static bool IsCloseBracketChar(wchar_t c);

// Forward declaration — full body sits near LogMisconversionAttempt at
// the bottom of this file. Prototype up here so early callers
// (InitPreservedKeys, OnPreservedKey) can reach it.
static void AppendDebugLine(const wchar_t* line);

// Async DeBERTa MLM rerank request. `displayed` is what the candidate
// window is showing right now; `reorderableCount` is the length of the
// prefix that DeBERTa is allowed to permute (masks / spelled-letter
// tails past that index are preserved verbatim on apply). Worker fills
// `permutedPrefix` with the reordered prefix (empty on failure / no-op).
// Lifecycle: worker allocates a value here, PostMessage hands ownership
// to the IME thread which deletes after HandleDebertaReorderDone.
struct PendingDebertaReorderRequest
{
    bool preserveContext = false;
    conversionevents::Session events;
    std::wstring rankingMethod = L"deberta_masked_pll_plus_learning";
    CTextService* service;
    ITfContext* tfContext;
    std::wstring reading;
    std::wstring learned;
    std::wstring prev;
    std::wstring next;
    std::vector<std::wstring> displayed;
    size_t reorderableCount;
    std::vector<std::wstring> permutedPrefix; // worker fills; empty = no-op
    unsigned seq;

    PendingDebertaReorderRequest(CTextService* s, ITfContext* c, std::wstring r,
                                 std::wstring pv, std::wstring nx,
                                 std::vector<std::wstring> disp, size_t reorderN,
                                 unsigned sequence)
        : service(s), tfContext(c), reading(std::move(r)),
          prev(std::move(pv)), next(std::move(nx)),
          displayed(std::move(disp)), reorderableCount(reorderN), seq(sequence)
    {
        if (tfContext) tfContext->AddRef();
    }

    ~PendingDebertaReorderRequest()
    {
        if (tfContext) tfContext->Release();
    }
};

// Phase B (multi-bunsetsu) DeBERTa rerank request. One worker thread
// reranks every bunsetsu's candidates in place, passing each bunsetsu's
// neighbors as prev/next context. The result is delivered as a single
// PostMessage carrying per-bunsetsu permutations; the handler applies
// them selectively (skipping bunsetsu the user has already touched).
struct PendingBunsetsuDebertaReorderRequest
{
    bool preserveContext = false;
    conversionevents::Session events;
    std::wstring rankingMethod = L"deberta_masked_pll_plus_learning";
    CTextService* service;
    ITfContext* tfContext;
    // Snapshot of the reading of every bunsetsu at fire time. Used by the
    // handler to guard against a mid-flight Shift+←/→ resize that would
    // have shifted the target readings out from under us.
    std::vector<std::wstring> readings;
    std::vector<std::wstring> learned;
    // For each bunsetsu i, the neighbor context used at scoring time. Only
    // kept for logging / audit; not consulted by the handler.
    std::vector<std::wstring> prevs;
    std::vector<std::wstring> nexts;
    // Worker input: the exact candidate list scored for each bunsetsu.
    std::vector<std::vector<std::wstring>> snapshotCands;
    // Worker output: permuted candidate list per bunsetsu, in the same
    // order as `readings`. An empty entry means the permutation was the
    // identity (no swap needed) or the ranker was unready for that call.
    std::vector<std::vector<std::wstring>> permutedCands;
    unsigned seq;

    PendingBunsetsuDebertaReorderRequest(CTextService* s, ITfContext* c, unsigned sequence)
        : service(s), tfContext(c), seq(sequence)
    {
        if (tfContext) tfContext->AddRef();
    }

    ~PendingBunsetsuDebertaReorderRequest()
    {
        if (tfContext) tfContext->Release();
    }
};

namespace
{
    // Composition display = converted kana + still-untranslatable trailing romaji,
    // so the user sees "きょ" + "u" while mid-typing "kyou". Default = hiragana.
    std::wstring BuildHiraganaDisplay(const std::wstring& romajiBuffer)
    {
        auto r = romaji::Convert(romajiBuffer);
        return r.hira + r.remaining;
    }

    // Hiragana -> Katakana: shift Unicode 0x3041-0x3096 by +0x60.
    std::wstring ToFullKatakana(const std::wstring& hira)
    {
        std::wstring out;
        out.reserve(hira.size());
        for (wchar_t c : hira)
        {
            if (c >= 0x3041 && c <= 0x3096) out.push_back(static_cast<wchar_t>(c + 0x60));
            else out.push_back(c);
        }
        return out;
    }

    // Full-width Katakana -> Half-width Katakana. Voiced/semi-voiced sounds
    // expand to two code units (base + ﾞ / ﾟ) as is standard for halfwidth.
    std::wstring ToHalfKatakana(const std::wstring& kata)
    {
        static const std::unordered_map<wchar_t, std::wstring> map = {
            {L'ア', L"ｱ"}, {L'イ', L"ｲ"}, {L'ウ', L"ｳ"}, {L'エ', L"ｴ"}, {L'オ', L"ｵ"},
            {L'カ', L"ｶ"}, {L'キ', L"ｷ"}, {L'ク', L"ｸ"}, {L'ケ', L"ｹ"}, {L'コ', L"ｺ"},
            {L'サ', L"ｻ"}, {L'シ', L"ｼ"}, {L'ス', L"ｽ"}, {L'セ', L"ｾ"}, {L'ソ', L"ｿ"},
            {L'タ', L"ﾀ"}, {L'チ', L"ﾁ"}, {L'ツ', L"ﾂ"}, {L'テ', L"ﾃ"}, {L'ト', L"ﾄ"},
            {L'ナ', L"ﾅ"}, {L'ニ', L"ﾆ"}, {L'ヌ', L"ﾇ"}, {L'ネ', L"ﾈ"}, {L'ノ', L"ﾉ"},
            {L'ハ', L"ﾊ"}, {L'ヒ', L"ﾋ"}, {L'フ', L"ﾌ"}, {L'ヘ', L"ﾍ"}, {L'ホ', L"ﾎ"},
            {L'マ', L"ﾏ"}, {L'ミ', L"ﾐ"}, {L'ム', L"ﾑ"}, {L'メ', L"ﾒ"}, {L'モ', L"ﾓ"},
            {L'ヤ', L"ﾔ"}, {L'ユ', L"ﾕ"}, {L'ヨ', L"ﾖ"},
            {L'ラ', L"ﾗ"}, {L'リ', L"ﾘ"}, {L'ル', L"ﾙ"}, {L'レ', L"ﾚ"}, {L'ロ', L"ﾛ"},
            {L'ワ', L"ﾜ"}, {L'ヲ', L"ｦ"}, {L'ン', L"ﾝ"},
            {L'ガ', L"ｶﾞ"}, {L'ギ', L"ｷﾞ"}, {L'グ', L"ｸﾞ"}, {L'ゲ', L"ｹﾞ"}, {L'ゴ', L"ｺﾞ"},
            {L'ザ', L"ｻﾞ"}, {L'ジ', L"ｼﾞ"}, {L'ズ', L"ｽﾞ"}, {L'ゼ', L"ｾﾞ"}, {L'ゾ', L"ｿﾞ"},
            {L'ダ', L"ﾀﾞ"}, {L'ヂ', L"ﾁﾞ"}, {L'ヅ', L"ﾂﾞ"}, {L'デ', L"ﾃﾞ"}, {L'ド', L"ﾄﾞ"},
            {L'バ', L"ﾊﾞ"}, {L'ビ', L"ﾋﾞ"}, {L'ブ', L"ﾌﾞ"}, {L'ベ', L"ﾍﾞ"}, {L'ボ', L"ﾎﾞ"},
            {L'パ', L"ﾊﾟ"}, {L'ピ', L"ﾋﾟ"}, {L'プ', L"ﾌﾟ"}, {L'ペ', L"ﾍﾟ"}, {L'ポ', L"ﾎﾟ"},
            {L'ァ', L"ｧ"}, {L'ィ', L"ｨ"}, {L'ゥ', L"ｩ"}, {L'ェ', L"ｪ"}, {L'ォ', L"ｫ"},
            {L'ャ', L"ｬ"}, {L'ュ', L"ｭ"}, {L'ョ', L"ｮ"}, {L'ッ', L"ｯ"},
            {L'ヴ', L"ｳﾞ"},
            {L'ー', L"ｰ"}, {L'、', L"､"}, {L'。', L"｡"}, {L'「', L"｢"}, {L'」', L"｣"}, {L'・', L"･"},
        };
        std::wstring out;
        out.reserve(kata.size());
        for (wchar_t c : kata)
        {
            auto it = map.find(c);
            if (it != map.end()) out += it->second;
            else out.push_back(c);
        }
        return out;
    }

    // ASCII -> Full-width: ! through ~ shift by +0xFEE0; space -> U+3000.
    std::wstring ToFullWidthAscii(const std::wstring& s)
    {
        std::wstring out;
        out.reserve(s.size());
        for (wchar_t c : s)
        {
            if (c >= 0x21 && c <= 0x7E) out.push_back(static_cast<wchar_t>(c + 0xFEE0));
            else if (c == L' ') out.push_back(L'　');
            else out.push_back(c);
        }
        return out;
    }

    // Widen ONLY ASCII digits '0'-'9' to '０'-'９'. Used by DisplayForMode
    // in 全角ひらがな/全角カタカナ so a bare digit renders full-width, while
    // the romaji buffer keeps the half-width char so symbols::LookupAll("1")
    // still finds ①/一/Ⅰ etc. on Space.
    std::wstring WidenAsciiDigits(const std::wstring& s)
    {
        std::wstring out;
        out.reserve(s.size());
        for (wchar_t c : s)
        {
            if (c >= L'0' && c <= L'9') out.push_back(static_cast<wchar_t>(c + 0xFEE0));
            else out.push_back(c);
        }
        return out;
    }

    // Split an LLM acronym answer of the shape "日本語 (English)" /
    // "日本語（English）" into its two halves so they land as separate
    // candidates, matching the built-in dictionary's {日本語, 英語フル}
    // layout. gemma tends to fuse the two despite the prompt asking for
    // separate entries. Returns the string unchanged (single element) when
    // it isn't a clean "head (tail)" with a trailing close paren.
    std::vector<std::wstring> SplitAcronymPiece(const std::wstring& s)
    {
        if (s.size() < 3) return {s};
        wchar_t open = 0;
        if (s.back() == L')') open = L'(';
        else if (s.back() == L'）') open = L'（';
        else return {s};

        size_t pos = s.rfind(open);
        if (pos == std::wstring::npos || pos == 0) return {s};

        auto trim = [](std::wstring x)
        {
            auto isws = [](wchar_t c) { return c == L' ' || c == L'\t' || c == 0x3000; };
            size_t b = 0, e = x.size();
            while (b < e && isws(x[b])) ++b;
            while (e > b && isws(x[e - 1])) --e;
            return x.substr(b, e - b);
        };
        std::wstring head = trim(s.substr(0, pos));
        std::wstring inner = trim(s.substr(pos + 1, s.size() - pos - 2));
        if (head.empty() || inner.empty()) return {s};
        return {head, inner};
    }
}

// Method on CTextService — needs access to m_imeMode, so it can't live in the
// anonymous namespace's free helpers. Inline glue: build the right display
// string per active mode.
namespace
{
    std::wstring DisplayForMode(const std::wstring& romaji, ImeMode mode)
    {
        switch (mode)
        {
        case ImeMode::FullKatakana:
            {
                auto r = romaji::Convert(romaji);
                // Widen digits so a full-width-katakana-mode digit shows 全角.
                return WidenAsciiDigits(ToFullKatakana(r.hira) + ToFullKatakana(r.remaining));
            }
        case ImeMode::HalfKatakana:
            {
                auto r = romaji::Convert(romaji);
                return ToHalfKatakana(ToFullKatakana(r.hira)) + r.remaining;
            }
        case ImeMode::FullAlnum:
            return ToFullWidthAscii(romaji);
        case ImeMode::Hiragana:
            // 全角ひらがな mode: bare digits render full-width ('１') to match
            // MS-IME, but the buffer keeps the half-width char so Space still
            // finds the ①/一/Ⅰ candidates keyed on "1" in the symbol dict.
            return WidenAsciiDigits(BuildHiraganaDisplay(romaji));
        case ImeMode::Off:
        default:
            return BuildHiraganaDisplay(romaji);
        }
    }

}

CTextService::CTextService(CandidateUpdates updates)
    : m_cRef(1)
      , m_candidateUpdates(updates)
      , m_pThreadMgr(nullptr)
      , m_tfClientId(TF_CLIENTID_NULL)
      , m_pComposition(nullptr)
      , m_pLangBarItem(nullptr)
      , m_isImeOn(TRUE)
      , m_compositionConverted(FALSE)
      , m_pCompOpenClose(nullptr)
      , m_pCompConvMode(nullptr)
      , m_dwCookieOpenClose(TF_INVALID_COOKIE)
      , m_dwCookieConvMode(TF_INVALID_COOKIE)
      , m_hwndMsg(nullptr)
      , m_pCandWnd(nullptr)
      , m_pBadgeWnd(nullptr)
      , m_pLearning(nullptr)
      , m_imeMode(ImeMode::Hiragana)
{
    InterlockedIncrement(&g_cRefDll);
}

CTextService::~CTextService()
{
    UninitMessageWindow();
    if (m_predictionContext) m_predictionContext->Release();
    ClearPendingRomaji();
    if (m_pendingBracketRange) m_pendingBracketRange->Release();
    if (m_pComposition)
    {
        m_pComposition->Release();
        m_pComposition = nullptr;
    }
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CTextService::QueryInterface(REFIID riid, void** ppvObj)
{
    if (ppvObj == nullptr) return E_INVALIDARG;
    *ppvObj = nullptr;

    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfTextInputProcessor))
    {
        *ppvObj = static_cast<ITfTextInputProcessor*>(this);
    }
    else if (IsEqualIID(riid, __uuidof(ITfTextInputProcessorEx)))
    {
        *ppvObj = static_cast<ITfTextInputProcessorEx*>(this);
    }
    else if (IsEqualIID(riid, IID_ITfKeyEventSink))
    {
        *ppvObj = static_cast<ITfKeyEventSink*>(this);
    }
    else if (IsEqualIID(riid, IID_ITfCompositionSink))
    {
        *ppvObj = static_cast<ITfCompositionSink*>(this);
    }
    else if (IsEqualIID(riid, IID_ITfDisplayAttributeProvider))
    {
        *ppvObj = static_cast<ITfDisplayAttributeProvider*>(this);
    }
    else if (IsEqualIID(riid, IID_ITfCompartmentEventSink))
    {
        *ppvObj = static_cast<ITfCompartmentEventSink*>(this);
    }

    if (*ppvObj)
    {
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CTextService::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CTextService::Release()
{
    LONG cr = InterlockedDecrement(&m_cRef);
    if (cr == 0) delete this;
    return cr;
}

// Modern TSF hosts can request the extended activation interface directly.
// Both COM interfaces share the same activation and teardown path.
STDMETHODIMP CTextService::ActivateEx(ITfThreadMgr* pThreadMgr, TfClientId tfClientId, DWORD flags)
{
    wchar_t message[128];
    swprintf_s(message, L"[GenerativeIME] ActivateEx flags=0x%08X\n", static_cast<unsigned>(flags));
    OutputDebugStringW(message);
    return Activate(pThreadMgr, tfClientId);
}

STDMETHODIMP CTextService::Activate(ITfThreadMgr* pThreadMgr, TfClientId tfClientId)
{
    m_pThreadMgr = pThreadMgr;
    if (m_pThreadMgr) m_pThreadMgr->AddRef();
    m_tfClientId = tfClientId;

    HRESULT hr = InitKeyEventSink();
    if (FAILED(hr))
    {
        wchar_t buf[96];
        swprintf_s(buf, L"[GenerativeIME] InitKeyEventSink failed hr=0x%08X\n", static_cast<unsigned>(hr));
        OutputDebugStringW(buf);
        Deactivate();
        return hr;
    }

    HRESULT hrPk = InitPreservedKeys();
    wchar_t pkbuf[96];
    swprintf_s(pkbuf, L"[GenerativeIME] InitPreservedKeys hr=0x%08X\n", static_cast<unsigned>(hrPk));
    OutputDebugStringW(pkbuf);

    HRESULT hrComp = SetIMEStateCompartments(TRUE);
    wchar_t cbuf[96];
    swprintf_s(cbuf, L"[GenerativeIME] SetIMEStateCompartments(TRUE) hr=0x%08X\n", static_cast<unsigned>(hrComp));
    OutputDebugStringW(cbuf);

    HRESULT hrAtom = InitDisplayAttributeGuidAtom();
    wchar_t abuf[128];
    swprintf_s(abuf, L"[GenerativeIME] InitDisplayAttributeGuidAtom hr=0x%08X atom=0x%08X\n",
               static_cast<unsigned>(hrAtom), static_cast<unsigned>(g_gaDisplayAttributeInput));
    OutputDebugStringW(abuf);

    HRESULT hrLb = InitLangBarItem();
    wchar_t lbuf[96];
    swprintf_s(lbuf, L"[GenerativeIME] InitLangBarItem hr=0x%08X\n", static_cast<unsigned>(hrLb));
    OutputDebugStringW(lbuf);

    HRESULT hrSink = InitCompartmentSinks();
    wchar_t sbuf[96];
    swprintf_s(sbuf, L"[GenerativeIME] InitCompartmentSinks hr=0x%08X\n", static_cast<unsigned>(hrSink));
    OutputDebugStringW(sbuf);
    SyncImeStateFromCompartments();

    HRESULT hrMsg = InitMessageWindow();
    wchar_t mbuf[96];
    swprintf_s(mbuf, L"[GenerativeIME] InitMessageWindow hr=0x%08X\n", static_cast<unsigned>(hrMsg));
    OutputDebugStringW(mbuf);

    if (!m_pCandWnd) m_pCandWnd = new CCandidateWindow();
    HRESULT hrCw = m_pCandWnd->Create();
    wchar_t cwbuf[96];
    swprintf_s(cwbuf, L"[GenerativeIME] CandidateWindow.Create hr=0x%08X\n", static_cast<unsigned>(hrCw));
    OutputDebugStringW(cwbuf);

    if (!m_pBadgeWnd) m_pBadgeWnd = new CBunsetsuBadgeWindow();
    m_pBadgeWnd->Create();

    if (!m_pLearning) m_pLearning = new LearningStore();
    HRESULT hrLs = m_pLearning->Load();
    wchar_t lsbuf[96];
    swprintf_s(lsbuf, L"[GenerativeIME] LearningStore.Load hr=0x%08X\n", static_cast<unsigned>(hrLs));
    OutputDebugStringW(lsbuf);

    // Warm the dictionaries in the background. Doing this inline blocks
    // Activate for ~10 seconds (SKK = 4–6 MB text parse, MeCab UniDic-Lite
    // sys.dic = ~188 MB) and the user sees the IME pill but can't
    // actually convert until it finishes. Background warmup lets the
    // mode UI come up immediately; the first Space-conversion that needs
    // the dict blocks on std::call_once inside GetGlobal (same total
    // latency on first use, but at least romaji-mode typing works
    // straight away).
    std::thread([]()
    {
        SkkDictionary::GetGlobal();
        MecabAnalyzer::GetGlobal();
        OutputDebugStringW(L"[GenerativeIME] dict warmup complete\n");
    }).detach();

    {
        wchar_t buf[128];
        swprintf_s(buf, L"[GenerativeIME] Activated this=%p msgWnd=%p clientId=%u\n",
                   this, m_hwndMsg, static_cast<unsigned>(m_tfClientId));
        OutputDebugStringW(buf);
    }
    return S_OK;
}

STDMETHODIMP CTextService::Deactivate()
{
    TrackPredictionContext(nullptr);
    ClearPendingRomaji();
    m_conversionEvents.Abandon(L"deactivated");
    {
        wchar_t buf[128];
        swprintf_s(buf, L"[GenerativeIME] Deactivate enter this=%p msgWnd=%p\n",
                   this, m_hwndMsg);
        OutputDebugStringW(buf);
    }
    if (m_pCandWnd)
    {
        m_pCandWnd->Destroy();
        delete m_pCandWnd;
        m_pCandWnd = nullptr;
    }
    if (m_pBadgeWnd)
    {
        m_pBadgeWnd->Destroy();
        delete m_pBadgeWnd;
        m_pBadgeWnd = nullptr;
    }
    if (m_pLearning)
    {
        delete m_pLearning;
        m_pLearning = nullptr;
    }
    UninitMessageWindow();
    UninitCompartmentSinks();
    UninitLangBarItem();
    // Intentionally do NOT call SetIMEStateCompartments(FALSE) here.
    // OPENCLOSE / INPUTMODE_CONVERSION live on the *global* compartment manager,
    // so they're shared across every CTextService instance in this process
    // (and there ARE multiple — TSF spins up a fresh instance per thread/doc
    // context). Clearing OPENCLOSE here flips the global state to FALSE and
    // silently turns off the IME for every other live instance — observed
    // symptom: pick "半角カナ" from the tray menu, then a sibling instance
    // Deactivates a frame later and your fresh HalfKatakana selection becomes
    // "A" (Off) until the user taps 半角/全角 to flip OPENCLOSE back.
    UninitPreservedKeys();
    UninitKeyEventSink();

    if (m_pThreadMgr)
    {
        m_pThreadMgr->Release();
        m_pThreadMgr = nullptr;
    }
    m_tfClientId = TF_CLIENTID_NULL;
    m_romajiBuffer.clear();
    OutputDebugStringW(L"[GenerativeIME] Deactivated\n");
    return S_OK;
}

HRESULT CTextService::InitKeyEventSink()
{
    if (!m_pThreadMgr) return E_UNEXPECTED;

    ITfKeystrokeMgr* pKeystrokeMgr = nullptr;
    HRESULT hr = m_pThreadMgr->QueryInterface(IID_ITfKeystrokeMgr, (void**)&pKeystrokeMgr);
    if (FAILED(hr)) return hr;

    hr = pKeystrokeMgr->AdviseKeyEventSink(m_tfClientId, this, TRUE);
    pKeystrokeMgr->Release();
    return hr;
}

void CTextService::UninitKeyEventSink()
{
    if (!m_pThreadMgr || m_tfClientId == TF_CLIENTID_NULL) return;

    ITfKeystrokeMgr* pKeystrokeMgr = nullptr;
    if (SUCCEEDED(m_pThreadMgr->QueryInterface(IID_ITfKeystrokeMgr, (void**)&pKeystrokeMgr)))
    {
        pKeystrokeMgr->UnadviseKeyEventSink(m_tfClientId);
        pKeystrokeMgr->Release();
    }
}

// Preserved keys are how TSF lets us claim system-level VKs (Han/Zen, IME-On,
// IME-Off, Kanji) without breaking the rest of the shell. The OS routes them
// through OnPreservedKey only while this text service is the active TIP and
// the focus is on a text input — exactly the scope we want.
HRESULT CTextService::InitPreservedKeys()
{
    if (!m_pThreadMgr || m_tfClientId == TF_CLIENTID_NULL) return E_UNEXPECTED;

    ITfKeystrokeMgr* pMgr = nullptr;
    HRESULT hr = m_pThreadMgr->QueryInterface(IID_ITfKeystrokeMgr, (void**)&pMgr);
    if (FAILED(hr) || !pMgr) return hr;

    // TF_MOD_IGNORE_ALL_MODIFIER (0x80000000) makes the preserved-key
    // hit fire regardless of modifier state. The Japanese 半角/全角 key
    // physically emits VK_KANJI on some layouts and VK_OEM_AUTO on
    // others, and Windows can synthesize an implicit Alt modifier for
    // the grave-accent scan code that carries VK_KANJI on 106/109
    // keyboards. Without IGNORE_ALL_MODIFIER the preserved-key entry
    // never matches on those boxes and 半角/全角 silently no-ops.
    constexpr UINT kIgnoreAllMods = 0x80000000;
    auto preserve = [&](REFGUID guid, UINT vk, UINT mod, const wchar_t* desc)
    {
        TF_PRESERVEDKEY pk = {vk, mod};
        pMgr->PreserveKey(m_tfClientId, guid, &pk, desc, static_cast<ULONG>(wcslen(desc)));
    };
    preserve(c_guidKeyKanji, VK_KANJI, kIgnoreAllMods, L"GenerativeIME Toggle");
    preserve(c_guidKeyImeOn, VK_OEM_AUTO, kIgnoreAllMods, L"GenerativeIME ON");
    preserve(c_guidKeyImeOff, VK_OEM_ENLW, kIgnoreAllMods, L"GenerativeIME OFF");
    // Ctrl+Shift+F5 → misconversion logger. We used to register this as
    // a preserved key too, but observationally OnPreservedKey never fired
    // (nor did OnKeyDown, because preserved-key registration blocks the
    // regular key-sink path). Rely on ShouldEat + OnKeyDown alone —
    // that's already working for other Ctrl-modified keys we claim.
    //
    // Modifier journey:
    //   - Ctrl+F5 alone: conflicts with browser hard-refresh; a preserved
    //     key would permanently steal that shortcut.
    //   - Ctrl+Alt+F5: preserved-key registration succeeded (HRESULT 0)
    //     but delivery silently failed — Alt is a menu-accelerator
    //     modifier the OS starts interpreting before TSF matches, and
    //     Ctrl+Alt can fold into AltGr on some paths.
    //   - Ctrl+Shift+F5 via preserved key: same silent-drop symptom.
    //     Some hosts appear to swallow Ctrl+Shift combos before TSF's
    //     InputProcessorProfiles gets a look at them.
    //   - Ctrl+Shift+F5 via OnKeyDown (ShouldEat claim): the ordinary
    //     key-sink path this project already uses for every other Ctrl-
    //     eaten combo. Works.

    pMgr->Release();
    return S_OK;
}

void CTextService::UninitPreservedKeys()
{
    if (!m_pThreadMgr || m_tfClientId == TF_CLIENTID_NULL) return;

    ITfKeystrokeMgr* pMgr = nullptr;
    if (FAILED(m_pThreadMgr->QueryInterface(IID_ITfKeystrokeMgr, (void**)&pMgr)) || !pMgr) return;

    TF_PRESERVEDKEY pk;
    pk = {VK_KANJI, 0};
    pMgr->UnpreserveKey(c_guidKeyKanji, &pk);
    pk = {VK_OEM_AUTO, 0};
    pMgr->UnpreserveKey(c_guidKeyImeOn, &pk);
    pk = {VK_OEM_ENLW, 0};
    pMgr->UnpreserveKey(c_guidKeyImeOff, &pk);
    // Best-effort UnpreserveKey in case an older DLL had it registered.
    pk = {VK_F5, TF_MOD_CONTROL | TF_MOD_SHIFT};
    pMgr->UnpreserveKey(c_guidKeyDebugLog, &pk);
    pk = {VK_F5, TF_MOD_CONTROL | TF_MOD_ALT};
    pMgr->UnpreserveKey(c_guidKeyDebugLog, &pk);
    pk = {VK_F5, TF_MOD_CONTROL};
    pMgr->UnpreserveKey(c_guidKeyDebugLog, &pk);

    pMgr->Release();
}

// Sets the OPENCLOSE and INPUTMODE_CONVERSION compartments so the OS / host
// app reflects "IME is ON, native (hiragana) mode" in the IME indicator.
//
// Critical: these must be set via the *global* compartment manager
// (ITfThreadMgr::GetGlobalCompartment), not the thread-level compartment
// manager you get from QueryInterface(IID_ITfCompartmentMgr) on the
// thread mgr. The Win11 Input Indicator reads global compartments for
// keyboard state and ignores thread-scoped writes — that's why our
// previous thread-scoped version returned hr=0x0 but the "あ"/branding
// icon never appeared.
HRESULT CTextService::SetIMEStateCompartments(BOOL enable)
{
    if (!m_pThreadMgr || m_tfClientId == TF_CLIENTID_NULL) return E_UNEXPECTED;

    ITfCompartmentMgr* pCompMgr = nullptr;
    HRESULT hr = m_pThreadMgr->GetGlobalCompartment(&pCompMgr);
    if (FAILED(hr) || !pCompMgr) return hr;

    HRESULT hrOpenClose = E_FAIL;
    {
        ITfCompartment* pComp = nullptr;
        if (SUCCEEDED(pCompMgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, &pComp)) && pComp)
        {
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_I4;
            v.lVal = enable ? 1 : 0;
            hrOpenClose = pComp->SetValue(m_tfClientId, &v);
            pComp->Release();
        }
    }

    HRESULT hrConvMode = E_FAIL;
    {
        ITfCompartment* pComp = nullptr;
        if (SUCCEEDED(pCompMgr->GetCompartment(GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION, &pComp)) && pComp)
        {
            VARIANT v;
            VariantInit(&v);
            v.vt = VT_I4;
            v.lVal = enable ? TF_CONVERSIONMODE_NATIVE : 0;
            hrConvMode = pComp->SetValue(m_tfClientId, &v);
            pComp->Release();
        }
    }

    pCompMgr->Release();

    wchar_t buf[160];
    swprintf_s(buf, L"[GenerativeIME]   global OPENCLOSE hr=0x%08X, INPUTMODE_CONVERSION hr=0x%08X\n",
               static_cast<unsigned>(hrOpenClose), static_cast<unsigned>(hrConvMode));
    OutputDebugStringW(buf);
    return SUCCEEDED(hrOpenClose) ? S_OK : hrOpenClose;
}

// Maps our display attribute GUID to a TfGuidAtom for cheap reuse in every edit
// session. Cached in g_gaDisplayAttributeInput. Doing this once on Activate
// rather than per-composition keeps the hot path off CoCreateInstance.
HRESULT CTextService::InitDisplayAttributeGuidAtom()
{
    ITfCategoryMgr* pCategoryMgr = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_TF_CategoryMgr, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_ITfCategoryMgr, reinterpret_cast<void**>(&pCategoryMgr));
    if (FAILED(hr) || !pCategoryMgr) return hr;

    hr = pCategoryMgr->RegisterGUID(c_guidDisplayAttributeInput, &g_gaDisplayAttributeInput);
    if (SUCCEEDED(hr))
    {
        // Best-effort: BunsetsuFocus is only used by Phase B and we'd rather
        // run without per-bunsetsu highlighting than fail Activate.
        HRESULT hr2 = pCategoryMgr->RegisterGUID(c_guidDisplayAttributeBunsetsuFocus,
                                                 &g_gaDisplayAttributeBunsetsuFocus);
        wchar_t buf[160];
        swprintf_s(buf,
                   L"[GenerativeIME] RegisterGUID(BunsetsuFocus) hr=0x%08X atom=0x%08X\n",
                   static_cast<unsigned>(hr2), static_cast<unsigned>(g_gaDisplayAttributeBunsetsuFocus));
        OutputDebugStringW(buf);

        pCategoryMgr->RegisterGUID(c_guidDisplayAttributeBunsetsuFocusMulti,
                                   &g_gaDisplayAttributeBunsetsuFocusMulti);

        for (size_t i = 0; i < c_bunsetsuSlotCount; ++i)
        {
            pCategoryMgr->RegisterGUID(c_guidDisplayAttributeBunsetsuSlots[i],
                                       &g_gaDisplayAttributeBunsetsuSlots[i]);
        }
    }
    pCategoryMgr->Release();
    return hr;
}

// Registers our LangBarItem with the system's ITfLangBarItemMgr so the Win11
// Input Indicator can read its icon/text and render "あ" in the system tray.
// Without this the tray shows just the language name ("日本") since the OS
// can't find any mode UI for the text service.
HRESULT CTextService::InitLangBarItem()
{
    if (!m_pThreadMgr) return E_UNEXPECTED;
    if (m_pLangBarItem)
    {
        OutputDebugStringW(L"[GenerativeIME] LangBar: already initialized, skip\n");
        return S_OK;
    }

    ITfLangBarItemMgr* pMgr = nullptr;
    HRESULT hr = m_pThreadMgr->QueryInterface(IID_ITfLangBarItemMgr, (void**)&pMgr);
    if (FAILED(hr) || !pMgr)
    {
        wchar_t b[120];
        swprintf_s(b, L"[GenerativeIME] LangBar: QI(ITfLangBarItemMgr) failed hr=0x%08X\n", static_cast<unsigned>(hr));
        OutputDebugStringW(b);
        return hr;
    }

    m_pLangBarItem = new CLangBarItemButton(this);
    if (!m_pLangBarItem)
    {
        pMgr->Release();
        return E_OUTOFMEMORY;
    }

    hr = pMgr->AddItem(m_pLangBarItem);
    wchar_t b[120];
    swprintf_s(b, L"[GenerativeIME] LangBar: AddItem hr=0x%08X (item=%p)\n", static_cast<unsigned>(hr), m_pLangBarItem);
    OutputDebugStringW(b);
    if (FAILED(hr))
    {
        m_pLangBarItem->Release();
        m_pLangBarItem = nullptr;
    }
    pMgr->Release();
    return hr;
}

void CTextService::UninitLangBarItem()
{
    if (!m_pLangBarItem) return;
    if (m_pThreadMgr)
    {
        ITfLangBarItemMgr* pMgr = nullptr;
        if (SUCCEEDED(m_pThreadMgr->QueryInterface(IID_ITfLangBarItemMgr, (void**)&pMgr)) && pMgr)
        {
            pMgr->RemoveItem(m_pLangBarItem);
            pMgr->Release();
        }
    }
    m_pLangBarItem->Release();
    m_pLangBarItem = nullptr;
}

// Hooks up sinks on the OPENCLOSE and INPUTMODE_CONVERSION global compartments
// so we get OnChange callbacks whenever the user toggles IME mode (e.g. via
// Half/Full-width key) or another component flips the conversion mode. Without
// this, our SetIMEStateCompartments(TRUE) at Activate would lock us "always on"
// from our own view and we'd keep eating alpha keys after the user pressed
// Half/Full-width to turn the IME off.
HRESULT CTextService::InitCompartmentSinks()
{
    if (!m_pThreadMgr) return E_UNEXPECTED;
    // Idempotent guard: if Activate is called a second time without an
    // intervening Deactivate, don't double-advise — that would compound
    // OnChange callbacks per real change and slow the shell down.
    if (m_pCompOpenClose || m_pCompConvMode) return S_OK;

    ITfCompartmentMgr* pCompMgr = nullptr;
    HRESULT hr = m_pThreadMgr->GetGlobalCompartment(&pCompMgr);
    if (FAILED(hr) || !pCompMgr) return hr;

    auto advise = [this](ITfCompartmentMgr* pMgr, REFGUID guid,
                         ITfCompartment** ppKeep, DWORD* pCookie) -> HRESULT
    {
        ITfCompartment* pComp = nullptr;
        HRESULT h = pMgr->GetCompartment(guid, &pComp);
        if (FAILED(h) || !pComp) return h;

        ITfSource* pSource = nullptr;
        h = pComp->QueryInterface(IID_ITfSource, (void**)&pSource);
        if (FAILED(h) || !pSource)
        {
            pComp->Release();
            return h;
        }

        h = pSource->AdviseSink(IID_ITfCompartmentEventSink,
                                static_cast<ITfCompartmentEventSink*>(this), pCookie);
        pSource->Release();

        if (FAILED(h))
        {
            pComp->Release();
            return h;
        }
        *ppKeep = pComp; // hand off ownership
        return S_OK;
    };

    HRESULT hrOpen = advise(pCompMgr, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE,
                            &m_pCompOpenClose, &m_dwCookieOpenClose);
    HRESULT hrConv = advise(pCompMgr, GUID_COMPARTMENT_KEYBOARD_INPUTMODE_CONVERSION,
                            &m_pCompConvMode, &m_dwCookieConvMode);

    pCompMgr->Release();
    return SUCCEEDED(hrOpen) ? S_OK : hrOpen;
}

void CTextService::UninitCompartmentSinks()
{
    auto unadvise = [](ITfCompartment** ppComp, DWORD* pCookie)
    {
        if (!*ppComp) return;
        ITfSource* pSource = nullptr;
        if (SUCCEEDED((*ppComp)->QueryInterface(IID_ITfSource, (void**)&pSource)) && pSource)
        {
            if (*pCookie != TF_INVALID_COOKIE) pSource->UnadviseSink(*pCookie);
            pSource->Release();
        }
        (*ppComp)->Release();
        *ppComp = nullptr;
        *pCookie = TF_INVALID_COOKIE;
    };
    unadvise(&m_pCompOpenClose, &m_dwCookieOpenClose);
    unadvise(&m_pCompConvMode, &m_dwCookieConvMode);
}

// Reads current OPENCLOSE value and propagates to m_isImeOn + LangBarItem.
// Used both at Activate time (to pick up state set by us or any prior session)
// and from OnChange when the value flips at runtime.
void CTextService::SyncImeStateFromCompartments()
{
    if (!m_pCompOpenClose) return;
    VARIANT v;
    VariantInit(&v);
    if (SUCCEEDED(m_pCompOpenClose->GetValue(&v)))
    {
        BOOL newOn = (v.vt == VT_I4 && v.lVal != 0);
        if (newOn != m_isImeOn)
        {
            m_isImeOn = newOn;
            if (m_pLangBarItem) m_pLangBarItem->UpdateMode();
            // Drop any in-flight composition state when the user toggles off
            // so we don't strand half-typed romaji once the user comes back on.
            if (!m_isImeOn) m_romajiBuffer.clear();
        }
        VariantClear(&v);
    }
}

// Writes the OPENCLOSE compartment; our OnChange sink then propagates the
// new value into m_isImeOn and repaints the LangBar button.
void CTextService::SetImeOpenClose(BOOL on)
{
    if (!m_pCompOpenClose) return;
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_I4;
    v.lVal = on ? 1 : 0;
    m_pCompOpenClose->SetValue(m_tfClientId, &v);
}

STDMETHODIMP CTextService::OnChange(REFGUID rguid)
{
    if (IsEqualGUID(rguid, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE))
    {
        SyncImeStateFromCompartments();
    }
    return S_OK;
}

static std::wstring SahenAfterParticle(const std::wstring& reading,
    const SkkDictionary& skk, const MecabAnalyzer& analyzer)
{
    // The dictionary entry for 拡張子 is valid in isolation. After を,
    // 拡張 + し also explains the particle and the verb ending.
    static constexpr std::wstring_view endings[] = {
        L"する", L"した", L"して", L"します", L"しました", L"しない", L"し"
    };
    for (const auto ending : endings)
    {
        if (!reading.ends_with(ending) || reading.size() < ending.size() + 3) continue;
        const auto stem = reading.substr(0, reading.size() - ending.size());
        if (!skk.HasDirectEntry(stem) || skk.IsUserDictReading(stem)) continue;
        const auto nouns = skk.Lookup(stem);
        for (size_t i = 0; i < nouns.size() && i < 3; ++i)
        {
            const auto parsed = analyzer.Analyze(nouns[i]);
            if (parsed.size() == 1 && parsed[0].canTakeSuru && parsed[0].lemmaReading == stem)
                return nouns[i] + std::wstring(ending);
        }
    }
    return {};
}

bool CTextService::TrySplitLeadingParticle(ITfContext* pContext, const std::wstring& reading)
{
    static const std::wstring particles = L"はをへがのにでとも";
    if (reading.size() < 5 || particles.find(reading.front()) == std::wstring::npos) return false;
    auto* skk = SkkDictionary::GetGlobal();
    auto* analyzer = MecabAnalyzer::GetGlobal();
    if (!skk || !skk->IsLoaded() || !analyzer || !analyzer->IsReady() || skk->HasDirectEntry(reading)) return false;
    const auto morphemes = analyzer->Analyze(reading);
    if (morphemes.empty()) return false;
    // A recognized lexical stem is not a particle merely because its tail
    // has a dictionary homophone (とどきました -> と + どきました).
    const auto& head = morphemes.front();
    if (head.surface.size() != 1) return false;
    const bool connective = head.pos == L"接続詞" && head.surface == L"で";
    if (head.pos != L"助詞" && head.pos != L"助動詞" && !connective) return false;
    const auto tailReading = reading.substr(1);
    const bool userWord = skk->IsUserDictReading(tailReading);
    auto preferred = !userWord &&
        std::wstring_view(L"をがにでと").find(reading.front()) != std::wstring_view::npos
        ? SahenAfterParticle(tailReading, *skk, *analyzer) : std::wstring{};
    if (preferred.empty())
    {
        if (connective) return false;
        auto hits = skk->Lookup(tailReading);
        if (hits.empty()) return false;
        if (!userWord) hits = bunsetsu::MergeMecabVerbForms(tailReading, *analyzer, hits, skk);
        if (!hits.empty() && (userWord || skk->HasDirectEntry(tailReading) ||
            bunsetsu::ReadsAs(hits.front(), tailReading, *analyzer))) preferred = hits.front();
    }
    Bunsetsu particle{reading.substr(0, 1), {reading.substr(0, 1)}, 0};
    auto tail = bunsetsu::MakeBunsetsuFromReading(tailReading, analyzer, skk);
    // Resize deliberately starts on the raw reading. On initial conversion
    // prefer a verified spelling, keeping kana available for selection.
    if (!preferred.empty())
    {
        const auto hit = std::find(tail.candidates.begin(), tail.candidates.end(), preferred);
        if (hit == tail.candidates.end()) tail.candidates.insert(tail.candidates.begin(), std::move(preferred));
        else std::rotate(tail.candidates.begin(), hit, hit + 1);
    }
    // Dictionary evidence can suggest a boundary, never authorize a commit.
    EnterBunsetsuMode({std::move(particle), std::move(tail)}, pContext);
    return true;
}

void CTextService::PrepareInitialCandidates(const std::wstring& reading,
                                            std::vector<std::wstring>& words, size_t count)
{
    if (m_candidateUpdates != CandidateUpdates::Fixed || count < 2 || count > words.size()) return;
    // Mask and alphabet variants after the dictionary prefix must keep their positions.
    std::vector<std::wstring> prefix(words.begin(), words.begin() + count);
    const auto prev = contextranking::Context(m_docContext, m_recentContext).first;
    if (!prev.empty())
    {
        const auto compound = dictionarycontext::PreferredCandidate(prev, reading, prefix,
            MecabAnalyzer::GetGlobal(), SkkDictionary::GetGlobal());
        if (!compound.empty()) prefix = dictionarycontext::Promote(prefix, compound);
    }
    prefix = contextranking::PreferKatakana(prefix);
    std::move(prefix.begin(), prefix.end(), words.begin());
}

static void AvoidExcludedPhrase(std::vector<Bunsetsu>& parts, LearningStore* learning)
{
    if (!learning || parts.size() < 2) return;
    std::wstring reading;
    for (const auto& part : parts) reading += part.reading;
    // Use one snapshot so testing alternatives never takes a file lock per candidate.
    const auto excluded = learning->ExcludedCandidates(reading);
    if (excluded.empty()) return;
    const auto shown = bunsetsu::JoinSelected(parts);
    if (!excluded.contains(shown)) return;

    // Prefer a single substitution near the end. A phrase exclusion must not
    // remove a word from its own candidate list or override an explicit pick.
    size_t offset = shown.size();
    for (auto it = parts.rbegin(); it != parts.rend(); ++it)
    {
        auto& part = *it;
        const auto length = part.Selected().size();
        offset -= length;
        if (part.selected || part.candidates.empty()) continue;
        for (auto alt = part.candidates.begin() + 1; alt != part.candidates.end(); ++alt)
        {
            if (alt->empty()) continue;
            auto phrase = shown;
            phrase.replace(offset, length, *alt);
            if (excluded.contains(phrase)) continue;
            std::rotate(part.candidates.begin(), alt, alt + 1);
            return;
        }
    }
    // Some clauses have only one spelling. Preserve their boundaries and
    // leave the converted forms available for deliberate selection.
    for (auto& part : parts)
    {
        if (part.selected || part.Selected() == part.reading) continue;
        std::erase(part.candidates, part.reading);
        part.candidates.insert(part.candidates.begin(), part.reading);
    }
}

static std::vector<Bunsetsu> GroupForConversion(const std::wstring& reading, std::vector<Bunsetsu> parts,
    MecabAnalyzer* mecab, SkkDictionary* skk, LearningStore* learning)
{
    const auto raw = mecab->Analyze(reading);
    const auto unknownSymbols = std::count_if(raw.begin(), raw.end(), [](const auto& m) {
        return m.pos == L"記号" && m.surface.size() == 1 &&
            m.surface[0] >= 0x3041 && m.surface[0] <= 0x3096;
    });
    const bool hasGrammar = std::any_of(raw.begin(), raw.end(), [](const auto& m) {
        return m.pos == L"助詞" || m.pos == L"助動詞";
    });
    // Symbol-fragmented unknown names need a whole-word kana
    // alternative; appending it to one clause duplicates the tail.
    if (unknownSymbols >= 2 && !hasGrammar)
    {
        auto whole = bunsetsu::MakeBunsetsuFromReading(reading, mecab, skk);
        const auto combined = bunsetsu::JoinSelected(parts);
        whole.candidates.erase(std::remove(whole.candidates.begin(), whole.candidates.end(), combined),
            whole.candidates.end());
        whole.candidates.insert(whole.candidates.begin(), combined);
        parts = {std::move(whole)};
    }
    if (learning)
    {
        parts = bunsetsu::MergeByLearning(std::move(parts),
                                          learning,
                                          AppContext::Capture());
        for (auto& b : parts)
        {
            if (!b.reading.empty() && !b.candidates.empty())
            {
                b.candidates = learning->Reorder(b.reading, b.candidates, true);
                b.selected = 0;
            }
        }
    }
    // Group morphemes into natural Japanese bunsetsu (文節:
    // content word + suffixes/particles/auxiliaries) so clause
    // navigation, Ctrl+1..9 jump badges, and tint rotation align
    // with natural linguistic boundaries.
    parts = bunsetsu::GroupIntoBunsetsu(std::move(parts), *mecab, skk);
    if (learning)
    {
        parts = bunsetsu::MergeByLearning(std::move(parts),
                                          learning,
                                          AppContext::Capture());
    }
    return parts;
}

void CTextService::TryConvertAsync(ITfContext* pContext)
{
    if (!pContext) return;
    // Rebuilding from the romaji buffer would lose the user's adjusted boundaries.
    if (InBunsetsuMode() && m_compositionConverted && m_pComposition)
    {
        RepaintBunsetsu(pContext);
        return;
    }
    if (!m_hwndMsg) return;
    if (InBunsetsuMode()) LeaveBunsetsuMode();
    m_fkeyConvertedText.clear();

    // An explicit conversion supersedes any speculative predictions — the
    // candidate window is about to show conversion results, so key routing
    // must fall back to the normal cycle-on-Space behavior.
    m_predictionActive = false;
    m_predictionReadings.clear();

    // Normal path: derive the reading from the romaji typed so far.
    // Reconvert path: the caller pre-loads m_lastReading with the host's
    // selected morpheme reading and clears m_romajiBuffer, so we fall
    // back to m_lastReading when the buffer is empty.
    std::wstring reading;
    if (!m_romajiBuffer.empty())
    {
        auto r = romaji::Convert(m_romajiBuffer);
        reading = r.hira + romaji::FinalizeTrailingN(r.remaining);
    }
    if (reading.empty()) reading = m_lastReading;
    if (reading.empty()) return;

    const auto eventContext = contextranking::Context(m_docContext, m_recentContext);
    m_conversionEvents.Begin(reading, eventContext.first, eventContext.second);

    // Punctuation pair fast path. If the composition currently shows a
    // single full/half-width punctuation char (typed via IsSymbolKey
    // earlier), Space opens a tiny 2-item candidate window so the user
    // can swap between the typed form and its counterpart (「！」⇔「!」).
    // The typed form sits at index 0 so a plain Enter keeps what the
    // user got; ↓/Space picks the other one.
    if (m_pCandWnd)
    {
        std::wstring display = DisplayForMode(m_romajiBuffer, m_imeMode);
        auto puncts = symbols::PunctPairs(display);
        if (!puncts.empty())
        {
            // Emoji forms of the punctuation (！ → ❗/❕, ？ → ❓/❔ via
            // SKK-JISYO.emoji) join behind the width pair. The typed form
            // keeps index 0, so a bare Enter still commits what was typed.
            if (auto* skk = SkkDictionary::GetGlobal(); skk && skk->IsLoaded())
            {
                for (auto& c : skk->Lookup(display))
                {
                    if (std::find(puncts.begin(), puncts.end(), c) == puncts.end())
                        puncts.push_back(std::move(c));
                }
            }
            m_lastReading = display;
            m_pCandWnd->SetCandidates(puncts);
            CaptureConversionEvent(L"proposal", L"punctuation");
            m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
            ApplyCandidateSelection(pContext);
            return;
        }
    }

    // Alphanumeric width/case fast path. When the composition is an all-
    // letter/digit run — e.g. 「ＩＭＥ」 typed via Shift+alpha in 全角ひらがな
    // mode — Space opens a candidate window offering the full/half-width and
    // upper/lower-case forms (ＩＭＥ / IME / ime / ｉｍｅ). The typed form sits
    // at index 0 so a bare Enter keeps it; ↓/Space cycles the alternates.
    // Runs before the SKK/MeCab path because these have no kanji reading.
    if (m_pCandWnd)
    {
        std::wstring display = DisplayForMode(m_romajiBuffer, m_imeMode);
        auto variants = symbols::AsciiWidthCaseVariants(display);
        if (variants.size() > 1)
        {
            // Also offer the kana the letters would have produced as romaji,
            // so someone who typed Shift+I,M,E can still reach 「いめ / イメ /
            // ｲﾒ」 without retyping. Only when the whole run parses cleanly to
            // kana (no leftover consonants) — otherwise the letters aren't a
            // valid reading and we skip the kana forms.
            std::wstring ascii;
            ascii.reserve(display.size());
            for (wchar_t c : display)
            {
                if (c >= 0xFF21 && c <= 0xFF3A) ascii.push_back(static_cast<wchar_t>(c - 0xFF21 + L'a'));
                else if (c >= 0xFF41 && c <= 0xFF5A) ascii.push_back(static_cast<wchar_t>(c - 0xFF41 + L'a'));
                else if (c >= L'A' && c <= L'Z') ascii.push_back(static_cast<wchar_t>(c - L'A' + L'a'));
                else if (c >= 0xFF10 && c <= 0xFF19) ascii.push_back(static_cast<wchar_t>(c - 0xFF10 + L'0'));
                else ascii.push_back(c);
            }
            auto r = romaji::Convert(ascii);
            if (r.remaining.empty() && !r.hira.empty())
            {
                std::wstring hira = r.hira;
                std::wstring kata = ToFullKatakana(hira);
                std::wstring half = ToHalfKatakana(kata);
                for (const std::wstring& k : {hira, kata, half})
                    if (std::find(variants.begin(), variants.end(), k) == variants.end())
                        variants.push_back(k);
            }
            // Acronym expansion: 「ＩＭＦ」→ 国際通貨基金 / International
            // Monetary Fund. Keyed on the half-width UPPERCASE form so both
            // 「ＩＭＦ」and 「ｉｍｆ」reach the same entry.
            std::wstring upper = ascii;
            for (auto& c : upper)
                if (c >= L'a' && c <= L'z') c = static_cast<wchar_t>(c - L'a' + L'A');
            auto dictExpansions = symbols::AcronymExpansions(upper);
            for (const auto& e : dictExpansions)
                if (std::find(variants.begin(), variants.end(), e) == variants.end())
                    variants.push_back(e);
            // Single-letter glyph variants (🇯/Ⓙ/ⓙ for "j"). The alnum
            // path is where a bare "j" lands (it's a valid alphanumeric
            // run of length 1), so this is where the regional-indicator
            // form has to be surfaced — the whole-reading fav path below
            // never fires for a fresh "j".
            for (auto& lv : symbols::LetterVariants(ascii))
            {
                if (std::find(variants.begin(), variants.end(), lv) == variants.end())
                    variants.push_back(lv);
            }
            // Two-letter ISO code → country flag emoji ("jp" → 🇯🇵).
            // Runs after AcronymExpansions so "us" still shows US /
            // United States above the flag, matching the "typed form is
            // the default" contract; the flag rides at the tail as an
            // extra option.
            for (auto& fl : symbols::FlagFromIso2(ascii))
            {
                if (std::find(variants.begin(), variants.end(), fl) == variants.end())
                    variants.push_back(fl);
            }
            m_lastReading = display;
            m_pCandWnd->SetCandidates(variants);
            CaptureConversionEvent(L"proposal", L"letter_variants");
            m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
            ApplyCandidateSelection(pContext);

            // LLM-driven acronym expansion (Ollama path) lived here through
            // Phase 3; removed in Phase 4 撤去. Built-in dict expansions
            // above are still applied; unknown acronyms simply show the
            // width/case variants.
            return;
        }
    }

    // Whole-reading learning fav fast path. If the user previously
    // committed something for this EXACT composite reading (e.g.
    // "こうほうぃんどう" → "候補ウィンドウ" via a bunsetsu commit), show
    // it as the top candidate immediately — no MeCab fragmentation.
    //
    // The fav sits at position 0, but we ALSO stack the SKK direct hits
    // behind it so the user can Space through to alternate homophones
    // without having to blacklist the fav first. Without this, a single
    // learned pick like 「かんじ→感じ」 permanently blocks reaching
    // 漢字/幹事/監事 for that reading. Contextual reranking may demote the fav.
    if (m_pLearning && m_pCandWnd)
    {
        // All processes use the latest shared learning. Context is retained
        // as commit provenance, not as a separate favorite priority.
        AppContext ctx = AppContext::Capture();
        std::wstring fav = m_pLearning->GetFav(reading, ctx);
        if (!fav.empty())
        {
            std::vector<std::wstring> cands = {fav};
            auto addUnique = [&cands](std::wstring c)
            {
                if (c.empty()) return;
                if (std::find(cands.begin(), cands.end(), c) == cands.end())
                    cands.push_back(std::move(c));
            };

            // Symbol dictionary hits (arrows, ℃, ㎢, bracket-pair variants,
            // etc.). Without this the fav path swallows non-SKK-covered
            // candidates the normal path would have shown — a fav learned
            // for a bracket-pair reading, for example, would hide the other
            // 8 bracket-pair variants entirely.
            for (auto& c : symbols::LookupAll(reading)) addUnique(std::move(c));

            if (auto* skk = SkkDictionary::GetGlobal(); skk && skk->IsLoaded())
            {
                auto hits = skk->Lookup(reading);
                // Same ReadsAs guard as the SKK direct-hit path below: drop
                // okuri-ari-synthesized garbage unless the reading has an
                // explicit direct entry the dict maintainer wrote by hand.
                if (!hits.empty() && !skk->HasDirectEntry(reading))
                {
                    if (auto* mecab = MecabAnalyzer::GetGlobal(); mecab && mecab->IsReady())
                    {
                        std::vector<std::wstring> clean;
                        clean.reserve(hits.size());
                        for (auto& c : hits)
                        {
                            if (skk->IsSupplementalCandidate(reading, c) || bunsetsu::ReadsAs(c, reading, *mecab))
                                clean.push_back(std::move(c));
                        }
                        hits = std::move(clean);
                    }
                }
                // Promote corpus-preferred alternate to position 1 so Space
                // through the fav lands on the modern-preferred candidate
                // before random SKK homophones. e.g. fav=会 for かい keeps
                // 会 at 0 but reorders the rest so 回 (from ModernRanking)
                // appears BEFORE 快/介/回転… of raw SKK order.
                std::vector<std::wstring> tail = modernranking::PromoteToTop(
                    reading, std::vector<std::wstring>(hits));
                // Reconstruct conjugated verb/adjective forms from SKK
                // okuri-stem entries via MeCab, matching the SKK-only path
                // (line 1369). e.g. ちいさい has no direct SKK entry, only
                // ちいさi /小さ/; MergeMecabVerbForms glues that back into
                // 「小さい」. Without this the fav path stops at the raw SKK
                // stem and the user never sees the conjugated kanji form.
                if (auto* mecab = MecabAnalyzer::GetGlobal();
                    mecab && mecab->IsReady() && !skk->IsUserDictReading(reading))
                {
                    tail = bunsetsu::MergeMecabVerbForms(reading, *mecab, tail, skk);
                    // A learned phrase can outlive a bad segmentation. Whole-word
                    // lookup alone then leaves no way to choose the corrected form.
                    if (cands.size() == 1 && tail.empty())
                    {
                        const auto parts = bunsetsu::SplitMecab(reading, *mecab, skk);
                        std::wstring covered;
                        for (const auto& part : parts) covered += part.reading;
                        if (covered == reading)
                        {
                            addUnique(bunsetsu::JoinSelected(parts));
                        }
                    }
                }
                for (auto& c : tail) addUnique(std::move(c));
            }
            // Filtering only the reconstructed phrase lets excluded SKK homophones reappear.
            cands = m_pLearning->Reorder(reading, cands, true);
            const size_t reorderable = cands.size();
            // Sensitive-reading mask variants (opt-in per-reading via
            // masks::Variants) appended at the end so a user can pick
            // ち〇ぽ / 〇んぽ / ちん〇 without leaving the composition.
            // Non-sensitive readings return empty and are unaffected.
            for (auto& m : masks::Variants(reading)) addUnique(std::move(m));
            for (auto& a : alphaspell::Spell(reading)) addUnique(std::move(a));
            // Letter-glyph variants (ｗ/W/Ｗ/🇼/Ⓦ/…) so a learned pick like
            // 「w→🇼」 doesn't lock the other forms out of reach.
            for (auto& lv : symbols::LetterVariants(reading)) addUnique(std::move(lv));
            m_lastReading = reading;
            PrepareInitialCandidates(reading, cands, reorderable);
            m_pCandWnd->SetCandidates(cands);
            CaptureConversionEvent(L"proposal", L"learning_skk_mecab");
            m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
            ApplyCandidateSelection(pContext);
            wchar_t logbuf[200];
            swprintf_s(logbuf,
                       L"[GenerativeIME] Whole-reading fav fast path: reading=%s fav=%s (%zu total cands)\n",
                       reading.c_str(), fav.c_str(), cands.size());
            OutputDebugStringW(logbuf);
            StartDebertaReorderAsync(pContext, reading, cands, reorderable);
            return;
        }
    }

    // A particle boundary would hide a correction saved for the entire reading.
    if (TrySplitLeadingParticle(pContext, reading)) return;

    // ドキュメント文脈バイアス fast path: the reading matches a word that
    // already appears in the text around the caret — the user is very
    // likely retyping it, so surface the document's form first. Sits BELOW
    // the learning fav (an explicit past pick beats ambient document
    // vocabulary) and ABOVE the symbol / SKK paths. The map itself is
    // volatile per-document data; a pick here reaches LearningStore only
    // through the normal commit path, like any other candidate.
    if (m_pCandWnd && !m_docVocab.empty())
    {
        auto dv = m_docVocab.find(reading);
        if (dv != m_docVocab.end() && dv->second != reading &&
            (!m_pLearning || !m_pLearning->IsBlacklisted(reading, dv->second)))
        {
            std::vector<std::wstring> cands = {dv->second};
            // Stack SKK hits behind the document word so Space can still
            // reach the ordinary homophones (same shape as the fav path).
            if (auto* skk = SkkDictionary::GetGlobal(); skk && skk->IsLoaded())
            {
                auto hits = skk->Lookup(reading);
                if (!hits.empty() && !skk->HasDirectEntry(reading))
                {
                    if (auto* mecab = MecabAnalyzer::GetGlobal(); mecab && mecab->IsReady())
                    {
                        std::vector<std::wstring> clean;
                        clean.reserve(hits.size());
                        for (auto& c : hits)
                        {
                            if (skk->IsSupplementalCandidate(reading, c) || bunsetsu::ReadsAs(c, reading, *mecab))
                                clean.push_back(std::move(c));
                        }
                        hits = std::move(clean);
                    }
                }
                std::vector<std::wstring> tail = modernranking::PromoteToTop(
                    reading, std::vector<std::wstring>(hits));
                for (auto& c : tail)
                {
                    if (std::find(cands.begin(), cands.end(), c) == cands.end())
                        cands.push_back(std::move(c));
                }
            }
            if (m_pLearning) cands = m_pLearning->Reorder(reading, cands, true);
            const size_t reorderable = cands.size();
            for (auto& mv : masks::Variants(reading))
            {
                if (std::find(cands.begin(), cands.end(), mv) == cands.end())
                    cands.push_back(std::move(mv));
            }
            for (auto& a : alphaspell::Spell(reading))
            {
                if (std::find(cands.begin(), cands.end(), a) == cands.end())
                    cands.push_back(std::move(a));
            }
            m_lastReading = reading;
            PrepareInitialCandidates(reading, cands, reorderable);
            m_pCandWnd->SetCandidates(cands);
            CaptureConversionEvent(L"proposal", L"document_vocabulary_skk");
            m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
            ApplyCandidateSelection(pContext);
            wchar_t logbuf[200];
            swprintf_s(logbuf,
                       L"[GenerativeIME] DocVocab fast path: reading=%s word=%s (%zu total cands)\n",
                       reading.c_str(), dv->second.c_str(), cands.size());
            OutputDebugStringW(logbuf);
            StartDebertaReorderAsync(pContext, reading, cands, reorderable, L"", L"");
            return;
        }
    }

    // Local symbol dictionary first: instant, no LLM round-trip. If we get
    // a hit, show that and short-circuit — the user typed "やじるし" because
    // they want an arrow, not whatever the model would guess at.
    auto symHits = symbols::LookupAll(reading);
    if (!symHits.empty() && m_pCandWnd)
    {
        // Kanji-containing homophones outrank the symbol. ちいさい typed
        // by a user in prose is 小さい 99% of the time; the "<" alternate
        // still needs to be reachable via ↓/Space, but should not sit at
        // position 0. Same for おおきい/大きい, みまん/未満, たかい/高い etc.
        // Kanji-check: a candidate contains at least one CJK Unified char.
        // Non-kanji SKK hits (ぷらす → ＋ is the SKK entry for ぷらす —
        // fullwidth, same glyph family as the symbol dict's ＋) stay OFF
        // the priority track so the ASCII + at symHits[0] remains default.
        auto hasKanji = [](const std::wstring& s) -> bool
        {
            for (wchar_t c : s)
            {
                if ((c >= 0x4E00 && c <= 0x9FFF) || // CJK Unified Ideographs
                    (c >= 0x3400 && c <= 0x4DBF)) // CJK Extension A
                    return true;
            }
            return false;
        };

        std::vector<std::wstring> kanjiHead;
        std::vector<std::wstring> otherTail;

        // (a) MeCab conjugation reconstruction — handles adjectives / verbs
        //     that SKK stores as an okuri stem (ちいさい has no direct SKK
        //     entry, only ちいさi /小さ/; MergeMecabVerbForms glues that
        //     back into the kanji 「小さい」). Pass SKK so the merge bows
        //     out for readings with direct entries (かいさい ⇒ don't stitch
        //     「回際」 over the SKK-authoritative 開催).
        if (auto* mecab = MecabAnalyzer::GetGlobal(); mecab && mecab->IsReady())
        {
            auto* skk = SkkDictionary::GetGlobal();
            auto mecabForms = bunsetsu::MergeMecabVerbForms(reading, *mecab, {},
                                                           (skk && skk->IsLoaded()) ? skk : nullptr);
            for (auto& c : mecabForms)
            {
                if (hasKanji(c) && std::find(kanjiHead.begin(), kanjiHead.end(), c) == kanjiHead.end())
                    kanjiHead.push_back(std::move(c));
            }
        }

        // (b) SKK direct hits (大きい, 未満, 語/碁/後 for ご, 山/産 for さん,
        //     etc.). Same okuri-ari garbage filter as the main SKK path.
        if (auto* skk = SkkDictionary::GetGlobal(); skk && skk->IsLoaded())
        {
            auto hits = skk->Lookup(reading);
            if (!hits.empty() && !skk->HasDirectEntry(reading))
            {
                if (auto* mecab = MecabAnalyzer::GetGlobal(); mecab && mecab->IsReady())
                {
                    std::vector<std::wstring> clean;
                    clean.reserve(hits.size());
                    for (auto& c : hits)
                    {
                        if (skk->IsSupplementalCandidate(reading, c) || bunsetsu::ReadsAs(c, reading, *mecab))
                            clean.push_back(std::move(c));
                    }
                    hits = std::move(clean);
                }
            }
            for (auto& c : hits)
            {
                auto& dst = hasKanji(c) ? kanjiHead : otherTail;
                if (std::find(dst.begin(), dst.end(), c) == dst.end())
                    dst.push_back(std::move(c));
            }
        }

        // (c) Symbols keep the middle. Dedup vs kanjiHead / otherTail so
        //     a symbol form the SKK dict already emitted (ぷらす → ＋)
        //     doesn't get re-added.
        std::vector<std::wstring> cands;
        cands.reserve(kanjiHead.size() + symHits.size() + otherTail.size());
        for (auto& c : kanjiHead) cands.push_back(std::move(c));
        for (auto& c : symHits)
        {
            if (std::find(cands.begin(), cands.end(), c) == cands.end())
                cands.push_back(std::move(c));
        }
        for (auto& c : otherTail)
        {
            if (std::find(cands.begin(), cands.end(), c) == cands.end())
                cands.push_back(std::move(c));
        }

        if (m_pLearning) cands = m_pLearning->Reorder(reading, cands, true);
        cands = contextranking::PreferKatakana(cands);
        m_lastReading = reading;
        m_pCandWnd->SetCandidates(cands);
        CaptureConversionEvent(L"proposal", L"symbols_skk");
        m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
        ApplyCandidateSelection(pContext);
        return;
    }

    // SKK dictionary second: a real reading→word dictionary purpose-built for
    // IME use. Gives us correct, dictionary-grade conversions for known words
    // without an LLM round-trip and without the model's hallucination problem
    // (gemma4:12b will happily invent "丁寧解" for "ていれいかい" if asked).
    if (auto* skk = SkkDictionary::GetGlobal(); skk && skk->IsLoaded())
    {
        auto skkHits = skk->Lookup(reading);

        // Filter out okuri-ari-synthesized entries whose kanji doesn't
        // read back as `reading` via MeCab. SkkDictionary::Load flattens
        // 「ですg /出過/」and「あかるi /明/」into m_entries so a bare
        // Lookup("です") returns [出過] — but 出過 reads as ですぎ
        // (出/で + 過/すぎ), not です. Without this filter the whole-
        // reading SKK path pins 出過 at bare-Enter default for「です」
        // and blocks MeCab's saner「です」kana-passthrough. If NO hits
        // read cleanly, drop the whole set and fall through to MeCab.
        //
        // Exception: if `reading` has an explicit okuri-nashi entry in
        // SKK-JISYO, skip the filter — the dict maintainer wrote it on
        // purpose. Otherwise greetings like 「こんにちわ /今日は/」 get
        // dropped because MeCab reads 今日は as きょうは, not こんにちわ.
        if (!skkHits.empty() && !skk->HasDirectEntry(reading))
        {
            if (auto* mecab = MecabAnalyzer::GetGlobal(); mecab && mecab->IsReady())
            {
                std::vector<std::wstring> clean;
                clean.reserve(skkHits.size());
                for (auto& c : skkHits)
                {
                    if (skk->IsSupplementalCandidate(reading, c) || bunsetsu::ReadsAs(c, reading, *mecab))
                        clean.push_back(std::move(c));
                }
                skkHits = std::move(clean);
            }
        }

        // Corpus-derived top-candidate override. Applied here (before the
        // !empty check) so no-SKK-entry readings that we DO have a modern
        // preferred kanji for (行わ, 呼ば, に対して, ...) get promoted
        // via front-insert instead of falling through to MeCab bunsetsu.
        skkHits = modernranking::PromoteToTop(reading, std::move(skkHits));

        if (!skkHits.empty() && m_pCandWnd)
        {
            // SKK indexes uninflected readings, so a hit on a conjugated
            // verb form ("みた", "もえた", "おりた") finds proper-noun
            // homophones or okuri-ari leftovers ("三田" / "燃え立" /
            // "下り立") instead of the obvious "見た" / "燃えた" / "下りた".
            // MeCab can rebuild the inflected kanji form; prepend it.
            //
            // Skip this for a reading the user defined in their own
            // dictionary: that mapping is authoritative and must stay at the
            // head. Otherwise MeCab parses e.g. 「ふろった」 as a verb form
            // and prepends a spurious 「振ろった」 above the user's 「風呂った」.
            // SKK-direct-entry protection is inside MergeMecabVerbForms when
            // the SKK pointer is passed — see the comment there. User-dict
            // guard stays here since it's about not fighting the user's own
            // additions, orthogonal to the SKK-vs-MeCab authority question.
            if (auto* mecab = MecabAnalyzer::GetGlobal();
                mecab && mecab->IsReady() && !skk->IsUserDictReading(reading))
            {
                std::wstring prevTop = skkHits.front();
                size_t beforeN = skkHits.size();
                skkHits = bunsetsu::MergeMecabVerbForms(reading, *mecab, skkHits, skk);
                if (skkHits.size() != beforeN || skkHits.front() != prevTop)
                {
                    wchar_t logbuf[256];
                    swprintf_s(logbuf,
                               L"[GenerativeIME] SKK+MeCab merge: top %s -> %s (%zu cands)\n",
                               prevTop.c_str(),
                               skkHits.empty() ? L"(none)" : skkHits.front().c_str(),
                               skkHits.size());
                    OutputDebugStringW(logbuf);
                }
            }
            if (m_pLearning) skkHits = m_pLearning->Reorder(reading, skkHits, true);
            skkHits = contextranking::PreferKatakana(skkHits);
            // Snapshot the reorder-eligible prefix count BEFORE tail-append.
            // The async DeBERTa reranker only permutes this prefix; masks
            // and spelled-letter acronyms past this index stay put (they're
            // the escape hatch, not the primary conversion).
            const size_t debertaReorderable = skkHits.size();
            // Append sensitive-reading mask variants after learning
            // so masks land at the tail of the candidate list, out of the way
            // of the primary conversion but reachable via ↓/Space cycling.
            for (auto& m : masks::Variants(reading))
            {
                if (std::find(skkHits.begin(), skkHits.end(), m) == skkHits.end())
                    skkHits.push_back(std::move(m));
            }
            // Acronym forms (あいえむいー → IME/ime) likewise ride at the
            // tail: dictionary words stay primary, the spelled-out letters
            // are one ↓ away.
            for (auto& a : alphaspell::Spell(reading))
            {
                if (std::find(skkHits.begin(), skkHits.end(), a) == skkHits.end())
                    skkHits.push_back(std::move(a));
            }
            m_lastReading = reading;
            PrepareInitialCandidates(reading, skkHits, debertaReorderable);
            m_pCandWnd->SetCandidates(skkHits);
            CaptureConversionEvent(L"proposal", L"skk_mecab_learning");
            m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
            ApplyCandidateSelection(pContext);

            if (debertaReorderable >= 2)
            {
                StartDebertaReorderAsync(pContext, reading, skkHits, debertaReorderable);
            }

            return;
        }

        // Sensitive-reading fallback. For adult-vocabulary readings
        // (masks::Variants returns non-empty) whose whole-reading SKK
        // lookup came back empty, offer a minimal candidate window built
        // from hira surface + katakana + mask variants. This gives
        // 「ちんぽ」 / 「チンポ」 / 「ち〇ぽ」 / 「〇んぽ」 / 「ちん〇」
        // + katakana masks even though the SKK dict has no direct entry
        // for these words (adding them explicitly would land in a data
        // file we'd rather keep license-clean).
        {
            auto maskCands = masks::Variants(reading);
            if (!maskCands.empty() && m_pCandWnd)
            {
                std::vector<std::wstring> cands = {reading};
                // Katakana equivalent as second option, then all masks.
                std::wstring kata;
                kata.reserve(reading.size());
                for (wchar_t c : reading)
                {
                    int u = c;
                    if (u >= 0x3041 && u <= 0x3096) kata.push_back(static_cast<wchar_t>(u + 0x60));
                    else kata.push_back(c);
                }
                if (kata != reading) cands.push_back(kata);
                for (auto& m : maskCands)
                {
                    if (std::find(cands.begin(), cands.end(), m) == cands.end())
                        cands.push_back(std::move(m));
                }
                m_lastReading = reading;
                m_pCandWnd->SetCandidates(cands);
                CaptureConversionEvent(L"proposal", L"kana_mask");
                m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
                ApplyCandidateSelection(pContext);
                return;
            }
        }

        // Acronym fallback. A reading that parses entirely as English
        // letter names (ゆーあーるえる, えーぴーあい, …) and has no SKK
        // entry is almost certainly a spelled-out acronym — MeCab's
        // morphological split of letter-name kana is garbage in comparison.
        // UPPER first (acronyms are usually written uppercase), then lower,
        // then the kana surfaces as escape hatches.
        {
            auto spelled = alphaspell::Spell(reading);
            if (!spelled.empty() && m_pCandWnd)
            {
                std::vector<std::wstring> cands = std::move(spelled);
                cands.push_back(reading);
                std::wstring kata;
                kata.reserve(reading.size());
                for (wchar_t c : reading)
                {
                    int u = c;
                    if (u >= 0x3041 && u <= 0x3096) kata.push_back(static_cast<wchar_t>(u + 0x60));
                    else kata.push_back(c);
                }
                if (kata != reading &&
                    std::find(cands.begin(), cands.end(), kata) == cands.end())
                    cands.push_back(std::move(kata));
                if (m_pLearning) cands = m_pLearning->Reorder(reading, cands, true);
                cands = contextranking::PreferKatakana(cands);
                m_lastReading = reading;
                m_pCandWnd->SetCandidates(cands);
                CaptureConversionEvent(L"proposal", L"alphabet_spelling");
                m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
                ApplyCandidateSelection(pContext);
                return;
            }
        }

        // No whole-reading match. Try MeCab morphological analysis first —
        // it correctly handles cases SKK greedy split can't ("きょうはかいぎ"
        // becomes 今日/は/会議 instead of き/ょうはかいぎ). MeCab + UniDic
        // gives us the canonical kanji form as `lemma` for free; we augment
        // each morpheme with SKK candidates for variant choices (雨/飴/天).
        if (auto* mecab = MecabAnalyzer::GetGlobal(); mecab && mecab->IsReady())
        {
            auto parts = bunsetsu::SplitMecab(reading, *mecab, skk);
            if (!parts.empty() && bunsetsu::AnyHit(parts) && m_pCandWnd)
            {
                wchar_t logbuf[200];
                m_lastReading = reading;

                std::wstring shownTop;
                if (parts.size() == 1)
                {
                    // Single-morpheme input (e.g. "あるく" → 1 verb form).
                    // The whole-reading SKK lookup didn't fire (no surface
                    // entry), but MeCab handed us a perfectly good kanji
                    // form plus its SKK alternates. Show the bunsetsu's
                    // full candidate list so the user can pick variants.
                    swprintf_s(logbuf,
                               L"[GenerativeIME] MeCab single morpheme: %zu candidates, top=%s\n",
                               parts[0].candidates.size(),
                               parts[0].candidates.empty()
                                   ? L"(none)"
                                   : parts[0].candidates[0].c_str());
                    OutputDebugStringW(logbuf);
                    if (m_pLearning)
                        parts[0].candidates = m_pLearning->Reorder(reading, parts[0].candidates, true);
                    PrepareInitialCandidates(reading, parts[0].candidates, parts[0].candidates.size());
                    m_pCandWnd->SetCandidates(parts[0].candidates);
                    CaptureConversionEvent(L"proposal", L"mecab_skk_learning");
                    if (parts[0].candidates.size() >= 2)
                    {
                        StartDebertaReorderAsync(pContext, reading,
                                                 parts[0].candidates,
                                                 parts[0].candidates.size());
                    }
                    shownTop = parts[0].candidates.empty() ? std::wstring{} : parts[0].candidates[0];
                }
                else
                {
                    // Multi-morpheme: always enter Phase B (consistent
                    // split-and-navigate UX regardless of how MeCab feels
                    // about the input). The prior "suspect split → Ollama
                    // supplement" path is gone with Phase 4 撤去; if MeCab
                    // gets the split wrong, the user recovers with
                    // Shift+←/→ resize on the focused bunsetsu.
                    //
                    // Learning-driven bunsetsu merge (p8-b, 2026-09-04):
                    // rebuild bunsetsu boundaries where the user has
                    // previously committed a longer reading as a single
                    // pick — e.g. MeCab shreds「さんどろーね」into three
                    // pieces every time, but if LearningStore has the
                    // whole reading → 「サンドローネ」pair from a prior
                    // Phase B commit, this pass re-unifies them and
                    // pins the learned form at index 0. Purely additive:
                    // no fav → parts unchanged.
                    parts = GroupForConversion(reading, std::move(parts), mecab, skk, m_pLearning);
                    std::wstring combined = bunsetsu::JoinSelected(parts);
                    swprintf_s(logbuf,
                               L"[GenerativeIME] MeCab split: %zu parts -> %s\n",
                               parts.size(), combined.c_str());
                    OutputDebugStringW(logbuf);
                    EnterBunsetsuMode(std::move(parts), pContext);
                    return;
                }

                m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
                ApplyCandidateSelection(pContext);
                // Rare-lemma Ollama supplement used to fire here; that path
                // is gone with the Phase 4 撤去. The async DeBERTa rerank
                // above still runs and refines candidate order silently.
                return;
            }
        }

        // MeCab declined to give a useful split — fall back to greedy SKK.
        // This is rare in practice (MeCab handles most well-formed kana)
        // but happens for completely OOV chunks; greedy at least surfaces
        // whatever SKK-known pieces exist so the user isn't stuck staring
        // at a raw kana buffer.
        auto parts = bunsetsu::SplitGreedy(reading, *skk);
        if (parts.size() >= 2 && bunsetsu::AnyHit(parts) && m_pCandWnd)
        {
            AvoidExcludedPhrase(parts, m_pLearning);
            std::wstring combined = bunsetsu::JoinSelected(parts);
            wchar_t logbuf[160];
            swprintf_s(logbuf,
                       L"[GenerativeIME] SKK greedy split: %zu parts -> %s\n",
                       parts.size(), combined.c_str());
            OutputDebugStringW(logbuf);

            m_lastReading = reading;
            m_pCandWnd->SetCandidates({combined});
            CaptureConversionEvent(L"proposal", L"skk_greedy");
            m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
            ApplyCandidateSelection(pContext);
            return;
        }
    }

    // Fell out of every fast path: SKK direct / mask / acronym / MeCab
    // (both bunsetsu and single-morpheme) / SKK greedy split all missed.
    // The Ollama "generate from scratch" fallback used to live here — with
    // Phase 4 (Ollama撤去) it's gone. Nothing to show; the composition
    // stays as the raw kana buffer and a plain Enter commits it verbatim.
    OutputDebugStringW(L"[GenerativeIME] convert: no candidates for this reading\n");
}

// The worker must never own an apartment-bound TSF reference or post to a recycled HWND.
template<class Request, class Compute>
struct ReorderWork
{
    std::unique_ptr<Request> request;
    std::shared_ptr<ContextPredictionMailbox> mailbox;
    HMODULE module;
    UINT message;
    Compute compute;

    static DWORD WINAPI Run(void* data)
    {
        HMODULE module;
        {
            std::unique_ptr<ReorderWork> work(static_cast<ReorderWork*>(data));
            module = work->module;
            try
            {
                work->compute();
                auto& box = *work->mailbox;
                std::lock_guard<std::mutex> lock(box.mutex);
                if (box.receiver && PostMessageW(box.receiver, work->message, 0,
                        reinterpret_cast<LPARAM>(work->request.get())))
                    work->request.release();
            }
            catch (...) { OutputDebugStringW(L"[GenerativeIME] reorder failed; retaining original order\n"); }
        }
        FreeLibraryAndExitThread(module, 0);
    }
};

template<class Request, class Compute>
static void QueueReorder(HWND receiver, std::shared_ptr<ContextPredictionMailbox>& mailbox,
    std::shared_ptr<ITfContext>& current, ITfContext* context, UINT message, Request* request, Compute compute)
{
    std::unique_ptr<Request> owner(request);
    if (!mailbox)
    {
        mailbox = std::make_shared<ContextPredictionMailbox>();
        mailbox->receiver = receiver;
    }
    if (context) context->AddRef();
    current.reset(context, [](ITfContext* c) { if (c) c->Release(); });
    using Work = ReorderWork<Request, Compute>;
    auto* work = new Work{std::move(owner), mailbox, nullptr, message, std::move(compute)};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(&Work::Run), &work->module))
    {
        delete work;
        current.reset();
        return;
    }
    HANDLE thread = CreateThread(nullptr, 0, Work::Run, work, 0, nullptr);
    if (thread) CloseHandle(thread);
    else
    {
        const auto module = work->module;
        delete work;
        current.reset();
        FreeLibrary(module);
    }
}

void CTextService::StartDebertaReorderAsync(ITfContext* pContext,
                                            const std::wstring& reading,
                                            const std::vector<std::wstring>& displayed,
                                            size_t reorderableCount,
                                            const std::wstring& prev,
                                            const std::wstring& next)
{
    if (m_candidateUpdates != CandidateUpdates::LivePreview) return;
    if (!m_hwndMsg || reorderableCount < 2 || reorderableCount > displayed.size())
        return;

    const auto context = contextranking::Context(m_docContext, m_recentContext);
    unsigned seq = ++m_debertaSeq;
    auto* req = new PendingDebertaReorderRequest(this, nullptr, reading,
                                                 prev.empty() ? context.first : prev,
                                                 next.empty() ? context.second : next,
                                                 displayed, reorderableCount, seq);
    req->events = m_conversionEvents;
    if (m_pLearning) req->learned = m_pLearning->GetFav(reading, AppContext::Capture());
    const std::vector<std::wstring> eligible(displayed.begin(), displayed.begin() + reorderableCount);
    const auto compound = dictionarycontext::PreferredCandidate(req->prev, reading, eligible, MecabAnalyzer::GetGlobal(), SkkDictionary::GetGlobal());


    OutputDebugStringW(L"[GenerativeIME] DeBERTa reorder: begin (async)\n");

    QueueReorder(m_hwndMsg, m_reorderMailbox, m_wordContext, pContext,
        WM_DEBERTA_REORDER_DONE, req, [req, compound]()
    {
        if (!compound.empty())
        {
            req->preserveContext = !req->next.empty();
            const std::vector<std::wstring> prefix(req->displayed.begin(), req->displayed.begin() + req->reorderableCount);
            req->rankingMethod = L"dictionary_compound";
            req->permutedPrefix = contextranking::PreferKatakana(dictionarycontext::Promote(prefix, compound));
            req->events.Action(L"dictionary_compound_preferred:" + compound);
        }
        else
        {
            const std::vector<std::wstring> prefix(req->displayed.begin(), req->displayed.begin() + req->reorderableCount);
            bool scored = false;
            const auto preferred = contextscoring::TryRank(req->reading, prefix, req->learned,
                req->prev, req->next, scored);
            if (preferred != prefix) req->permutedPrefix = preferred;
            req->preserveContext = !req->next.empty() && (scored ||
                contextscoring::ProtectedVerb(req->prev, req->next));
            req->rankingMethod = scored ? L"confirmed_context" : L"dictionary_spelling";
        }
    });
}

void CTextService::HandleDebertaReorderDone(PendingDebertaReorderRequest* pending)
{
    if (m_candidateUpdates != CandidateUpdates::LivePreview) { delete pending; return; }
    if (!pending) return;
    auto context = pending->seq == m_debertaSeq ? std::move(m_wordContext) : nullptr;
    if (!pending->tfContext && context)
    {
        pending->tfContext = context.get();
        pending->tfContext->AddRef();
    }

    if (pending->rankingMethod != L"dictionary_compound" && pending->rankingMethod != L"dictionary_spelling" &&
        pending->rankingMethod != L"confirmed_context")
    {
        delete pending;
        return;
    }

    // Stale: another DeBERTa fire raced ahead.
    if (pending->seq != m_debertaSeq)
    {
        OutputDebugStringW(L"[GenerativeIME] DeBERTa reorder: stale (seq mismatch)\n");
        pending->events.Action(L"rerank_discarded");
        delete pending;
        return;
    }

    // Reading moved on (user typed more / committed / opened a new
    // conversion) or the popup is showing something else (predictions,
    // hidden). Standard staleness check for an async candidate mutation.
    if (!m_pCandWnd || !m_pCandWnd->IsVisible() || m_predictionActive ||
        m_lastReading != pending->reading)
    {
        delete pending;
        return;
    }

    // The user has already moved off index 0; don't yank the highlight.
    if (m_pCandWnd->GetSelectedIndex() != 0)
    {
        OutputDebugStringW(L"[GenerativeIME] DeBERTa reorder: user already moved, skipping\n");
        pending->events.Action(L"rerank_discarded");
        delete pending;
        return;
    }
    if (m_pCandWnd->GetCandidates() != pending->displayed)
    {
        delete pending;
        return;
    }
    if (pending->permutedPrefix.empty())
    {
        if (!pending->preserveContext) StartContinuationRanking(pending->reorderableCount);
        delete pending;
        return;
    }

    // Splice permuted prefix + preserved tail from the request's snapshot.
    // We do NOT read the window's current contents — a later async worker
    // may have swapped them since we fired, and honoring that stale
    // intermediate list would just fight the other worker.
    std::vector<std::wstring> reordered = std::move(pending->permutedPrefix);
    reordered.reserve(pending->displayed.size());
    for (size_t i = pending->reorderableCount; i < pending->displayed.size(); ++i)
    {
        reordered.push_back(std::move(pending->displayed[i]));
    }

    OutputDebugStringW(L"[GenerativeIME] DeBERTa reorder: applying\n");
    m_pCandWnd->SetCandidates(reordered);
    CaptureConversionEvent(L"reranked_proposal", pending->rankingMethod);
    if (pending->tfContext) ApplyCandidateSelection(pending->tfContext);
    if (!pending->preserveContext) StartContinuationRanking(pending->reorderableCount);
    delete pending;
}

// p8-c (2026-09-04): rerank every Phase B bunsetsu in one worker thread,
// then post a single message back with the permuted candidate lists.
// Prev/next context = the immediately-adjacent bunsetsu's current top
// candidate (initial SKK/MeCab pick). Not the fully-committed context yet —
// keeps this pass self-contained; a follow-up can stitch in
// m_lastCommittedText for the very first bunsetsu.
static std::wstring ClauseFavorite(LearningStore* store, const Bunsetsu& part, const AppContext& app)
{
    if (!store) return {};
    auto fav = store->GetFav(part.reading, app);
    if (!fav.empty() || !part.contentLength || part.contentLength >= part.reading.size()) return fav;
    fav = store->GetFav(part.reading.substr(0, part.contentLength), app);
    if (fav.empty()) return {};
    fav += part.reading.substr(part.contentLength);
    return std::find(part.candidates.begin(), part.candidates.end(), fav) != part.candidates.end()
        ? fav : std::wstring{};
}

static void ApplyClauseLearning(Bunsetsu& part, LearningStore* store)
{
    if (store && !part.candidates.empty())
    {
        if (part.contentLength && part.contentLength < part.reading.size())
        {
            const auto suffix = part.reading.substr(part.contentLength);
            const auto stem = part.reading.substr(0, part.contentLength);
            // A whole-clause preference takes precedence over the noun on its own.
            std::vector<std::wstring> stems;
            for (const auto& word : part.candidates)
                if (word.size() > suffix.size() && word.ends_with(suffix))
                    stems.push_back(word.substr(0, word.size() - suffix.size()));
            auto ordered = store->Reorder(stem, stems, true);
            auto it = ordered.begin();
            std::erase_if(part.candidates, [&](const std::wstring& word) {
                if (word.size() <= suffix.size() || !word.ends_with(suffix)) return false;
                return std::find(ordered.begin(), ordered.end(),
                    word.substr(0, word.size() - suffix.size())) == ordered.end();
            });
            for (auto& word : part.candidates)
                if (word.size() > suffix.size() && word.ends_with(suffix) && it != ordered.end())
                    word = *it++ + suffix;
        }
        part.candidates = store->Reorder(part.reading, part.candidates, true);
        part.selected = 0;
    }
    part.candidates = contextranking::PreferKatakana(part.candidates);
}

static Bunsetsu RebuildClause(const std::wstring& reading, MecabAnalyzer* analyzer,
    SkkDictionary* skk, LearningStore* learning, bool automatic = false)
{
    const auto literal = [&] { return bunsetsu::MakeBunsetsuFromReading(reading, analyzer, skk); };
    if (!analyzer || !analyzer->IsReady() || reading.size() < 2) return literal();

    // Grouping caps alternatives per morpheme, so learned picks must move up first.
    auto groups = GroupForConversion(reading, bunsetsu::SplitMecab(reading, *analyzer, skk),
                                     analyzer, skk, learning);
    if (groups.empty()) return literal();
    std::wstring reconstructed;
    for (const auto& group : groups) reconstructed += group.reading;
    if (reconstructed != reading) return literal();

    // A manual resize may span several natural clauses. Keep its requested extent.
    if (groups.size() == 1 && groups.front().contentLength)
    {
        auto& grouped = groups.front();
        // The unfiltered MeCab join can reintroduce an excluded constituent.
        const auto append = [&](const std::wstring& word) {
            if (!word.empty() && std::find(grouped.candidates.begin(), grouped.candidates.end(), word) == grouped.candidates.end())
                grouped.candidates.push_back(word);
        };
        append(ToFullKatakana(reading));
        if (skk && skk->HasDirectEntry(reading))
            for (const auto& word : skk->Lookup(reading)) append(word);
        return std::move(grouped);
    }
    auto result = literal();
    if (automatic)
    {
        const auto surface = bunsetsu::JoinSelected(groups);
        if (!surface.empty() && surface != reading)
        {
            std::erase(result.candidates, surface);
            result.candidates.insert(result.candidates.begin(), surface);
        }
    }
    return result;
}

static void AvoidExcludedBoundary(std::vector<Bunsetsu>& parts, LearningStore& store)
{
    std::wstring reading;
    std::vector<size_t> ends;
    for (const auto& part : parts)
    {
        if (!reading.empty()) ends.push_back(reading.size());
        reading += part.reading;
    }
    if (reading.empty() || !store.IsBoundaryBlacklisted(reading, ends)) return;
    auto* analyzer = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    // Prefer an existing neighbouring boundary over an arbitrary character split.
    for (size_t i = ends.size(); i > 0; --i)
    {
        auto alternative = ends;
        alternative.erase(alternative.begin() + i - 1);
        if (store.IsBoundaryBlacklisted(reading, alternative)) continue;
        const auto merged = parts[i - 1].reading + parts[i].reading;
        const auto surface = parts[i - 1].Selected() + parts[i].Selected();
        auto replacement = RebuildClause(merged, analyzer, skk, &store, true);
        if (!surface.empty() && surface != merged)
        {
            std::erase(replacement.candidates, surface);
            replacement.candidates.insert(replacement.candidates.begin(), surface);
        }
        parts[i - 1] = std::move(replacement);
        parts.erase(parts.begin() + i);
        return;
    }
    for (size_t split = reading.size() - 1; split > 0; --split)
    {
        if (store.IsBoundaryBlacklisted(reading, {split})) continue;
        parts = {RebuildClause(reading.substr(0, split), analyzer, skk, &store, true),
                 RebuildClause(reading.substr(split), analyzer, skk, &store, true)};
        return;
    }
    parts = {{reading, {reading}}};
}

static std::wstring ClauseCompound(const std::wstring& prev, const Bunsetsu& part)
{
    auto* analyzer = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();
    const auto direct = dictionarycontext::PreferredCandidate(prev, part.reading, part.candidates, analyzer, skk);
    if (!direct.empty() || !part.contentLength || part.contentLength >= part.reading.size() ||
        !skk || skk->IsUserDictReading(part.reading)) return direct;
    const auto suffix = part.reading.substr(part.contentLength);
    std::vector<std::wstring> stems;
    for (const auto& word : part.candidates)
        if (word.size() > suffix.size() && word.ends_with(suffix))
            stems.push_back(word.substr(0, word.size() - suffix.size()));
    const auto preferred = dictionarycontext::PreferredCandidate(prev, part.reading.substr(0, part.contentLength),
        stems, analyzer, skk);
    return preferred.empty() ? preferred : preferred + suffix;
}

void CTextService::StartBunsetsuDebertaReorderAsync(ITfContext* pContext)
{
    if (m_candidateUpdates != CandidateUpdates::LivePreview) return;
    if (!m_hwndMsg) return;
    if (m_bunsetsuList.empty()) return;
    // Unknown-word recovery can enter Phase B with one whole-reading clause.
    // Skipping it would also bypass the continuation ranking started by the reply.

    unsigned seq = ++m_bunsetsuDebertaSeq;
    auto* req = new PendingBunsetsuDebertaReorderRequest(this, nullptr, seq);
    req->rankingMethod = L"dictionary_spelling";
    req->events = m_conversionEvents;

    const auto context = contextranking::Context(m_docContext, m_recentContext);
    const auto appContext = AppContext::Capture();
    req->readings.reserve(m_bunsetsuList.size());
    req->prevs.reserve(m_bunsetsuList.size());
    req->nexts.reserve(m_bunsetsuList.size());
    req->snapshotCands.reserve(m_bunsetsuList.size());
    std::vector<std::wstring> compounds;
    compounds.reserve(m_bunsetsuList.size());
    for (size_t i = 0; i < m_bunsetsuList.size(); ++i)
    {
        const auto& b = m_bunsetsuList[i];
        req->readings.push_back(b.reading);
        req->learned.push_back(ClauseFavorite(m_pLearning, b, appContext));
        std::wstring prev = context.first;
        std::wstring next;
        for (size_t j = 0; j < i; ++j)
            if (!m_bunsetsuList[j].candidates.empty()) prev += m_bunsetsuList[j].candidates.front();
        for (size_t j = i + 1; j < m_bunsetsuList.size(); ++j)
            if (!m_bunsetsuList[j].candidates.empty()) next += m_bunsetsuList[j].candidates.front();
        next += context.second;
        if (prev.size() > 60) prev.erase(0, prev.size() - 60);
        if (next.size() > 40) next.resize(40);
        compounds.push_back(ClauseCompound(prev, b));
        req->prevs.push_back(std::move(prev));
        req->nexts.push_back(std::move(next));
        req->snapshotCands.push_back(b.candidates);
    }
    req->permutedCands.assign(m_bunsetsuList.size(), {});


    OutputDebugStringW(L"[GenerativeIME] DeBERTa bunsetsu reorder: begin (async)\n");

    const bool committed = !context.first.empty() || !context.second.empty();
    QueueReorder(m_hwndMsg, m_reorderMailbox, m_clauseContext, pContext,
        WM_BUNSETSU_DEBERTA_REORDER_DONE, req, [req, committed, hasRight = !context.second.empty(), compounds = std::move(compounds)]()
    {
        bool scored = false;
        for (size_t i = 0; i < req->readings.size(); ++i)
        {
            const auto& cands = req->snapshotCands[i];
            // A single wrong clause can bias all its neighbours. Require context
            // outside the composition and bound work to one scored clause.
            const auto preferred = committed && !scored && compounds[i].empty()
                ? contextscoring::TryRank(req->readings[i], cands, req->learned[i], req->prevs[i], req->nexts[i], scored)
                : contextranking::PreferKatakana(dictionarycontext::Promote(cands, compounds[i]));
            // Following clauses are provisional and cannot confirm a fallback to the raw reading.
            if ((hasRight && scored) ||
                contextscoring::ProtectedVerb(req->prevs[i], req->nexts[i]) || !compounds[i].empty())
                req->preserveContext = true;
            if (scored && req->rankingMethod == L"dictionary_spelling") req->rankingMethod = L"confirmed_context";
            if (preferred != cands && (hasRight || !compounds[i].empty() || preferred.front() != req->readings[i]))
                req->permutedCands[i] = preferred;
            if (!compounds[i].empty())
            {
                req->rankingMethod = L"dictionary_compound_and_deberta";
                req->events.Action(L"dictionary_compound_preferred:" + compounds[i]);
            }
        }
    });
}

void CTextService::HandleBunsetsuDebertaReorderDone(
    PendingBunsetsuDebertaReorderRequest* pending)
{
    if (m_candidateUpdates != CandidateUpdates::LivePreview) { delete pending; return; }
    if (!pending) return;
    auto context = pending->seq == m_bunsetsuDebertaSeq ? std::move(m_clauseContext) : nullptr;
    if (!pending->tfContext && context)
    {
        pending->tfContext = context.get();
        pending->tfContext->AddRef();
    }

    if (pending->rankingMethod != L"dictionary_compound_and_deberta" && pending->rankingMethod != L"dictionary_spelling" &&
        pending->rankingMethod != L"confirmed_context")
    {
        delete pending;
        return;
    }

    // Stale: another bunsetsu-wide fire raced ahead.
    if (pending->seq != m_bunsetsuDebertaSeq)
    {
        OutputDebugStringW(L"[GenerativeIME] DeBERTa bunsetsu reorder: stale (seq)\n");
        pending->events.Action(L"rerank_discarded");
        delete pending;
        return;
    }

    // Phase B ended (commit / cancel / mode change) between fire and reply.
    if (!InBunsetsuMode())
    {
        delete pending;
        return;
    }

    // Bunsetsu list changed shape mid-flight (Shift+←/→ resize). Refuse
    // to apply a permutation that no longer maps to the visible bunsetsu.
    if (pending->readings.size() != m_bunsetsuList.size() ||
        pending->snapshotCands.size() != m_bunsetsuList.size() ||
        pending->permutedCands.size() != m_bunsetsuList.size())
    {
        OutputDebugStringW(L"[GenerativeIME] DeBERTa bunsetsu reorder: stale (list shape)\n");
        pending->events.Action(L"rerank_discarded");
        delete pending;
        return;
    }

    bool anyApplied = false;
    for (size_t i = 0; i < m_bunsetsuList.size(); ++i)
    {
        auto& b = m_bunsetsuList[i];
        // Reading of this bunsetsu was rewritten (resize) — skip it, the
        // scored candidates no longer belong.
        if (b.reading != pending->readings[i]) continue;
        // User has already moved this bunsetsu off top — don't yank their
        // pick. selected != 0 marks an explicit user choice.
        if (b.selected != 0) continue;
        // Nothing to swap in (identity permutation or ranker unready).
        if (pending->permutedCands[i].empty()) continue;
        // Guard against a candidate list edit mid-flight — refuse if the
        // element count changed. Contents may differ (learning could have
        // been merged) but a size delta signals shape drift we can't apply.
        if (pending->permutedCands[i].size() != b.candidates.size() ||
            pending->snapshotCands[i] != b.candidates) continue;

        auto permuted = std::move(pending->permutedCands[i]);
        b.candidates = std::move(permuted);
        b.selected = 0;
        anyApplied = true;
    }

    if (anyApplied)
    {
        AvoidExcludedPhrase(m_bunsetsuList, m_pLearning);
        CaptureConversionEvent(L"reranked_proposal", pending->rankingMethod);
        OutputDebugStringW(L"[GenerativeIME] DeBERTa bunsetsu reorder: applying\n");
        if (pending->tfContext) RepaintBunsetsu(pending->tfContext);
    }
    if (!pending->preserveContext) StartContinuationRanking();
    delete pending;
}

RECT CTextService::QueryCandidateAnchorRect(ITfContext* pContext)
{
    RECT rect{};
    if (pContext && m_pComposition)
    {
        auto sess = new CGetRectSession(pContext, m_pComposition, &rect);
        HRESULT hrSession = S_OK;
        HRESULT hr = pContext->RequestEditSession(m_tfClientId, sess,
                                                  TF_ES_SYNC | TF_ES_READ, &hrSession);
        sess->Release();
        if (SUCCEEDED(hr) && SUCCEEDED(hrSession) && rect.bottom > rect.top)
        {
            return rect;
        }
    }
    GUITHREADINFO gti = {sizeof(gti)};
    if (GetGUIThreadInfo(0, &gti) && gti.hwndCaret)
    {
        rect = gti.rcCaret;
        MapWindowPoints(gti.hwndCaret, nullptr, reinterpret_cast<POINT*>(&rect), 2);
        return rect;
    }

    POINT cursor{};
    GetCursorPos(&cursor);
    // キャレットを公開しないアプリでは、マウスが別の画面に残っていることがある。
    HWND focus = gti.hwndFocus ? gti.hwndFocus : GetForegroundWindow();
    MONITORINFO info{sizeof(info)};
    if (focus && GetMonitorInfoW(MonitorFromWindow(focus, MONITOR_DEFAULTTONEAREST), &info)
        && !PtInRect(&info.rcMonitor, cursor))
    {
        const RECT& work = info.rcWork;
        cursor = {(work.left + work.right) / 2, (work.top + work.bottom) / 2};
    }
    return {cursor.x, cursor.y, cursor.x, cursor.y + 18};
}

// Phase B: rect of a substring of the composition. Used to anchor the
// candidate window under the currently focused bunsetsu instead of the
// composition's left edge. Falls back to the composition-left anchor if
// the substring rect query came back empty.
RECT CTextService::QueryBunsetsuAnchorRect(ITfContext* pContext, size_t offset, size_t length)
{
    RECT rect{};
    if (pContext && m_pComposition && length > 0)
    {
        auto sess = new CGetBunsetsuRectSession(
            pContext, m_pComposition, static_cast<ULONG>(offset), static_cast<ULONG>(length), &rect);
        HRESULT hrSession = S_OK;
        HRESULT hr = pContext->RequestEditSession(m_tfClientId, sess,
                                                  TF_ES_SYNC | TF_ES_READ, &hrSession);
        sess->Release();
        if (SUCCEEDED(hr) && SUCCEEDED(hrSession) && rect.bottom > rect.top)
        {
            return rect;
        }
    }
    return QueryCandidateAnchorRect(pContext);
}

std::vector<RECT> CTextService::QueryBunsetsuRects(ITfContext* pContext, size_t maxCount)
{
    std::vector<RECT> rects;
    if (!pContext || !m_pComposition || !InBunsetsuMode() || maxCount == 0)
        return rects;

    const size_t count = (std::min)(m_bunsetsuList.size(), maxCount);
    std::vector<BunsetsuRangeQuery> queries;
    queries.reserve(count);
    size_t offset = 0;
    for (size_t i = 0; i < count; ++i)
    {
        const size_t len = m_bunsetsuList[i].Selected().size();
        queries.push_back({static_cast<ULONG>(offset), static_cast<ULONG>(len)});
        offset += len;
    }

    auto sess = new CGetBunsetsuRectsSession(pContext, m_pComposition, std::move(queries), &rects);
    HRESULT hrSession = S_OK;
    HRESULT hr = pContext->RequestEditSession(m_tfClientId, sess, TF_ES_SYNC | TF_ES_READ, &hrSession);
    sess->Release();
    if (FAILED(hr) || FAILED(hrSession))
        rects.clear();
    return rects;
}

void CTextService::UpdateBunsetsuBadges(ITfContext* pContext)
{
    if (!m_pBadgeWnd) return;

    const auto attrs = displayattributesettings::LoadCached();
    if (!attrs.bunsetsu.showBadges || !InBunsetsuMode() || m_bunsetsuList.size() < 2 || !pContext)
    {
        m_pBadgeWnd->Hide();
        return;
    }

    const size_t badgeCount = (std::min)(m_bunsetsuList.size(), static_cast<size_t>(9));
    const std::vector<RECT> rects = QueryBunsetsuRects(pContext, badgeCount);
    if (rects.size() < badgeCount)
    {
        m_pBadgeWnd->Hide();
        return;
    }

    const bool isColorBlind = (attrs.bunsetsu.colorBlindMode != displayattributesettings::ColorBlindMode::Off);
    const bool isHighContrast = (attrs.bunsetsu.colorBlindMode == displayattributesettings::ColorBlindMode::HighContrast);

    std::vector<BunsetsuBadgeItem> items;
    items.reserve(badgeCount);
    for (size_t i = 0; i < badgeCount; ++i)
    {
        const bool isFocused = (i == m_focusedBunsetsu);
        const TF_DISPLAYATTRIBUTE& da = isFocused
            ? attrs.focus
            : attrs.slots[i % displayattributesettings::kBunsetsuSlotCount];

        COLORREF bg = (da.crBk.type == TF_CT_COLORREF)
            ? da.crBk.cr
            : (isFocused ? RGB(0x00, 0x66, 0xCC) : RGB(0x2B, 0x3A, 0x52));
        COLORREF fg = (da.crText.type == TF_CT_COLORREF)
            ? da.crText.cr
            : displayattributesettings::BestContrastText(bg);
        COLORREF border = isFocused
            ? (isHighContrast ? RGB(0x00, 0x00, 0x00) : RGB(0xFF, 0xFF, 0xFF))
            : (isColorBlind ? fg : RGB(0x94, 0xA3, 0xB8));

        BunsetsuBadgeItem item{};
        item.number = static_cast<int>(i + 1);
        item.anchorRect = rects[i];
        item.bgColor = bg;
        item.fgColor = fg;
        item.borderColor = border;
        item.focused = isFocused;
        item.highContrastBorder = isColorBlind;
        items.push_back(item);
    }

    m_pBadgeWnd->ShowBadges(items);
}

// Replace the composition range with whatever's currently selected in the
// candidate window. Called on initial show and whenever Up/Down moves the cursor.
void CTextService::SyncFocusedBunsetsuSelection()
{
    if (!m_pCandWnd || !InBunsetsuMode()) return;
    int sel = m_pCandWnd->GetSelectedIndex();
    if (sel < 0) return;
    auto& b = m_bunsetsuList[m_focusedBunsetsu];
    if (static_cast<size_t>(sel) < b.candidates.size())
        b.selected = static_cast<size_t>(sel);
}

void CTextService::CaptureConversionEvent(const std::wstring& type, const std::wstring& method)
{
    if (!m_conversionEvents.Active() || !m_pCandWnd) return;
    std::vector<conversionevents::Clause> clauses;
    if (InBunsetsuMode())
    {
        for (const auto& b : m_bunsetsuList) clauses.push_back({b.reading, b.candidates, b.selected});
    }
    else clauses.push_back({m_lastReading, m_pCandWnd->GetCandidates(),
                           static_cast<size_t>(m_pCandWnd->GetSelectedIndex())});
    m_conversionEvents.Snapshot(type, method, clauses);
}

void CTextService::ApplyCandidateSelection(ITfContext* pContext)
{
    if (!pContext || !m_pCandWnd) return;

    // Phase B: the window's selected index is for ONE bunsetsu only.
    // Mirror it into m_bunsetsuList and re-render the composition by
    // joining every bunsetsu's currently-selected candidate.
    if (InBunsetsuMode())
    {
        SyncFocusedBunsetsuSelection();
        CaptureConversionEvent(L"display", L"selection_update");
        std::wstring combined = bunsetsu::JoinSelected(m_bunsetsuList);
        if (!combined.empty())
        {
            RequestEditSession(pContext, EditAction::Update, combined);
            m_compositionConverted = TRUE;
            UpdateBunsetsuBadges(pContext);
        }
        return;
    }

    std::wstring picked = m_pCandWnd->GetSelected();
    if (picked.empty()) return;
    CaptureConversionEvent(L"display", L"selection_update");
    RequestEditSession(pContext, EditAction::Update, picked);
    m_compositionConverted = TRUE;
}

// 投機的変換: run a prefix search over the kana typed so far and pop the
// candidate window with completed words while the user is still typing
// (こんに → 今日は / 今日わ / …). Called after every buffer-mutating
// keystroke; the caller has already hidden the candidate window, so a
// no-match simply leaves it hidden.
void CTextService::UpdatePrediction(ITfContext* pContext)
{
    ++m_predictionSeq;
    if (m_hwndMsg) KillTimer(m_hwndMsg, kPredictionTimer);
    m_predictionWords.clear();
    m_predictionContextCount = 0;
    m_conversionEvents.Abandon(L"reading_edited");
    m_predictionActive = false;
    m_predictionReadings.clear();
    // The buffer changed, so whatever candidate list m_lastReading produced
    // is stale. Clearing it also makes the async reorder / fallback handlers
    // reject their now-outdated results via the reading-mismatch check. The
    // same goes for a leftover F-key form — Enter must not resurrect it
    // after the user resumed typing.
    m_lastReading.clear();
    m_fkeyConvertedText.clear();

    if (!m_pCandWnd || !pContext) return;
    if (m_imeMode != ImeMode::Hiragana) return;
    if (InBunsetsuMode()) return;

    auto r = romaji::Convert(m_romajiBuffer);
    const std::wstring& prefix = r.hira;
    // A single kana matches half the dictionary — noise, not speculation.
    if (prefix.size() < 2) return;

    auto* skk = SkkDictionary::GetGlobal();
    if (!skk || !skk->IsLoaded()) return;

    // Document vocabulary outranks generic SKK completions: a word that
    // already appears around the caret is the most likely thing a
    // just-started reading is heading toward. Both lists are merged
    // (dedup by displayed word) under the same 9-item cap.
    std::vector<SkkDictionary::Prediction> preds;
    for (const auto& kv : m_docVocab)
    {
        if (kv.first.size() <= prefix.size()) continue;
        if (kv.first.compare(0, prefix.size(), prefix) != 0) continue;
        preds.push_back({kv.first, kv.second});
    }
    std::stable_sort(preds.begin(), preds.end(),
                     [](const SkkDictionary::Prediction& a,
                        const SkkDictionary::Prediction& b)
                     {
                         if (a.reading.size() != b.reading.size()) return a.reading.size() < b.reading.size();
                         if (a.reading != b.reading) return a.reading < b.reading;
                         return a.word < b.word;
                     });
    if (preds.size() > contextprediction::kPoolSize) preds.resize(contextprediction::kPoolSize);
    const auto documentCount = preds.size();

    for (auto& p : skk->PredictCompletions(prefix, contextprediction::kPoolSize))
    {
        if (preds.size() >= contextprediction::kPoolSize) break;
        bool dup = false;
        for (const auto& q : preds)
        {
            if (q.word == p.word)
            {
                dup = true;
                break;
            }
        }
        if (!dup) preds.push_back(std::move(p));
    }
    if (preds.empty()) return;

    // The user's own history beats SKK's first candidate: if they've
    // committed a word for a predicted reading before, show that form.
    AppContext ctx = AppContext::Capture();
    std::vector<std::wstring> words;
    words.reserve(preds.size());
    m_predictionReadings.reserve(preds.size());
    for (size_t i = 0; i < preds.size(); ++i)
    {
        auto& p = preds[i];
        std::wstring w = p.word;
        if (m_pLearning)
        {
            std::wstring fav = m_pLearning->GetFav(p.reading, ctx);
            if (!fav.empty()) w = std::move(fav);
            else if (m_pLearning->IsBlacklisted(p.reading, w)) continue;
        }
        if (i < documentCount) ++m_predictionContextCount;
        words.push_back(std::move(w));
        m_predictionReadings.push_back(std::move(p.reading));
    }

    if (words.empty())
    {
        m_pCandWnd->Hide();
        return;
    }
    m_predictionWords = words;
    m_predictionBuffer = m_romajiBuffer;
    words.resize((std::min)(words.size(), contextprediction::kVisibleSize));
    m_pCandWnd->SetCandidates(words);
    m_pCandWnd->SetPredictionLabel(false);
    m_pCandWnd->ShowForRange(QueryCandidateAnchorRect(pContext));
    m_predictionActive = true;
    if (m_hwndMsg && contextprediction::HasContext(
            contextprediction::ContextLength(m_docContext, L""), m_docVocab.size()))
        SetTimer(m_hwndMsg, kPredictionTimer, contextprediction::kDelayMs, nullptr);
}

void CTextService::TrackPredictionContext(ITfContext* context)
{
    if (context == m_predictionContext) return;
    ++m_predictionSeq;
    ++m_continuationSeq;
    if (m_hwndMsg) KillTimer(m_hwndMsg, kPredictionTimer);
    if (context) context->AddRef();
    if (m_predictionContext) m_predictionContext->Release();
    m_predictionContext = context;
    m_predictionWords.clear();
    m_docContext.clear();
    m_docVocab.clear();
    m_docVocabTick = 0;
    if (m_predictionActive && m_pCandWnd) m_pCandWnd->Hide();
    m_predictionActive = false;
    m_predictionReadings.clear();
}

void CTextService::StartContextPrediction()
{
    if (!m_predictionMailbox || !m_hwndMsg || !m_predictionActive || m_compositionConverted ||
        m_predictionContextCount < 2 || m_predictionContextCount > m_predictionWords.size() ||
        m_predictionWords.size() < 2 || m_predictionWords.size() != m_predictionReadings.size() ||
        m_predictionBuffer != m_romajiBuffer || !m_pCandWnd || !m_pCandWnd->IsVisible() ||
        !contextprediction::HasContext(contextprediction::ContextLength(m_docContext, L""), m_docVocab.size())) return;
    const auto mailbox = m_predictionMailbox;
    std::lock_guard<std::mutex> lock(mailbox->mutex);
    if (mailbox->busy || !mailbox->receiver) return;
    auto* req = new PendingContextPrediction;
    req->seq = m_predictionSeq;
    req->buffer = m_romajiBuffer;
    req->words = m_predictionWords;
    req->readings = m_predictionReadings;
    req->contextualCount = m_predictionContextCount;
    const auto context = contextranking::Context(m_docContext, L"");
    req->prev = context.first;
    req->next = context.second;
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(&RunContextPrediction), &module)) { delete req; return; }
    auto* work = new ContextPredictionWork{req, mailbox, module};
    mailbox->busy = true;
    HANDLE thread = CreateThread(nullptr, 0, RunContextPrediction, work, 0, nullptr);
    if (thread) CloseHandle(thread);
    else
    {
        mailbox->busy = false;
        delete req;
        delete work;
        FreeLibrary(module);
    }
}

void CTextService::HandleContextPrediction(PendingContextPrediction* pending)
{
    if (!pending) return;
    const bool current = pending->seq == m_predictionSeq && pending->buffer == m_romajiBuffer &&
        pending->words == m_predictionWords && pending->readings == m_predictionReadings &&
        m_predictionActive && !m_compositionConverted && m_pCandWnd && m_pCandWnd->IsVisible() &&
        m_pCandWnd->GetSelectedIndex() == 0;
    if (current && pending->order.size() == pending->words.size())
    {
        std::vector<std::wstring> words, readings;
        const bool pinFirst = m_candidateUpdates == CandidateUpdates::Fixed && !pending->words.empty();
        if (pinFirst)
        {
            words.push_back(pending->words.front());
            readings.push_back(pending->readings.front());
        }
        for (size_t i : pending->order)
        {
            if (pinFirst && i == 0) continue;
            if (words.size() == contextprediction::kVisibleSize) break;
            words.push_back(pending->words[i]);
            readings.push_back(pending->readings[i]);
        }
        m_predictionReadings = std::move(readings);
        m_pCandWnd->SetCandidates(words);
        m_pCandWnd->SetPredictionLabel(true);
    }
    else if (!current && m_hwndMsg && m_predictionActive && !m_compositionConverted)
        SetTimer(m_hwndMsg, kPredictionTimer, contextprediction::kDelayMs, nullptr);
    delete pending;
}

void CTextService::StartContinuationRanking(size_t reorderableCount)
{
    if (m_candidateUpdates != CandidateUpdates::LivePreview) return;
    const auto previous = continuationranking::Previous(m_docContext);
    if (previous.empty() || !m_continuationMailbox || !m_pCandWnd || m_predictionActive) return;
    const auto mailbox = m_continuationMailbox;
    std::lock_guard<std::mutex> lock(mailbox->mutex);
    if (mailbox->busy || !mailbox->receiver) return;
    auto req = std::make_unique<PendingContinuationRanking>();
    req->seq = ++m_continuationSeq;
    req->started = GetTickCount64();
    req->context = m_predictionContext;
    req->document = m_docContext;
    req->buffer = m_romajiBuffer;
    req->reading = m_lastReading;
    req->bunsetsu = InBunsetsuMode();
    req->reorderableCount = reorderableCount;
    if (req->bunsetsu)
    {
        std::wstring prefix = previous;
        for (const auto& part : m_bunsetsuList)
        {
            req->learned.push_back(ClauseFavorite(m_pLearning, part, AppContext::Capture()));
            req->readings.push_back(part.reading);
            req->snapshot.push_back(part.candidates);
            req->previous.push_back(prefix.size() > 60 ? prefix.substr(prefix.size() - 60) : prefix);
            if (!part.candidates.empty()) prefix += part.candidates.front();
        }
    }
    else
    {
        req->readings.push_back(m_lastReading);
        req->snapshot.push_back(m_pCandWnd->GetCandidates());
        req->previous.push_back(previous);
        req->learned.push_back(m_pLearning ? m_pLearning->GetFav(m_lastReading, AppContext::Capture()) : L"");
    }
    req->result.resize(req->snapshot.size());
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(&RunContinuationRanking), &module)) return;
    auto* work = new ContinuationRankingWork{req.release(), mailbox, module};
    mailbox->busy = true;
    HANDLE thread = CreateThread(nullptr, 0, RunContinuationRanking, work, 0, nullptr);
    if (thread) CloseHandle(thread);
    else
    {
        mailbox->busy = false;
        delete work->request;
        delete work;
        FreeLibrary(module);
    }
}

void CTextService::HandleContinuationRanking(PendingContinuationRanking* pending)
{
    if (m_candidateUpdates != CandidateUpdates::LivePreview) { delete pending; return; }
    std::unique_ptr<PendingContinuationRanking> req(pending);
    if (!req || req->seq != m_continuationSeq || req->document != m_docContext ||
        req->context != m_predictionContext || req->buffer != m_romajiBuffer || req->reading != m_lastReading ||
        GetTickCount64() - req->started > continuationranking::kMaximumAgeMs ||
        m_predictionActive || !m_compositionConverted || !m_pCandWnd || !m_pCandWnd->IsVisible() ||
        m_pCandWnd->GetSelectedIndex() != 0 || req->bunsetsu != InBunsetsuMode()) return;
    if (!req->bunsetsu)
    {
        if (req->snapshot.size() != 1 || req->result.size() != 1 ||
            req->snapshot[0] != m_pCandWnd->GetCandidates() || req->result[0].empty() ||
            req->result[0] == req->snapshot[0]) return;
        m_pCandWnd->SetCandidates(req->result[0]);
        CaptureConversionEvent(L"reranked_proposal", L"local_continuation");
        if (m_predictionContext) ApplyCandidateSelection(m_predictionContext);
        return;
    }
    if (req->snapshot.size() != m_bunsetsuList.size() || req->result.size() != m_bunsetsuList.size()) return;
    for (size_t i = 0; i < m_bunsetsuList.size(); ++i)
        if (m_bunsetsuList[i].selected != 0 || m_bunsetsuList[i].reading != req->readings[i] ||
            m_bunsetsuList[i].candidates != req->snapshot[i]) return;
    bool changed = false;
    for (size_t i = 0; i < m_bunsetsuList.size(); ++i)
        if (!req->result[i].empty() && req->result[i] != req->snapshot[i])
        {
            m_bunsetsuList[i].candidates = std::move(req->result[i]);
            changed = true;
        }
    if (changed)
    {
        AvoidExcludedPhrase(m_bunsetsuList, m_pLearning);
        CaptureConversionEvent(L"reranked_proposal", L"local_continuation");
        if (m_predictionContext) RepaintBunsetsu(m_predictionContext);
    }
}

// Move the prediction selection and mirror the pick into the composition.
// Until the user enters the list, the composition still shows the raw kana
// (m_compositionConverted == FALSE); the first ↓/Tab adopts the highlighted
// top entry rather than skipping past it. m_lastReading tracks the picked
// prediction's FULL reading so Enter's learning Record and a follow-up
// keystroke's CommitConvertedIfAny attribute the choice correctly.
void CTextService::NavigatePrediction(int delta, ITfContext* pContext)
{
    ++m_predictionSeq;
    if (m_hwndMsg) KillTimer(m_hwndMsg, kPredictionTimer);
    if (!m_pCandWnd) return;
    if (m_compositionConverted)
    {
        if (delta > 0) m_pCandWnd->SelectNext();
        else if (delta < 0) m_pCandWnd->SelectPrev();
    }
    int sel = m_pCandWnd->GetSelectedIndex();
    if (sel >= 0 && sel < static_cast<int>(m_predictionReadings.size()))
        m_lastReading = m_predictionReadings[sel];
    if (pContext) ApplyCandidateSelection(pContext);
}

namespace
{
    bool ContainsKanjiOrKatakana(const std::wstring& s)
    {
        for (wchar_t c : s)
        {
            if ((c >= 0x4E00 && c <= 0x9FFF) || c == L'々') return true;
            if (c >= 0x30A1 && c <= 0x30FA) return true;
        }
        return false;
    }

    // MecabMorpheme::pronunciation is hiragana for dictionary words, but the
    // unknown-word fallback copies the katakana surface verbatim. Kana-case
    // it down so document-vocab keys always compare against typed hiragana.
    std::wstring KanaToHira(const std::wstring& s)
    {
        std::wstring out(s);
        for (auto& c : out)
            if (c >= 0x30A1 && c <= 0x30F6) c = static_cast<wchar_t>(c - 0x60);
        return out;
    }
}

// ドキュメント文脈バイアス: read ~500 chars either side of the caret and
// harvest the kanji / katakana words (unigrams + adjacent-pair compounds)
// into m_docVocab, keyed by hiragana pronunciation. Called on composition
// start. Reusing a timed cache would mix fields in hosts sharing ITfContext;
// the current caret slice is the source of document vocabulary.
void CTextService::ScanDocumentVocab(ITfContext* pContext)
{
    if (!pContext) return;
    TrackPredictionContext(pContext);
    ULONGLONG now = GetTickCount64();
    m_docVocabTick = now;

    auto* mecab = MecabAnalyzer::GetGlobal();
    if (!mecab || !mecab->IsReady()) return;

    struct GetDocSlice : ITfEditSession
    {
        LONG m_cRef = 1;
        ITfContext* m_ctx;
        LONG m_max;
        std::wstring* m_outPrefix;
        std::wstring* m_outSuffix;

        GetDocSlice(ITfContext* c, LONG max, std::wstring* p, std::wstring* s)
            : m_ctx(c), m_max(max), m_outPrefix(p), m_outSuffix(s)
        {
            if (m_ctx) m_ctx->AddRef();
        }

        ~GetDocSlice() { if (m_ctx) m_ctx->Release(); }
        STDMETHODIMP QueryInterface(REFIID riid, void** pp) override
        {
            if (!pp) return E_INVALIDARG;
            *pp = nullptr;
            if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession))
            {
                *pp = static_cast<ITfEditSession*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
        STDMETHODIMP_(ULONG) Release() override
        {
            LONG c = InterlockedDecrement(&m_cRef);
            if (c == 0) delete this;
            return c;
        }

        STDMETHODIMP DoEditSession(TfEditCookie ec) override
        {
            TF_SELECTION sel = {};
            ULONG fetched = 0;
            HRESULT hr = m_ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched);
            if (FAILED(hr) || fetched == 0 || !sel.range) return hr;
            std::vector<wchar_t> buf(static_cast<size_t>(m_max) + 1, L'\0');
            ITfRange* preR = nullptr;
            sel.range->Clone(&preR);
            if (preR)
            {
                LONG shifted = 0;
                preR->ShiftStart(ec, -m_max, &shifted, nullptr);
                ULONG got = 0;
                preR->GetText(ec, 0, buf.data(), static_cast<ULONG>(m_max), &got);
                if (got > 0) m_outPrefix->assign(buf.data(), got);
                preR->Release();
            }
            ITfRange* sufR = nullptr;
            sel.range->Clone(&sufR);
            if (sufR)
            {
                LONG shifted = 0;
                sufR->ShiftEnd(ec, m_max, &shifted, nullptr);
                ULONG got = 0;
                sufR->GetText(ec, 0, buf.data(), static_cast<ULONG>(m_max), &got);
                if (got > 0) m_outSuffix->assign(buf.data(), got);
                sufR->Release();
            }
            sel.range->Release();
            return S_OK;
        }
    };

    std::wstring prefix, suffix;
    auto s = new GetDocSlice(pContext, 500, &prefix, &suffix);
    HRESULT hrS = S_OK;
    pContext->RequestEditSession(m_tfClientId, s, TF_ES_SYNC | TF_ES_READ, &hrS);
    s->Release();

    // Bounded caret-window slice for the LLM context. Prefix (what the
    // sentence said so far) matters more than suffix, so it gets the
    // bigger share of the budget.
    m_docContext.clear();
    {
        std::wstring pre = prefix.size() > 300 ? prefix.substr(prefix.size() - 300) : prefix;
        std::wstring suf = suffix.size() > 100 ? suffix.substr(0, 100) : suffix;
        if (!pre.empty() || !suf.empty())
            m_docContext = pre + L"〔入力位置〕" + suf;
    }

    if (m_candidateUpdates == CandidateUpdates::LivePreview && !continuationranking::Previous(m_docContext).empty())
        ContinuationRanker::Warmup();
    m_docVocab.clear();
    // Browser fields can share ITfContext; only the current caret slice
    // proves which field owns text. A rolling fallback can leak old topics.
    std::wstring text = prefix + suffix;
    if (text.empty()) return;

    auto morphemes = mecab->Analyze(text);
    // Unigrams: any kanji/katakana-bearing morpheme whose written form
    // differs from its reading. Bigrams: adjacent pairs of such morphemes,
    // so compounds like 変換+窓 land as へんかんまど→変換窓 even though
    // no dictionary carries the combination.
    std::wstring prevReading, prevSurface;
    for (const auto& m : morphemes)
    {
        bool content = ContainsKanjiOrKatakana(m.surface) && !m.pronunciation.empty();
        if (content)
        {
            std::wstring reading = KanaToHira(m.pronunciation);
            if (reading != m.surface)
            {
                m_docVocab[reading] = m.surface;
                if (!prevReading.empty())
                    m_docVocab[prevReading + reading] = prevSurface + m.surface;
            }
            prevReading = std::move(reading);
            prevSurface = m.surface;
        }
        else
        {
            prevReading.clear();
            prevSurface.clear();
        }
        if (m_docVocab.size() >= 200) break;
    }

    wchar_t logbuf[120];
    swprintf_s(logbuf, L"[GenerativeIME] DocVocab: %zu entries from %zu chars\n",
               m_docVocab.size(), text.size());
    OutputDebugStringW(logbuf);
}

// 新規入力の直前に閉じ括弧の範囲を保持する。括弧自体は編集せず、
// 開始セッションでこの範囲の手前へ入力する。
bool CTextService::TryCaptureClosingBracket(ITfContext* pContext)
{
    ClearPendingBracket();
    if (!pContext) return false;
    class CaptureSession : public ITfEditSession
    {
    public:
        CaptureSession(ITfContext* ctx, ITfRange** range, wchar_t* close)
            : context(ctx), output(range), closing(close) {}
        STDMETHODIMP QueryInterface(REFIID iid, void** value) override
        {
            if (!value) return E_POINTER;
            *value = nullptr;
            if (iid != IID_IUnknown && iid != IID_ITfEditSession) return E_NOINTERFACE;
            *value = static_cast<ITfEditSession*>(this); AddRef(); return S_OK;
        }
        STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&refs); }
        STDMETHODIMP_(ULONG) Release() override { LONG n = InterlockedDecrement(&refs); if (!n) delete this; return n; }
        STDMETHODIMP DoEditSession(TfEditCookie ec) override
        {
            TF_SELECTION selection{}; ULONG fetched = 0;
            HRESULT hr = context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched);
            if (FAILED(hr) || !fetched || !selection.range) return FAILED(hr) ? hr : E_FAIL;
            *output = bracketedit::Capture(selection.range, ec, *closing, IsCloseBracketChar);
            selection.range->Release();
            return S_OK;
        }
    private:
        LONG refs = 1;
        ITfContext* context;
        ITfRange** output;
        wchar_t* closing;
    };
    auto* session = new CaptureSession(pContext, &m_pendingBracketRange, &m_pendingClosingBracket);
    HRESULT result = E_FAIL;
    const HRESULT hr = pContext->RequestEditSession(m_tfClientId, session, TF_ES_SYNC | TF_ES_READ, &result);
    session->Release();
    return SUCCEEDED(hr) && SUCCEEDED(result) && m_pendingBracketRange;
}

// If the user picked a candidate (via Space/↓/Tab) and then starts typing
// the next chunk (alpha / symbol / etc.) without explicitly hitting Enter,
// auto-commit the converted text first so the new keystroke begins a fresh
// composition. Without this, the new keystroke would extend m_romajiBuffer
// and BuildCompositionDisplay would re-derive hiragana from it, throwing
// away the chosen kanji.
bool CTextService::CommitConvertedIfAny(ITfContext* pContext)
{
    // Defensive: clear stale bunsetsu state that leaked from an earlier
    // commit path (e.g. number-key candidate pick before the Phase-B fix,
    // or any future path that forgets LeaveBunsetsuMode). Without this,
    // the next fresh composition's ApplyCandidateSelection hits its
    // InBunsetsuMode branch and paints JoinSelected of the OLD clauses
    // over what the user just typed — the「使って良い」→「１」bug where
    // Space showed digit candidates in the popup but stale bunsetsu text
    // in the composition. Only trigger when there's no live conversion
    // to commit, so the normal commit-and-cleanup path below still fires.
    if (InBunsetsuMode() && (!m_compositionConverted || !m_pComposition))
    {
        LeaveBunsetsuMode();
    }
    if (!m_compositionConverted || !m_pComposition) return false;
    if (InBunsetsuMode())
    {
        // The user started typing the next chunk without hitting Enter on
        // the multi-bunsetsu composition. Commit the current join as a
        // single block, learning each bunsetsu's pick, then drop Phase B
        // state so the new keystroke starts a fresh composition.
        SyncFocusedBunsetsuSelection();
        std::wstring text = bunsetsu::JoinSelected(m_bunsetsuList);
        std::wstring joinedReading;
        std::vector<std::wstring> clauseReadings;
        if (m_pLearning)
        {
            AppContext ctx = AppContext::Capture();
            for (const auto& b : m_bunsetsuList)
            {
                if (b.reading.empty() || b.candidates.empty()) continue;
                if (b.selected >= b.candidates.size()) continue;
                // Deviation-only Record (fix 2026-09-04): only learn a
                // per-bunsetsu pick when the user has explicitly moved off
                // the default (selected != 0). Passive acceptance of the
                // top candidate — including a DeBERTa rerank result that
                // arrived a moment ago and became the visible top without
                // the user asking for it — must NOT create a learning
                // entry, otherwise short-reading noise (まし→マシ, な→ナ,
                // いた→板 …) gets pinned by the fav guard and can only be
                // cleared by explicit Ctrl+Shift+F5 or manual edit. The
                // joined-reading Record below still fires because a whole-
                // sentence commit IS the user's choice regardless of how
                // any individual clause was reached.
                if (b.selected == 0) { joinedReading += b.reading; clauseReadings.push_back(b.reading); continue; }
                m_pLearning->Record(b.reading, b.candidates[b.selected], ctx);
                joinedReading += b.reading;
                clauseReadings.push_back(b.reading);
            }
            // Also seed the WHOLE-phrase learning. Per-clause records above
            // let Phase B's Reorder promote the right pick on each clause
            // next time, but that still routes the user through the split-
            // and-navigate UI. Recording (joinedReading → joined text) too
            // means the fav fast path in TryConvertAsync grabs the
            // corrected sentence in a single Space, skipping Phase B
            // entirely for inputs the user has already resolved. Guarded on
            // ≥2 clauses so we don't clobber single-clause records with
            // duplicates of the same (reading, text).
            if (!joinedReading.empty() && !text.empty() && m_bunsetsuList.size() >= 2)
            {
                m_pLearning->Record(joinedReading, text, ctx);
            }
        }
        AppendCommittedText(text);
        if (!joinedReading.empty()) m_lastCommittedReading = joinedReading;
        m_lastCommittedClauseReadings = std::move(clauseReadings);
        if (pContext) RequestEditSession(pContext, EditAction::EndCommit, text);
        LeaveBunsetsuMode();
    }
    else if (m_pCandWnd)
    {
        // Prefer the F-key-converted form: F6-F10 hide the candidate window
        // and stash their result in m_fkeyConvertedText, so reading the
        // (now stale/empty) candidate-window selection here would commit the
        // wrong text AND record the wrong learning pair. Fall back to the
        // candidate-window selection for ordinary Space/↓ picks. Mirrors the
        // VK_RETURN commit path; without it, an F-key conversion auto-
        // committed by typing the next chunk instead of Enter loses both the
        // form and its learning.
        std::wstring picked = !m_fkeyConvertedText.empty()
                                  ? m_fkeyConvertedText
                                  : m_pCandWnd->GetSelected();
        if (m_pLearning && !m_lastReading.empty() && !picked.empty())
        {
            m_pLearning->Record(m_lastReading, picked, AppContext::Capture());
        }
        AppendCommittedText(picked);
        if (!m_lastReading.empty()) m_lastCommittedReading = m_lastReading;
        size_t caretShift = BracketPairCaretBackShift(picked);
        // Explicitly SetText(picked) on commit rather than trusting the
        // composition range to still hold what the previous Update wrote.
        // notepad respects range content across Update+EndCommit, but
        // Chromium contenteditable (x.com, etc.) may truncate or replace
        // the range mid-sequence, leaving only the opening char of a
        // 2-char pair like 『』. Passing the text explicitly makes the
        // final write authoritative regardless of host quirks.
        if (pContext) RequestEditSession(pContext, EditAction::EndCommit, picked, caretShift);
    }
    m_romajiBuffer.clear();
    m_compositionConverted = FALSE;
    m_lastReading.clear();
    m_fkeyConvertedText.clear();
    m_nonconvertCycle = 0;
    m_predictionActive = false;
    m_predictionReadings.clear();
    if (m_pCandWnd) m_pCandWnd->Hide();
    return true;
}

// Append `text` to the rolling context buffer and clamp to the recent window.
// We keep the buffer bounded so a hours-long session doesn't bloat memory and
// so the LLM context we eventually send stays short (latency-sensitive path).
void CTextService::EnterBunsetsuMode(std::vector<Bunsetsu> parts,
                                     ITfContext* pContext)
{
    if (parts.empty()) return;
    m_predictionActive = false;
    m_predictionReadings.clear();
    if (m_pLearning) AvoidExcludedBoundary(parts, *m_pLearning);
    for (auto& part : parts) ApplyClauseLearning(part, m_pLearning);
    if (m_candidateUpdates == CandidateUpdates::Fixed)
    {
        auto prev = contextranking::Context(m_docContext, m_recentContext).first;
        for (auto& part : parts)
        {
            if (!prev.empty() && !part.selected && part.candidates.size() > 1)
            {
                const auto compound = ClauseCompound(prev, part);
                if (!compound.empty()) part.candidates = dictionarycontext::Promote(part.candidates, compound);
            }
            prev += part.Selected();
            if (prev.size() > 60) prev.erase(0, prev.size() - 60);
        }
    }
    AvoidExcludedPhrase(parts, m_pLearning);
    m_bunsetsuList = std::move(parts);
    m_focusedBunsetsu = 0;
    RepaintBunsetsu(pContext);

    StartBunsetsuDebertaReorderAsync(pContext);
}

void CTextService::LeaveBunsetsuMode()
{
    m_bunsetsuList.clear();
    m_focusedBunsetsu = 0;
    if (m_pBadgeWnd) m_pBadgeWnd->Hide();
}

void CTextService::RepaintBunsetsu(ITfContext* pContext)
{
    if (!InBunsetsuMode() || !m_pCandWnd) return;
    auto& cur = m_bunsetsuList[m_focusedBunsetsu];

    // Candidate window shows the focused bunsetsu's options. m_lastReading
    // tracks the focused bunsetsu's reading so per-bunsetsu learning on
    // Enter records each piece independently.
    m_pCandWnd->SetCandidates(cur.candidates);
    if (cur.selected < cur.candidates.size())
        m_pCandWnd->SelectIndex(static_cast<int>(cur.selected));
    m_lastReading = cur.reading;
    CaptureConversionEvent(L"display", L"mecab_skk_learning_bunsetsu");

    if (pContext)
    {
        // Update composition FIRST so the bunsetsu offsets we hand to
        // GetTextExt match the post-update text. RequestEditSession also
        // sees we're in Phase B and splits the display attribute so the
        // focused clause renders with the highlight style.
        std::wstring combined = bunsetsu::JoinSelected(m_bunsetsuList);
        RequestEditSession(pContext, EditAction::Update, combined);

        // Anchor the candidate window at the focused bunsetsu's starting
        // column instead of the composition's left edge. Falls back to
        // the legacy anchor if the rect query failed.
        size_t offset = 0;
        for (size_t i = 0; i < m_focusedBunsetsu; ++i)
            offset += m_bunsetsuList[i].Selected().size();
        m_pCandWnd->ShowForRange(QueryBunsetsuAnchorRect(pContext, offset, cur.Selected().size()));
        UpdateBunsetsuBadges(pContext);
    }
    m_compositionConverted = TRUE;
}

void CTextService::CycleNonconvertForm(ITfContext* pContext)
{
    if (!m_pComposition || !pContext) return;

    // Resolve the current romaji buffer to a canonical hiragana form
    // (same FinalizeTrailingN treatment the F-key path uses, so a lone
    // trailing "n" becomes ん instead of disappearing on the cycle).
    auto r = romaji::Convert(m_romajiBuffer);
    std::wstring hira = r.hira + romaji::FinalizeTrailingN(r.remaining);
    if (hira.empty() && m_romajiBuffer.empty()) return;

    // Cycle: 0 = hiragana, 1 = 全角カナ, 2 = 半角カナ, 3 = ローマ字.
    m_nonconvertCycle = (m_nonconvertCycle + 1) % 4;
    std::wstring text;
    switch (m_nonconvertCycle)
    {
    case 0: text = hira;
        break;
    case 1: text = ToFullKatakana(hira);
        break;
    case 2: text = ToHalfKatakana(ToFullKatakana(hira));
        break;
    case 3: text = m_romajiBuffer;
        break;
    }

    if (m_pCandWnd) m_pCandWnd->Hide();
    if (!text.empty()) RequestEditSession(pContext, EditAction::Update, text);
    m_compositionConverted = TRUE;
    m_fkeyConvertedText = text;
    m_lastReading = hira;
}

void CTextService::TryReconvertFromSelection(ITfContext* pContext)
{
    if (!pContext) return;

    auto* mecab = MecabAnalyzer::GetGlobal();

    // Pull the host's current selection text via a read-only edit session.
    // Without a selection (or with a zero-width caret) there's nothing to
    // re-convert, so we bail out quietly.
    struct GetSelText : ITfEditSession
    {
        LONG m_cRef = 1;
        ITfContext* m_ctx;
        std::wstring* m_out;
        GetSelText(ITfContext* c, std::wstring* o) : m_ctx(c), m_out(o) { if (m_ctx) m_ctx->AddRef(); }
        ~GetSelText() { if (m_ctx) m_ctx->Release(); }
        STDMETHODIMP QueryInterface(REFIID riid, void** pp) override
        {
            if (!pp) return E_INVALIDARG;
            *pp = nullptr;
            if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession))
            {
                *pp = static_cast<ITfEditSession*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
        STDMETHODIMP_(ULONG) Release() override
        {
            LONG c = InterlockedDecrement(&m_cRef);
            if (c == 0) delete this;
            return c;
        }

        STDMETHODIMP DoEditSession(TfEditCookie ec) override
        {
            TF_SELECTION sel = {};
            ULONG fetched = 0;
            HRESULT hr = m_ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched);
            if (FAILED(hr) || fetched == 0 || !sel.range) return hr;
            // Probe up to 256 chars — anything longer is almost certainly
            // not a re-convert target (also blows past MeCab's practical
            // per-sentence limit).
            wchar_t buf[256] = {};
            ULONG got = 0;
            sel.range->GetText(ec, 0, buf, 255, &got);
            if (got > 0) m_out->assign(buf, got);
            sel.range->Release();
            return S_OK;
        }
    };

    std::wstring selected;
    auto sess = new GetSelText(pContext, &selected);
    HRESULT hrSession = S_OK;
    pContext->RequestEditSession(m_tfClientId, sess, TF_ES_SYNC | TF_ES_READ, &hrSession);
    sess->Release();

    // Fallback when the host has no explicit selection (just a caret):
    // MS-IME's re-convert picks up the morpheme the caret is inside (or
    // immediately after). We grab text on both sides of the caret, run
    // MeCab on the combined slice, find the morpheme that contains the
    // caret offset, and extend the host selection across that morpheme.
    LONG targetBack = 0;
    LONG targetForward = 0;
    if (selected.empty())
    {
        struct GetCaretSlice : ITfEditSession
        {
            LONG m_cRef = 1;
            ITfContext* m_ctx;
            LONG m_max;
            std::wstring* m_outPrefix;
            std::wstring* m_outSuffix;

            GetCaretSlice(ITfContext* c, LONG max, std::wstring* p, std::wstring* s)
                : m_ctx(c), m_max(max), m_outPrefix(p), m_outSuffix(s)
            {
                if (m_ctx) m_ctx->AddRef();
            }

            ~GetCaretSlice() { if (m_ctx) m_ctx->Release(); }
            STDMETHODIMP QueryInterface(REFIID riid, void** pp) override
            {
                if (!pp) return E_INVALIDARG;
                *pp = nullptr;
                if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession))
                {
                    *pp = static_cast<ITfEditSession*>(this);
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
            STDMETHODIMP_(ULONG) Release() override
            {
                LONG c = InterlockedDecrement(&m_cRef);
                if (c == 0) delete this;
                return c;
            }

            STDMETHODIMP DoEditSession(TfEditCookie ec) override
            {
                TF_SELECTION sel = {};
                ULONG fetched = 0;
                HRESULT hr = m_ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched);
                if (FAILED(hr) || fetched == 0 || !sel.range) return hr;
                // Prefix: clone selection range, walk start back m_max.
                ITfRange* preR = nullptr;
                sel.range->Clone(&preR);
                if (preR)
                {
                    LONG shifted = 0;
                    preR->ShiftStart(ec, -m_max, &shifted, nullptr);
                    wchar_t buf[256] = {};
                    ULONG got = 0;
                    preR->GetText(ec, 0, buf, 255, &got);
                    if (got > 0) m_outPrefix->assign(buf, got);
                    preR->Release();
                }
                // Suffix: clone, walk end forward m_max.
                ITfRange* sufR = nullptr;
                sel.range->Clone(&sufR);
                if (sufR)
                {
                    LONG shifted = 0;
                    sufR->ShiftEnd(ec, m_max, &shifted, nullptr);
                    wchar_t buf[256] = {};
                    ULONG got = 0;
                    sufR->GetText(ec, 0, buf, 255, &got);
                    if (got > 0) m_outSuffix->assign(buf, got);
                    sufR->Release();
                }
                sel.range->Release();
                return S_OK;
            }
        };
        std::wstring prefix, suffix;
        auto gp = new GetCaretSlice(pContext, 20, &prefix, &suffix);
        HRESULT hrGp = S_OK;
        pContext->RequestEditSession(m_tfClientId, gp,
                                     TF_ES_SYNC | TF_ES_READ, &hrGp);
        gp->Release();

        std::wstring combined = prefix + suffix;
        if (!combined.empty() && mecab && mecab->IsReady())
        {
            auto morphemes = mecab->Analyze(combined);
            size_t caretOffset = prefix.size();
            size_t cum = 0;
            for (const auto& m : morphemes)
            {
                size_t end = cum + m.surface.size();
                // Morpheme spans [cum, end). The caret is between chars
                // at position caretOffset (0-based). Adopt this morpheme
                // when the caret falls strictly inside, at its end edge,
                // or — for the first morpheme only — exactly at offset 0.
                bool inside = (caretOffset > cum && caretOffset <= end);
                bool atStart = (cum == 0 && caretOffset == 0);
                if (inside || atStart)
                {
                    selected = m.surface;
                    targetBack = static_cast<LONG>(caretOffset - cum);
                    targetForward = static_cast<LONG>(end - caretOffset);
                    break;
                }
                cum = end;
            }
        }
    }

    if (selected.empty())
    {
        OutputDebugStringW(L"[GenerativeIME] Reconvert: no selection and caret morpheme lookup failed\n");
        return;
    }

    // Caret-fallback case: extend the host selection so it covers the
    // identified morpheme on both sides of the caret. The composition
    // then overwrites that range instead of inserting after the caret.
    if (targetBack > 0 || targetForward > 0)
    {
        struct ExtendRange : ITfEditSession
        {
            LONG m_cRef = 1;
            ITfContext* m_ctx;
            LONG m_back;
            LONG m_forward;

            ExtendRange(ITfContext* c, LONG b, LONG f)
                : m_ctx(c), m_back(b), m_forward(f) { if (m_ctx) m_ctx->AddRef(); }

            ~ExtendRange() { if (m_ctx) m_ctx->Release(); }
            STDMETHODIMP QueryInterface(REFIID riid, void** pp) override
            {
                if (!pp) return E_INVALIDARG;
                *pp = nullptr;
                if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession))
                {
                    *pp = static_cast<ITfEditSession*>(this);
                    AddRef();
                    return S_OK;
                }
                return E_NOINTERFACE;
            }

            STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
            STDMETHODIMP_(ULONG) Release() override
            {
                LONG c = InterlockedDecrement(&m_cRef);
                if (c == 0) delete this;
                return c;
            }

            STDMETHODIMP DoEditSession(TfEditCookie ec) override
            {
                TF_SELECTION sel = {};
                ULONG fetched = 0;
                HRESULT hr = m_ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched);
                if (FAILED(hr) || fetched == 0 || !sel.range) return hr;
                LONG shifted = 0;
                if (m_back > 0)
                    sel.range->ShiftStart(ec, -m_back, &shifted, nullptr);
                if (m_forward > 0)
                    sel.range->ShiftEnd(ec, m_forward, &shifted, nullptr);
                m_ctx->SetSelection(ec, 1, &sel);
                sel.range->Release();
                return S_OK;
            }
        };
        auto ext = new ExtendRange(pContext, targetBack, targetForward);
        HRESULT hrExt = S_OK;
        pContext->RequestEditSession(m_tfClientId, ext,
                                     TF_ES_SYNC | TF_ES_READWRITE, &hrExt);
        ext->Release();
    }

    // Recover the reading. Pure-kana selections are already the reading
    // we'd want; mixed kanji selections go through MeCab's pronunciation
    // field. Falls back to the literal selection if MeCab can't parse it.
    std::wstring reading;
    if (mecab && mecab->IsReady())
    {
        auto morphemes = mecab->Analyze(selected);
        for (const auto& m : morphemes)
        {
            if (!m.pronunciation.empty()) reading += m.pronunciation;
            else reading += m.surface;
        }
    }
    if (reading.empty()) reading = selected;

    wchar_t logbuf[300];
    swprintf_s(logbuf,
               L"[GenerativeIME] Reconvert: selection=\"%s\" reading=\"%s\"\n",
               selected.c_str(), reading.c_str());
    OutputDebugStringW(logbuf);

    // Replace the host selection with the recovered reading as a fresh
    // composition. From here the normal Space / candidate flow takes
    // over; commit will overwrite the selected range with the user's
    // pick.
    m_romajiBuffer.clear();
    m_compositionConverted = FALSE;
    m_fkeyConvertedText.clear();
    m_nonconvertCycle = 0;
    // m_lastReading is the SOURCE that TryConvertAsync reads from
    // on the reconvert path (m_romajiBuffer is empty). Set it before
    // starting the composition.
    m_lastReading = reading;
    LeaveBunsetsuMode();
    if (m_pCandWnd) m_pCandWnd->Hide();

    RequestEditSession(pContext, EditAction::StartAndUpdate, reading);
    TryConvertAsync(pContext);
}

void CTextService::ResizeFocusedBunsetsu(int delta, ITfContext* pContext)
{
    m_conversionEvents.Action(L"boundary_change");
    if (!InBunsetsuMode() || delta == 0) return;
    if (m_focusedBunsetsu >= m_bunsetsuList.size()) return;

    auto* mecab = MecabAnalyzer::GetGlobal();
    auto* skk = SkkDictionary::GetGlobal();

    // NB: reference-into-vector semantics. We used to hold `auto& cur =
    // m_bunsetsuList[m_focusedBunsetsu]` across mutations of the same
    // vector — every push_back/erase can reallocate the backing storage
    // and turn `cur` into a dangling reference. Writing to it then leaves
    // the actual m_bunsetsuList[m_focusedBunsetsu] unchanged and the join
    // ended up with the pre-shrink reading followed by the popped-off
    // character (「したじっそう」→「したじっそうう」on Shift+← was the
    // concrete case). Snapshot the current reading as a plain string,
    // mutate the vector freely, and index into it afresh at the very
    // end to write the new focused bunsetsu.
    const std::wstring curReading = m_bunsetsuList[m_focusedBunsetsu].reading;

    if (delta > 0)
    {
        // Grow: pull the first character of the next bunsetsu onto the
        // end of the focused one. No-op when there's no next bunsetsu
        // to draw from.
        if (m_focusedBunsetsu + 1 >= m_bunsetsuList.size()) return;
        const std::wstring nxtReading = m_bunsetsuList[m_focusedBunsetsu + 1].reading;
        if (nxtReading.empty()) return;

        std::wstring newCur = curReading + nxtReading.substr(0, 1);
        std::wstring newNxt = nxtReading.substr(1);

        Bunsetsu newFocused = RebuildClause(newCur, mecab, skk, m_pLearning);
        ApplyClauseLearning(newFocused, m_pLearning);
        if (newNxt.empty())
        {
            // The next bunsetsu's reading was fully absorbed. Erase FIRST
            // so the focused-slot write at the end doesn't need to shift.
            m_bunsetsuList.erase(m_bunsetsuList.begin() + m_focusedBunsetsu + 1);
        }
        else
        {
            auto rebuilt = RebuildClause(newNxt, mecab, skk, m_pLearning);
            ApplyClauseLearning(rebuilt, m_pLearning);
            m_bunsetsuList[m_focusedBunsetsu + 1] = std::move(rebuilt);
        }
        m_bunsetsuList[m_focusedBunsetsu] = std::move(newFocused);
    }
    else
    {
        // Shrink: peel the last character off the focused bunsetsu's
        // reading and prepend it to the next bunsetsu (creating one if
        // there isn't a next). No-op if focused is already one char —
        // we can't shrink to zero.
        if (curReading.size() <= 1) return;
        wchar_t moved = curReading.back();
        std::wstring newCur = curReading.substr(0, curReading.size() - 1);

        if (m_focusedBunsetsu + 1 < m_bunsetsuList.size())
        {
            std::wstring nxtReading = m_bunsetsuList[m_focusedBunsetsu + 1].reading;
            std::wstring newNxt;
            newNxt.push_back(moved);
            newNxt += nxtReading;
            m_bunsetsuList[m_focusedBunsetsu + 1] =
                RebuildClause(newNxt, mecab, skk, m_pLearning);
        }
        else
        {
            // No tail bunsetsu — create one for the orphaned character so
            // the user can still navigate to it with → / Tab. push_back
            // can reallocate the vector, which is exactly why we snapshot
            // curReading up top and index the focused-slot write at the
            // very end instead of holding a reference across this call.
            Bunsetsu tail;
            tail.reading = std::wstring(1, moved);
            tail = RebuildClause(tail.reading, mecab, skk, m_pLearning);
            m_bunsetsuList.push_back(std::move(tail));
        }
        m_bunsetsuList[m_focusedBunsetsu] = RebuildClause(newCur, mecab, skk, m_pLearning);
        ApplyClauseLearning(m_bunsetsuList[m_focusedBunsetsu], m_pLearning);
        ApplyClauseLearning(m_bunsetsuList[m_focusedBunsetsu + 1], m_pLearning);
    }

    wchar_t logbuf[200];
    swprintf_s(logbuf,
               L"[GenerativeIME] Phase B resize: delta=%+d focused=%zu reading=%s parts=%zu\n",
               delta, m_focusedBunsetsu,
               m_bunsetsuList[m_focusedBunsetsu].reading.c_str(),
               m_bunsetsuList.size());
    OutputDebugStringW(logbuf);

    AvoidExcludedPhrase(m_bunsetsuList, m_pLearning);
    RepaintBunsetsu(pContext);
}

void CTextService::AppendCommittedText(const std::wstring& text, bool watchable)
{
    if (text.empty()) return;
    m_docVocabTick = 0;
    // Every commit path funnels through here, which makes it the one spot
    // that reliably sees "the previous conversion result" for F4 repeat.
    m_lastCommittedText = text;
    m_recentContext.append(text);
    if (m_recentContext.size() > kRecentContextMax)
    {
        m_recentContext.erase(0, m_recentContext.size() - kRecentContextMax);
    }
    // Arm the backspace-erase watch. Surrogate pairs get skipped: the host's
    // backspace behavior over a surrogate is inconsistent (some delete two
    // wchar, some delete one visible glyph = two wchar as one press), and
    // a partial match would either false-negative or corrupt the doc via
    // our verified-delete path.
    if (watchable)
    {
        bool hasSurrogate = false;
        for (wchar_t c : text)
        {
            if (c >= 0xD800 && c <= 0xDFFF) { hasSurrogate = true; break; }
        }
        m_backspaceWatchBuffer = hasSurrogate ? std::wstring() : text;
    }
    else
    {
        // Any prior watch is stale now (something else got committed on top).
        m_backspaceWatchBuffer.clear();
    }
}

// Writes a short debug line to a log file so we can diagnose things
// like preserved-key routing without needing DebugView. UTF-8, CRLF.
// Two-path strategy: prefer %APPDATA%\GenerativeIME\ime-debug.log; on
// any failure (COM not initialized in the loading process, ACL denies
// the write, whatever) fall back to %TEMP%\GenerativeIME-debug.log.
// TIP DLLs load into arbitrary host processes and %APPDATA% resolution
// via SHGetKnownFolderPath needs COM in a state we can't count on;
// %TEMP% only needs the plain env-var and is writable from every user
// process. Silently no-ops if BOTH targets are unreachable — a log
// helper must never break IME input.
static void AppendDebugLine(const wchar_t* line)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t stamped[512];
    swprintf_s(stamped, L"%04d-%02d-%02dT%02d:%02d:%02d [pid=%lu] %s\r\n",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
               GetCurrentProcessId(), line);

    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, stamped, -1, nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 1) return;
    std::string utf8(static_cast<size_t>(utf8Len) - 1, '\0');
    WideCharToMultiByte(CP_UTF8, 0, stamped, -1, utf8.data(), utf8Len - 1, nullptr, nullptr);

    auto tryWrite = [&](const std::wstring& path) -> bool
    {
        HANDLE h = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) return false;
        DWORD w = 0;
        BOOL ok = WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &w, nullptr);
        CloseHandle(h);
        return ok != FALSE;
    };

    // Primary path via env var (avoids SHGetKnownFolderPath / COM dep).
    wchar_t appdata[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, _countof(appdata));
    if (n > 0 && n < _countof(appdata))
    {
        std::wstring dir = appdata;
        dir += L"\\GenerativeIME";
        CreateDirectoryW(dir.c_str(), nullptr);
        if (tryWrite(dir + L"\\ime-debug.log")) return;
    }

    // Fallback path.
    wchar_t tmp[MAX_PATH * 2];
    n = GetEnvironmentVariableW(L"TEMP", tmp, _countof(tmp));
    if (n > 0 && n < _countof(tmp))
    {
        std::wstring path = tmp;
        path += L"\\GenerativeIME-debug.log";
        tryWrite(path);
    }
}

void CTextService::LogMisconversionAttempt()
{
    // Resolve %APPDATA%\GenerativeIME\misconversions.log using the env
    // var (SHGetKnownFolderPath needs COM initialized in the host
    // process — some TIP hosts don't guarantee that at load time, and
    // AppendDebugLine hit exactly that failure earlier). Reuses the
    // parent directory of SkkDictionary::UserDictDir so users already
    // looking there for their dict files find the log alongside.
    wchar_t appdata[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, _countof(appdata));
    if (n == 0 || n >= _countof(appdata)) return;
    std::wstring dir = appdata;
    dir += L"\\GenerativeIME";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring path = dir + L"\\misconversions.log";

    // Snapshot the state we care about. Reading DisplayForMode's output
    // gives us what the user was actually SEEING in the composition,
    // which is often more informative than the raw ASCII buffer alone
    // (a lone "j" in Hiragana mode still shows as "j"; a "watashi" shows
    // as「わたし」).
    std::wstring display = DisplayForMode(m_romajiBuffer, m_imeMode);

    std::wstring cands;
    std::wstring selected;
    if (m_pCandWnd)
    {
        selected = m_pCandWnd->GetSelected();
        const auto& list = m_pCandWnd->GetCandidates();
        for (size_t i = 0; i < list.size(); ++i)
        {
            if (i > 0) cands += L" | ";
            cands += list[i];
        }
    }

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t timestamp[64];
    swprintf_s(timestamp, L"%04d-%02d-%02dT%02d:%02d:%02d",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    // Build the entry. One block per Ctrl+F5 tap, separated by blank
    // line, ASCII field names so `grep buffer:` etc. works on the file.
    // CRLF line endings so it opens cleanly in Notepad without turning
    // into one long line.
    auto boolStr = [](bool b) { return b ? L"true" : L"false"; };
    std::wstring entry;
    entry += L"--- ";
    entry += timestamp;
    entry += L" ---\r\n";
    entry += L"buffer: ";
    entry += m_romajiBuffer;
    entry += L"\r\n";
    entry += L"display: ";
    entry += display;
    entry += L"\r\n";
    entry += L"lastReading: ";
    entry += m_lastReading;
    entry += L"\r\n";
    entry += L"selected: ";
    entry += selected;
    entry += L"\r\n";
    entry += L"candidates: ";
    entry += cands;
    entry += L"\r\n";
    entry += L"lastCommitted: ";
    entry += m_lastCommittedText;
    entry += L"\r\n";
    entry += L"context: ";
    entry += m_recentContext;
    entry += L"\r\n";
    entry += L"imeMode: ";
    entry += std::to_wstring(static_cast<int>(m_imeMode));
    entry += L"\r\n";
    entry += L"converted: ";
    entry += boolStr(m_compositionConverted != 0);
    entry += L"\r\n";
    entry += L"predictionActive: ";
    entry += boolStr(m_predictionActive);
    entry += L"\r\n";
    entry += L"bunsetsuMode: ";
    entry += boolStr(InBunsetsuMode());
    entry += L"\r\n";
    entry += L"forgetReading: ";
    entry += m_lastCommittedReading;
    entry += L"\r\n";
    entry += L"\r\n";

    // Convert to UTF-8 for cross-tool friendliness (grep / rg / VS Code
    // default to UTF-8; wchar_t writes would need a BOM and produce a
    // file most Unix tools mishandle).
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, entry.c_str(), static_cast<int>(entry.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return;
    std::string utf8(static_cast<size_t>(utf8Len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, entry.c_str(), static_cast<int>(entry.size()),
                        utf8.data(), utf8Len, nullptr, nullptr);

    HANDLE h = CreateFileW(path.c_str(),
                           FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr,
                           OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) return;

    // Write a UTF-8 BOM only if the file was just created (size==0).
    // OPEN_ALWAYS returns the existing file if it was already there, so
    // this preserves the BOM state for repeated appends.
    LARGE_INTEGER size = {};
    GetFileSizeEx(h, &size);
    if (size.QuadPart == 0)
    {
        constexpr unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
        DWORD written = 0;
        WriteFile(h, bom, 3, &written, nullptr);
    }

    DWORD written = 0;
    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(h);

    // Forget the bad pick — the commit that just went to disk (and its
    // scoped variants) gets stripped so it stops overriding the dict
    // head next time this reading comes up. Without this, dictionary
    // fixes to promote the correct kanji have no effect until the user
    // manually greps learning.txt because GetFav's cascade returns the
    // wrong learned candidate before Reorder ever sees the fresh SKK
    // ordering.
    //
    // For a bunsetsu commit we ALSO forget each clause reading
    // individually. The join covers the whole-phrase fav entry, but
    // Record wrote a separate per-clause row for each 文節 in the same
    // pass, and if we don't remove those the wrong per-clause pick
    // still resurfaces on future compositions that split the same way.
    // Concrete case: ついかしたじっそう → 付いか下実装 committed both
    //「ついかした/付いかした」 AND 「じっそう/下実装」 as per-clause
    // learnings; forgetting only the whole reading left the two rows
    // behind.
    //
    // Clears both trackers so a second Ctrl+Shift+F5 tap in a row
    // doesn't attempt to re-forget readings that are already gone.
    if (m_pLearning)
    {
        if (!m_lastCommittedReading.empty())
            m_pLearning->ForgetReading(m_lastCommittedReading);
        for (const auto& r : m_lastCommittedClauseReadings)
            if (!r.empty()) m_pLearning->ForgetReading(r);
        m_lastCommittedReading.clear();
        m_lastCommittedClauseReadings.clear();
    }

    wchar_t debugbuf[300];
    swprintf_s(debugbuf, L"[GenerativeIME] Ctrl+F5: logged misconversion to %s (%zu bytes)\n",
               path.c_str(), utf8.size());
    OutputDebugStringW(debugbuf);
}

void CTextService::LogBadCandidateAttempt()
{
    m_conversionEvents.Action(L"candidate_reject");
    // 候補窓可視中に Ctrl+Shift+F5 を叩いた時の記録先。
    // %APPDATA%\GenerativeIME\bad_candidates.log に UTF-8 で追記する。
    // misconversions.log と分離することで、確定済のミスコンバージョン
    // と「候補として出てくるだけで既におかしいもの」を後の解析で区別
    // できる (前者は Ranking/Learning の問題、後者は辞書/生成の問題)。
    wchar_t appdata[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, _countof(appdata));
    if (n == 0 || n >= _countof(appdata)) return;
    std::wstring dir = appdata;
    dir += L"\\GenerativeIME";
    CreateDirectoryW(dir.c_str(), nullptr);
    std::wstring path = dir + L"\\bad_candidates.log";

    std::wstring display = DisplayForMode(m_romajiBuffer, m_imeMode);

    std::wstring cands;
    std::wstring selected;
    int selectedIndex = -1;
    if (m_pCandWnd)
    {
        selected = m_pCandWnd->GetSelected();
        selectedIndex = m_pCandWnd->GetSelectedIndex();
        const auto& list = m_pCandWnd->GetCandidates();
        for (size_t i = 0; i < list.size(); ++i)
        {
            if (i > 0) cands += L" | ";
            cands += list[i];
        }
    }

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t timestamp[64];
    swprintf_s(timestamp, L"%04d-%02d-%02dT%02d:%02d:%02d",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    auto boolStr = [](bool b) { return b ? L"true" : L"false"; };
    std::wstring entry;
    entry += L"--- ";
    entry += timestamp;
    entry += L" ---\r\n";
    entry += L"kind: bad_candidate\r\n";
    entry += L"buffer: ";
    entry += m_romajiBuffer;
    entry += L"\r\n";
    entry += L"display: ";
    entry += display;
    entry += L"\r\n";
    entry += L"reading: ";
    entry += m_lastReading;
    entry += L"\r\n";
    entry += L"selectedIndex: ";
    entry += std::to_wstring(selectedIndex);
    entry += L"\r\n";
    entry += L"selected: ";
    entry += selected;
    entry += L"\r\n";
    entry += L"candidates: ";
    entry += cands;
    entry += L"\r\n";
    entry += L"context: ";
    entry += m_recentContext;
    entry += L"\r\n";
    entry += L"imeMode: ";
    entry += std::to_wstring(static_cast<int>(m_imeMode));
    entry += L"\r\n";
    entry += L"converted: ";
    entry += boolStr(m_compositionConverted != 0);
    entry += L"\r\n";
    entry += L"predictionActive: ";
    entry += boolStr(m_predictionActive);
    entry += L"\r\n";
    entry += L"bunsetsuMode: ";
    entry += boolStr(InBunsetsuMode());
    entry += L"\r\n";
    entry += L"\r\n";

    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, entry.c_str(), static_cast<int>(entry.size()),
                                      nullptr, 0, nullptr, nullptr);
    if (utf8Len <= 0) return;
    std::string utf8(static_cast<size_t>(utf8Len), '\0');
    WideCharToMultiByte(CP_UTF8, 0, entry.c_str(), static_cast<int>(entry.size()),
                        utf8.data(), utf8Len, nullptr, nullptr);

    HANDLE h = CreateFileW(path.c_str(),
                           FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr,
                           OPEN_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) return;

    LARGE_INTEGER size = {};
    GetFileSizeEx(h, &size);
    if (size.QuadPart == 0)
    {
        constexpr unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
        DWORD written = 0;
        WriteFile(h, bom, 3, &written, nullptr);
    }

    DWORD written = 0;
    WriteFile(h, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(h);

    // 学習トラッカーには触らない。確定前なので LearningStore にまだ
    // 入っていない ⇒ ForgetReading を呼んでも副作用が無い(むしろ
    // 「今回このキーで消したい」意図と合わない)。将来 blacklist を
    // 走らせたい場合は Shift+Delete と別経路で拡張する。

    wchar_t debugbuf[300];
    swprintf_s(debugbuf, L"[GenerativeIME] Ctrl+Shift+F5: logged bad candidate to %s (%zu bytes)\n",
               path.c_str(), utf8.size());
    OutputDebugStringW(debugbuf);
}

bool CTextService::ToggleCodepointInPlace(ITfContext* pContext)
{
    if (!pContext) return false;

    // Decide direction based on the LAST commit we saw. Two shapes flip:
    //   Hex → Char: 4-6 hex chars representing a valid scalar → the char
    //   Char → Hex: 1-2 wchars (single BMP char or a surrogate pair) → hex
    // Any other last-commit shape (empty, longer than 6, non-hex etc.)
    // means we can't do a clean toggle — return false so the caller can
    // fall back or just no-op.
    const std::wstring& last = m_lastCommittedText;
    if (last.empty()) return false;

    std::wstring rep;
    LONG replaceLen = 0;

    auto hexVal = [](wchar_t c) -> int
    {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
        if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
        return -1;
    };

    // Hex → Char: check ONLY when the entire last-commit is 4-6 hex chars,
    // to avoid grabbing arbitrary trailing hex-looking characters the user
    // may have typed for other reasons (e.g. "cafe" ends in valid hex but
    // is a word). The 4-6 length gate is the same one the forward F5 branch
    // uses to parse a hex codepoint.
    bool hexToChar = false;
    if (last.size() >= 4 && last.size() <= 6)
    {
        unsigned cp = 0;
        bool ok = true;
        for (wchar_t c : last)
        {
            int v = hexVal(c);
            if (v < 0)
            {
                ok = false;
                break;
            }
            cp = (cp << 4) | static_cast<unsigned>(v);
        }
        if (ok && cp <= 0x10FFFF && (cp < 0xD800 || cp > 0xDFFF))
        {
            if (cp <= 0xFFFF)
            {
                rep.push_back(static_cast<wchar_t>(cp));
            }
            else
            {
                unsigned s = cp - 0x10000;
                rep.push_back(static_cast<wchar_t>(0xD800 | (s >> 10)));
                rep.push_back(static_cast<wchar_t>(0xDC00 | (s & 0x3FF)));
            }
            replaceLen = static_cast<LONG>(last.size());
            hexToChar = true;
        }
    }

    // Char → Hex: fall back when it wasn't clean hex. Take the last one
    // or two wchars off the commit — surrogate pairs go together — and
    // emit the U+xxxx form as hex text. Digits render 4 wide for BMP,
    // 5-6 wide for supplementary planes; the width matches what the
    // forward F5 branch expects when the user hits F5 again.
    if (!hexToChar)
    {
        unsigned cp = 0;
        LONG take = 1;
        if (last.size() >= 2)
        {
            wchar_t hi = last[last.size() - 2];
            wchar_t lo = last[last.size() - 1];
            if (hi >= 0xD800 && hi <= 0xDBFF && lo >= 0xDC00 && lo <= 0xDFFF)
            {
                cp = 0x10000 + (static_cast<unsigned>(hi - 0xD800) << 10)
                    + static_cast<unsigned>(lo - 0xDC00);
                take = 2;
            }
            else
            {
                cp = static_cast<unsigned>(lo);
            }
        }
        else
        {
            cp = static_cast<unsigned>(last.back());
        }
        wchar_t hex[8];
        swprintf_s(hex, cp <= 0xFFFF ? L"%04X" : L"%05X", cp);
        rep = hex;
        replaceLen = take;
    }

    // Sync edit session: extend the current selection backwards `replaceLen`
    // chars (the tail of the commit we want to replace) and SetText it with
    // `rep`. We snapshotted the last-commit shape from m_lastCommittedText
    // above; the session runs on the same UI thread so no host input can
    // have moved the tail between now and DoEditSession.
    struct ToggleSession : ITfEditSession
    {
        LONG m_cRef = 1;
        ITfContext* m_ctx;
        LONG m_len;
        const wchar_t* m_repText;
        LONG m_repLen;
        bool m_ok = false;

        ToggleSession(ITfContext* c, LONG len, const wchar_t* rep, LONG repLen)
            : m_ctx(c), m_len(len), m_repText(rep), m_repLen(repLen)
        {
            if (m_ctx) m_ctx->AddRef();
        }

        ~ToggleSession() { if (m_ctx) m_ctx->Release(); }

        STDMETHODIMP QueryInterface(REFIID riid, void** pp) override
        {
            if (!pp) return E_INVALIDARG;
            *pp = nullptr;
            if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession))
            {
                *pp = static_cast<ITfEditSession*>(this);
                AddRef();
                return S_OK;
            }
            return E_NOINTERFACE;
        }

        STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
        STDMETHODIMP_(ULONG) Release() override
        {
            LONG c = InterlockedDecrement(&m_cRef);
            if (c == 0) delete this;
            return c;
        }

        STDMETHODIMP DoEditSession(TfEditCookie ec) override
        {
            TF_SELECTION sel = {};
            ULONG fetched = 0;
            if (FAILED(m_ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched))
                || fetched == 0 || !sel.range)
                return S_OK;

            ITfRange* pRange = nullptr;
            sel.range->Clone(&pRange);
            sel.range->Release();
            if (!pRange) return S_OK;

            LONG shifted = 0;
            pRange->ShiftStart(ec, -m_len, &shifted, nullptr);
            if (shifted != -m_len)
            {
                // Fewer chars before the caret than we thought — the host
                // moved the caret or edited between our commit snapshot and
                // now. Bail without touching the document.
                pRange->Release();
                return S_OK;
            }

            HRESULT hr = pRange->SetText(ec, 0, m_repText, m_repLen);
            if (SUCCEEDED(hr))
            {
                pRange->Collapse(ec, TF_ANCHOR_END);
                TF_SELECTION newSel = {};
                newSel.range = pRange;
                newSel.style.ase = TF_AE_END;
                newSel.style.fInterimChar = FALSE;
                m_ctx->SetSelection(ec, 1, &newSel);
                m_ok = true;
            }
            pRange->Release();
            return S_OK;
        }
    };

    auto* s = new ToggleSession(pContext, replaceLen, rep.c_str(), static_cast<LONG>(rep.length()));
    HRESULT hrSess = S_OK;
    HRESULT hr = pContext->RequestEditSession(m_tfClientId, s,
                                              TF_ES_SYNC | TF_ES_READWRITE, &hrSess);
    bool ok = s->m_ok;
    s->Release();
    if (FAILED(hr) || FAILED(hrSess) || !ok) return false;

    // Refresh our commit snapshot so a subsequent F5 tap toggles again
    // from the newly-inserted form, not the old one. Also patch
    // m_recentContext (LLM prompt context) so we don't send an
    // inconsistent tail.
    m_lastCommittedText = rep;
    if (m_recentContext.size() >= static_cast<size_t>(replaceLen))
        m_recentContext.erase(m_recentContext.size() - static_cast<size_t>(replaceLen));
    m_recentContext.append(rep);
    if (m_recentContext.size() > kRecentContextMax)
        m_recentContext.erase(0, m_recentContext.size() - kRecentContextMax);
    return true;
}

bool CTextService::TryConsumeCommittedTailChar(ITfContext* pContext, wchar_t expected)
{
    if (!pContext) return false;

    class DeleteTailSession : public ITfEditSession
    {
        LONG m_cRef = 1;
        ITfContext* m_ctx;
        wchar_t m_expected;
    public:
        bool m_ok = false;
        DeleteTailSession(ITfContext* c, wchar_t e) : m_ctx(c), m_expected(e) {}

        STDMETHODIMP QueryInterface(REFIID r, void** pp) override
        {
            if (!pp) return E_POINTER;
            if (IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, IID_ITfEditSession))
            {
                *pp = static_cast<ITfEditSession*>(this);
                AddRef();
                return S_OK;
            }
            *pp = nullptr;
            return E_NOINTERFACE;
        }
        STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&m_cRef); }
        STDMETHODIMP_(ULONG) Release() override
        {
            LONG c = InterlockedDecrement(&m_cRef);
            if (c == 0) delete this;
            return c;
        }

        STDMETHODIMP DoEditSession(TfEditCookie ec) override
        {
            TF_SELECTION sel = {};
            ULONG fetched = 0;
            if (FAILED(m_ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched))
                || fetched == 0 || !sel.range)
                return S_OK;

            ITfRange* pRange = nullptr;
            sel.range->Clone(&pRange);
            sel.range->Release();
            if (!pRange) return S_OK;

            // 1 wchar back only. Callers guarantee `expected` is BMP (surrogate
            // commits skip the watch upstream), so a single ShiftStart is
            // sufficient to peek the tail char.
            LONG shifted = 0;
            pRange->ShiftStart(ec, -1, &shifted, nullptr);
            if (shifted != -1)
            {
                pRange->Release();
                return S_OK;
            }

            wchar_t ch = 0;
            ULONG got = 0;
            pRange->GetText(ec, 0, &ch, 1, &got);
            if (got != 1 || ch != m_expected)
            {
                // Caret was moved / the doc was edited between our commit and
                // this backspace, or the tail char doesn't match. Bail without
                // touching anything — caller will drop the watch and let the
                // host handle the key.
                pRange->Release();
                return S_OK;
            }

            HRESULT hr = pRange->SetText(ec, 0, nullptr, 0);
            if (SUCCEEDED(hr))
            {
                pRange->Collapse(ec, TF_ANCHOR_END);
                TF_SELECTION newSel = {};
                newSel.range = pRange;
                newSel.style.ase = TF_AE_END;
                newSel.style.fInterimChar = FALSE;
                m_ctx->SetSelection(ec, 1, &newSel);
                m_ok = true;
            }
            pRange->Release();
            return S_OK;
        }
    };

    auto* s = new DeleteTailSession(pContext, expected);
    HRESULT hrSess = S_OK;
    HRESULT hr = pContext->RequestEditSession(m_tfClientId, s,
                                              TF_ES_SYNC | TF_ES_READWRITE, &hrSess);
    bool ok = s->m_ok;
    s->Release();
    return SUCCEEDED(hr) && SUCCEEDED(hrSess) && ok;
}

LRESULT CALLBACK CTextService::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCCREATE)
    {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
    }
    auto* self = reinterpret_cast<CTextService*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self)
    {
        if (msg == WM_TIMER && wParam == kPredictionTimer)
        {
            KillTimer(hwnd, kPredictionTimer);
            self->StartContextPrediction();
            return 0;
        }
        if (msg == WM_CONTEXT_PREDICTION_DONE)
        {
            self->HandleContextPrediction(reinterpret_cast<PendingContextPrediction*>(lParam));
            return 0;
        }
        if (msg == WM_CONTINUATION_RANKING_DONE)
        {
            self->HandleContinuationRanking(reinterpret_cast<PendingContinuationRanking*>(lParam));
            return 0;
        }
        if (msg == WM_DEFERRED_START_COMPOSITION)
        {
            self->FlushDeferredCompositionStart();
            return 0;
        }
        if (msg == WM_DEBERTA_REORDER_DONE)
        {
            self->HandleDebertaReorderDone(reinterpret_cast<PendingDebertaReorderRequest*>(lParam));
            return 0;
        }
        if (msg == WM_BUNSETSU_DEBERTA_REORDER_DONE)
        {
            self->HandleBunsetsuDebertaReorderDone(
                reinterpret_cast<PendingBunsetsuDebertaReorderRequest*>(lParam));
            return 0;
        }
        if (msg == WM_LANGBAR_MENU)
        {
            int x = static_cast<short>(LOWORD(lParam));
            int y = static_cast<short>(HIWORD(lParam));
            self->ShowLangBarMenu(x, y);
            return 0;
        }
        if (msg == WM_SET_IME_MODE)
        {
            // wParam encodes ImeMode (0=Off, 1=Hiragana, 2=FullKatakana,
            // 3=HalfKatakana, 4=FullAlnum). Clamp to known values.
            int v = static_cast<int>(wParam);
            {
                wchar_t buf[128];
                swprintf_s(buf, L"[GenerativeIME] WM_SET_IME_MODE this=%p hwnd=%p wParam=%d\n",
                           self, hwnd, v);
                OutputDebugStringW(buf);
            }
            if (v < 0 || v > 4) v = 1;
            self->SetImeMode(static_cast<ImeMode>(v));
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// Disabled in the rollback — see CLangBarItemButton::OnClick comment.
// Kept as a no-op so the WM_LANGBAR_MENU handler in StaticWndProc still has
// a target; we'll re-enable when the menu hosting is redesigned.
void CTextService::ShowLangBarMenu(int /*x*/, int /*y*/)
{
}

HWND CTextService::GetPopupOwnerHwnd() const
{
    return m_pCandWnd ? m_pCandWnd->GetHwnd() : nullptr;
}

// Changes the shaping mode (affects how the romaji buffer is rendered into
// the composition) AND syncs the IME on/off state to match (Off mode disables
// the IME entirely; any other mode keeps it on).
void CTextService::SetImeMode(ImeMode mode)
{
    {
        wchar_t buf[160];
        swprintf_s(buf, L"[GenerativeIME] SetImeMode enter this=%p mode=%d cur isImeOn=%d cur imeMode=%d\n",
                   this, mode, static_cast<int>(m_isImeOn), m_imeMode);
        OutputDebugStringW(buf);
    }

    m_imeMode = mode;
    BOOL wantOn = (mode != ImeMode::Off);

    // Drive on/off + LangBar repaint directly. We don't rely on the OPENCLOSE
    // OnChange callback to propagate the new state to the pill — that route
    // is observably late when the change originates from the tray menu
    // (off → on with a non-default mode showed the old icon until the next
    // 半角/全角 key tap). Updating in-process state synchronously fixes that;
    // OnChange will still fire and SyncImeStateFromCompartments will no-op
    // because the values already match.
    if (wantOn != m_isImeOn)
    {
        m_isImeOn = wantOn;
        if (!m_isImeOn) m_romajiBuffer.clear();
        SetImeOpenClose(wantOn);
    }
    if (m_pLangBarItem) m_pLangBarItem->UpdateMode();

    {
        wchar_t buf[128];
        swprintf_s(buf, L"[GenerativeIME] SetImeMode exit isImeOn=%d imeMode=%d\n",
                   static_cast<int>(m_isImeOn), m_imeMode);
        OutputDebugStringW(buf);
    }
}

HRESULT CTextService::InitMessageWindow()
{
    if (m_hwndMsg) return S_OK;

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = g_hInst;
    wc.lpszClassName = kMsgWndClass;
    RegisterClassExW(&wc); // ignore "already registered" error from re-Activate

    m_hwndMsg = CreateWindowExW(0, kMsgWndClass, nullptr, 0,
                                0, 0, 0, 0, HWND_MESSAGE, nullptr, g_hInst, this);
    if (m_hwndMsg)
    {
        m_predictionMailbox = std::make_shared<ContextPredictionMailbox>();
        m_predictionMailbox->receiver = m_hwndMsg;
        m_continuationMailbox = std::make_shared<ContextPredictionMailbox>();
        m_continuationMailbox->receiver = m_hwndMsg;
    }
    return m_hwndMsg ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

void CTextService::UninitMessageWindow()
{
    if (m_reorderMailbox)
    {
        std::lock_guard<std::mutex> lock(m_reorderMailbox->mutex);
        m_reorderMailbox->receiver = nullptr;
    }
    m_reorderMailbox.reset();
    m_wordContext.reset();
    m_clauseContext.reset();
    if (m_continuationMailbox)
    {
        std::lock_guard<std::mutex> lock(m_continuationMailbox->mutex);
        m_continuationMailbox->receiver = nullptr;
    }
    m_continuationMailbox.reset();
    if (m_predictionMailbox)
    {
        std::lock_guard<std::mutex> lock(m_predictionMailbox->mutex);
        m_predictionMailbox->receiver = nullptr;
    }
    m_predictionMailbox.reset();
    if (m_hwndMsg)
    {
        MSG message{};
        while (PeekMessageW(&message, m_hwndMsg, WM_DEBERTA_REORDER_DONE, WM_DEBERTA_REORDER_DONE, PM_REMOVE))
            delete reinterpret_cast<PendingDebertaReorderRequest*>(message.lParam);
        while (PeekMessageW(&message, m_hwndMsg, WM_BUNSETSU_DEBERTA_REORDER_DONE, WM_BUNSETSU_DEBERTA_REORDER_DONE, PM_REMOVE))
            delete reinterpret_cast<PendingBunsetsuDebertaReorderRequest*>(message.lParam);
        while (PeekMessageW(&message, m_hwndMsg, WM_CONTINUATION_RANKING_DONE, WM_CONTINUATION_RANKING_DONE, PM_REMOVE))
            delete reinterpret_cast<PendingContinuationRanking*>(message.lParam);
        while (PeekMessageW(&message, m_hwndMsg, WM_CONTEXT_PREDICTION_DONE, WM_CONTEXT_PREDICTION_DONE, PM_REMOVE))
            delete reinterpret_cast<PendingContextPrediction*>(message.lParam);
        DestroyWindow(m_hwndMsg);
        m_hwndMsg = nullptr;
    }
    // Intentionally do not UnregisterClass: another CTextService instance
    // may still be alive in the same process.
}

STDMETHODIMP CTextService::EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo** ppEnum)
{
    if (!ppEnum) return E_INVALIDARG;
    *ppEnum = new CEnumDisplayAttributeInfo();
    return *ppEnum ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CTextService::GetDisplayAttributeInfo(REFGUID guidInfo, ITfDisplayAttributeInfo** ppInfo)
{
    if (!ppInfo) return E_INVALIDARG;
    *ppInfo = nullptr;
    if (IsEqualGUID(guidInfo, c_guidDisplayAttributeInput))
    {
        *ppInfo = new CDisplayAttributeInfoInput();
        return *ppInfo ? S_OK : E_OUTOFMEMORY;
    }
    if (IsEqualGUID(guidInfo, c_guidDisplayAttributeBunsetsuFocus))
    {
        *ppInfo = new CDisplayAttributeInfoBunsetsuFocus();
        return *ppInfo ? S_OK : E_OUTOFMEMORY;
    }
    if (IsEqualGUID(guidInfo, c_guidDisplayAttributeBunsetsuFocusMulti))
    {
        *ppInfo = new CDisplayAttributeInfoBunsetsuFocusMulti();
        return *ppInfo ? S_OK : E_OUTOFMEMORY;
    }
    for (size_t i = 0; i < c_bunsetsuSlotCount; ++i)
    {
        if (IsEqualGUID(guidInfo, c_guidDisplayAttributeBunsetsuSlots[i]))
        {
            *ppInfo = new CDisplayAttributeInfoBunsetsuSlot(i);
            return *ppInfo ? S_OK : E_OUTOFMEMORY;
        }
    }
    return E_INVALIDARG;
}

// wParam in TSF OnKey* is a virtual-key code. VK 'A'-'Z' map to 0x41-0x5A.
static bool IsAlphaKey(WPARAM wParam)
{
    return (wParam >= 'A' && wParam <= 'Z');
}

// 「これは閉じ括弧か」判定。caret 直後なら手前の挿入位置を保持する。
// BracketPairCaretBackShift の閉じ側と対応させる。
static bool IsCloseBracketChar(wchar_t c)
{
    switch (c)
    {
    case L'」':
    case L'』':
    case L'）':
    case L'〕':
    case L'】':
    case L'］':
    case L'｝':
    case L'〉':
    case L'》':
    case L'〙':
    case L'〛':
    case L')':
    case L']':
    case L'}':
    case L'>':
    case L'”':
    case L'’':
        return true;
    default:
        return false;
    }
}

// 括弧ペアを閉じ括弧の直前で確定するためのキャレット後退幅を返す。
// text が「開き括弧 + 閉じ括弧」だけの 2 文字なら 1、そうでなければ 0。
// 「」『』（）〔〕【】［］《》〈〉〘〙〚〛など CJK 系括弧に加え、
// ASCII の () [] {} <> と各種引用符も面倒見る (全部 BMP 1 wchar_t)。
static size_t BracketPairCaretBackShift(const std::wstring& text)
{
    if (text.size() != 2) return 0;
    wchar_t o = text[0], c = text[1];
    switch (o)
    {
    case L'「': return (c == L'」') ? 1 : 0; // U+300C / U+300D
    case L'『': return (c == L'』') ? 1 : 0; // U+300E / U+300F
    case L'（': return (c == L'）') ? 1 : 0; // U+FF08 / U+FF09
    case L'〔': return (c == L'〕') ? 1 : 0; // U+3014 / U+3015
    case L'【': return (c == L'】') ? 1 : 0; // U+3010 / U+3011
    case L'［': return (c == L'］') ? 1 : 0; // U+FF3B / U+FF3D
    case L'｛': return (c == L'｝') ? 1 : 0; // U+FF5B / U+FF5D
    case L'〈': return (c == L'〉') ? 1 : 0; // U+3008 / U+3009
    case L'《': return (c == L'》') ? 1 : 0; // U+300A / U+300B
    case L'〘': return (c == L'〙') ? 1 : 0; // U+3018 / U+3019
    case L'〚': return (c == L'〛') ? 1 : 0; // U+301A / U+301B
    case L'(': return (c == L')') ? 1 : 0;
    case L'[': return (c == L']') ? 1 : 0;
    case L'{': return (c == L'}') ? 1 : 0;
    case L'<': return (c == L'>') ? 1 : 0;
    case L'"': return (c == L'"') ? 1 : 0;
    case L'\'': return (c == L'\'') ? 1 : 0;
    case L'“': return (c == L'”') ? 1 : 0; // U+201C / U+201D
    case L'‘': return (c == L'’') ? 1 : 0; // U+2018 / U+2019
    default: return 0;
    }
}

// OEM-* virtual keys that produce printable ASCII punctuation on the
// standard JIS / US layouts. We claim them while the IME is on so we can
// route the resolved character through the kana table (",", "." → "、", "。").
static bool IsSymbolKey(WPARAM wParam)
{
    if (wParam >= VK_OEM_1 && wParam <= VK_OEM_3) return true; // 0xBA-0xC0
    if (wParam >= VK_OEM_4 && wParam <= VK_OEM_8) return true; // 0xDB-0xDF
    if (wParam == VK_OEM_PLUS || wParam == VK_OEM_COMMA
        || wParam == VK_OEM_MINUS || wParam == VK_OEM_PERIOD)
        return true;
    // Number row when held with Shift produces ! @ # $ % ^ & * ( ) on a
    // US/JP layout — let the IME claim those so we can render them as
    // 全角「！」「＠」… in the composition. Unshifted digits stay with
    // the host (regular numeric input).
    if (wParam >= '0' && wParam <= '9' && (GetKeyState(VK_SHIFT) < 0)) return true;
    return false;
}

// Resolves a (vk + scan code + modifier state) tuple to the literal char the
// keyboard layout would produce. Used so we can map " ?" / "<" / etc. through
// the same kana table without hard-coding shift behavior.
static wchar_t ResolveSymbolChar(WPARAM wParam, LPARAM lParam)
{
    BYTE keyState[256] = {};
    GetKeyboardState(keyState);
    UINT scanCode = (lParam >> 16) & 0xFF;
    wchar_t buf[8] = {};
    // flags=2 (Win10+): "don't change kernel keyboard state" — leaves dead-key
    // sequences alone so a stray accent doesn't get consumed by our peek.
    int n = ToUnicode(static_cast<UINT>(wParam), scanCode, keyState, buf, 8, 2);
    return (n > 0) ? buf[0] : L'\0';
}

bool CTextService::CanSplitWholeReading() const
{
    return !InBunsetsuMode() && m_compositionConverted && m_lastReading.size() >= 2 &&
        m_pCandWnd && m_pCandWnd->IsVisible() && GetKeyState(VK_SHIFT) < 0;
}

// Half/Full-width key handling (VK_KANJI / VK_OEM_AUTO / VK_OEM_ENLW) was
// removed: intercepting those keys destabilized the whole shell — explorer.exe
// and even DebugView went unresponsive, likely because eating the OS-level
// mode-switch VKs broke some downstream listener / re-entered our OnChange.
// IME on/off can be done via LangBar click later; the key-flip route needs
// the proper PreserveKey / Tip-aware approach instead of brute-force eating.
// Eaten keys while the IME is on:
//  - alpha keys (romaji input)
//  - OEM symbol keys (punctuation, will become 「、」「。」 etc.)
//  - Backspace while a romaji buffer exists to walk back through
//  - Enter / Escape / Space while a composition is live
//  - Up / Down / 1-9 while the candidate window is up
bool CTextService::ShouldEat(WPARAM wParam) const
{
    // カタカナひらがなローマ字 key on JP keyboards. The physical key emits
    // different virtual codes depending on shift state — VK_DBE_HIRAGANA
    // (0xF2) for the unshifted form (and for Ctrl+), VK_DBE_KATAKANA
    // (0xF1) for Shift+. (VK_KANA = 0x15 is left in as a defensive catch
    // for layouts that report it instead.) These are mode-switch keys we
    // want even when the IME is off, since one of their jobs is to turn
    // the IME on.
    if (wParam == 0xF2 /* VK_DBE_HIRAGANA */ ||
        wParam == 0xF1 /* VK_DBE_KATAKANA */ ||
        wParam == VK_KANA)
        return true;
    if (!m_isImeOn) return false;
    // Ctrl+Shift+F5 fallback claim. Preserved-key registration should
    // already have TSF routing this to OnPreservedKey, but observationally
    // that path fails in some hosts (browsers with their own key hooks,
    // certain Windows layouts) and the log never fires. Claiming it via
    // ShouldEat + OnKeyDown gives a second chance — whichever fires first
    // is fine, the misconversion logger is idempotent per tap.
    if (wParam == VK_F5
        && (GetKeyState(VK_CONTROL) < 0)
        && (GetKeyState(VK_SHIFT) < 0))
        return true;
    // Multi-bunsetsu jump: Ctrl+1..9 jumps directly to bunsetsu #1..#9 while
    // Phase B conversion is active. Claiming all 1..9 (even when the digit
    // exceeds m_bunsetsuList.size()) prevents accidental host tab switches.
    if (InBunsetsuMode() && m_bunsetsuList.size() >= 2
        && m_pCandWnd && m_pCandWnd->IsVisible()
        && (GetKeyState(VK_CONTROL) < 0)
        && (GetKeyState(VK_MENU) >= 0)
        && (GetKeyState(VK_SHIFT) >= 0)
        && wParam >= '1' && wParam <= '9')
        return true;

    // Ctrl-modified keys are host shortcuts (Ctrl+X / C / V / A / Z / S /
    // arrow / etc) and belong to the application, not the IME. Without
    // this passthrough, IsAlphaKey would eat Ctrl+V and silently drop
    // the paste instead of letting Notepad / VS Code / browsers handle
    // it. Romaji input never uses the Ctrl chord, so giving up the whole
    // class is safe. Composition-in-progress is no exception: a Ctrl+V
    // mid-composition still goes to the app, which then either pastes
    // around the composition or replaces it — we let the host decide.
    if (GetKeyState(VK_CONTROL) < 0) return false;
    // 全角英数 mode: every printable key is committed directly as its
    // full-width form (ＩＭＥ / １２３ / ！＠＃ / 全角スペース), with no
    // composition or conversion. Shift/CapsLock therefore produce full-width
    // uppercase letters. Claim alpha, digits (shifted OR not), OEM symbols
    // and Space here so OnKeyDown's FullAlnum branch can resolve them; other
    // keys (Enter, Backspace, arrows) fall through to the host.
    if (m_imeMode == ImeMode::FullAlnum)
    {
        if (IsAlphaKey(wParam)) return true;
        if (wParam >= '0' && wParam <= '9') return true;
        if (IsSymbolKey(wParam)) return true;
        if (wParam == VK_SPACE) return true;
    }
    if (IsAlphaKey(wParam)) return true;
    if (IsSymbolKey(wParam)) return true;
    // Digit keys during an active composition stay in the buffer so
    // mixed input like「dai1kai」→「だい1かい」→ Space → 第1回 works.
    // In the full-width kana modes we ALSO claim a fresh (empty-buffer)
    // digit so it opens a composition as a full-width digit that Space can
    // convert to ①/一/Ⅰ (candidates keyed on "1" in the symbol dict).
    // Half-width / Off modes still pass a bare digit through to the app so
    // plain number typing in a document isn't intercepted. (Shift+digit is
    // number-row punctuation, already claimed by IsSymbolKey above, so only
    // unshifted digits reach here.) Candidate-window digit-select handling
    // (1-9 picks a candidate) lives further down.
    if (wParam >= '0' && wParam <= '9')
    {
        if (!m_romajiBuffer.empty()) return true;
        if (m_imeMode == ImeMode::Hiragana || m_imeMode == ImeMode::FullKatakana) return true;
    }
    if (wParam == VK_BACK && !m_romajiBuffer.empty()) return true;
    // Post-commit backspace watch: with no live composition and no romaji
    // buffer, VK_BACK normally falls through to the host. When the watch is
    // armed we claim it so OnKeyDown can verify the tail char, perform the
    // delete ourselves, and — once the whole commit has been erased — log
    // the same misconversion block Ctrl+F5 writes.
    if (wParam == VK_BACK && !m_pComposition && m_romajiBuffer.empty()
        && !m_backspaceWatchBuffer.empty())
        return true;
    if ((wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == VK_SPACE)
        && (m_pComposition ||
            (m_deferredRomajiStart && !m_romajiBuffer.empty() &&
             !romaji::Convert(m_romajiBuffer).hira.empty())))
        return true;
    if (m_pCandWnd && m_pCandWnd->IsVisible())
    {
        if (wParam == VK_UP || wParam == VK_DOWN) return true;
        if (wParam == VK_TAB) return true;
        if (wParam == VK_NEXT || wParam == VK_PRIOR) return true;
        if (wParam >= '1' && wParam <= '9') return true;
        if ((wParam == VK_LEFT || wParam == VK_RIGHT) &&
            (InBunsetsuMode() || CanSplitWholeReading()))
            return true;
        // Shift+Delete: opt-out the highlighted candidate (blacklist).
        if (wParam == VK_DELETE && (GetKeyState(VK_SHIFT) < 0)) return true;
    }
    if (m_pComposition && wParam >= VK_F6 && wParam <= VK_F10) return true;
    // F5: Unicode-codepoint input. Two modes depending on composition state:
    //   - Composition live: buffer treated as 4-6 hex digits (BMP scalar
    //     for 4 digits, surrogate-pair-encoded supplementary plane scalar
    //     for 5-6 digits) → replaced with the resulting character.
    //     Combining marks: 「３０９９」+ F5 → U+3099 (dakuten),
    //     「３０９Ａ」+ F5 → U+309A (handakuten). Emoji: 「1F600」+ F5 → 😀.
    //   - Composition idle: reverse-lookup — open a fresh composition
    //     showing the hex codepoint of the LAST committed character,
    //     so pressing F5 after committing「任」opens a "4EFB" composition
    //     the user can Enter to keep or Escape to drop. Pressing F5 on
    //     that composition round-trips back to「任」via the normal path.
    // We claim the key whenever the IME could react (composition or a
    // remembered last commit) so hosts don't steal it mid-input.
    if (wParam == VK_F5 && (m_pComposition || !m_lastCommittedText.empty())) return true;
    // F4 repeat-paste: with no composition open, re-insert the previous
    // commit (symbol/emoji spam: ‼️‼️‼️…). Only claimed while there IS a
    // previous commit, so a fresh session leaves F4 to the host app.
    if (wParam == VK_F4 && !m_pComposition && !m_lastCommittedText.empty()
        && GetKeyState(VK_MENU) >= 0)
        return true; // Alt+F4 stays the host's
    // 変換 / 無変換 keys (Japanese keyboards). 変換 acts as a convert
    // trigger / re-convert; 無変換 cycles the composition's kana form.
    // Outside a live composition 変換 still applies when the host has a
    // selection (re-convert path) — we let the OnKeyDown handler decide,
    // here we just claim the key so TSF doesn't pass it to the host.
    if (wParam == VK_CONVERT || wParam == VK_NONCONVERT) return true;
    return false;
}

bool CTextService::CanAcceptInput(ITfContext* context) const
{
    if (!context) return false;
    TF_STATUS status = {};
    if (FAILED(context->GetStatus(&status)) || (status.dwDynamicFlags & TS_SD_READONLY))
        return false;

    auto disabled = [](IUnknown* owner) {
        if (!owner) return false;
        ITfCompartmentMgr* manager = nullptr;
        if (FAILED(owner->QueryInterface(IID_ITfCompartmentMgr,
                                        reinterpret_cast<void**>(&manager))) || !manager)
            return false;
        bool blocked = false;
        for (const GUID* guid : {&GUID_COMPARTMENT_KEYBOARD_DISABLED, &GUID_COMPARTMENT_EMPTYCONTEXT})
        {
            ITfCompartment* compartment = nullptr;
            if (SUCCEEDED(manager->GetCompartment(*guid, &compartment)) && compartment)
            {
                VARIANT value;
                VariantInit(&value);
                if (SUCCEEDED(compartment->GetValue(&value)) &&
                    value.vt == VT_I4 && value.lVal != 0)
                    blocked = true;
                VariantClear(&value);
                compartment->Release();
            }
        }
        manager->Release();
        return blocked;
    };
    // Chromium uses context compartments; some TSF hosts use thread compartments.
    // Checking only IME open/close would swallow shortcuts outside an editor.
    return !disabled(context) && !disabled(m_pThreadMgr);
}

void CTextService::DiscardUnattachedInput()
{
    ClearPendingRomaji();
    if (!m_pComposition) m_romajiBuffer.clear();
}

void CTextService::FlushDeferredCompositionStart()
{
    if (!m_deferredRomajiStart || !m_deferredRomajiContext || m_romajiBuffer.empty() || m_pComposition)
        return;
    const auto pending = romaji::Convert(m_romajiBuffer);
    if (pending.hira.empty())
        return;

    ITfContext* ctx = m_deferredRomajiContext;
    ctx->AddRef();
    ClearDeferredRomajiStart();

    std::wstring display = DisplayForMode(m_romajiBuffer, m_imeMode);
    if (!display.empty())
    {
        ScanDocumentVocab(ctx);
        TryCaptureClosingBracket(ctx);
        RequestEditSession(ctx, EditAction::StartAndUpdate, display);
        UpdatePrediction(ctx);
    }
    ctx->Release();
}

STDMETHODIMP CTextService::OnSetFocus(BOOL fForeground)
{
    if (!fForeground)
    {
        if (m_pBadgeWnd) m_pBadgeWnd->Hide();
        DiscardUnattachedInput();
        TrackPredictionContext(nullptr);
    }
    return S_OK;
}

STDMETHODIMP CTextService::OnTestKeyDown(ITfContext* pic, WPARAM wParam, LPARAM /*lParam*/, BOOL* pfEaten)
{
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;
    if (!CanAcceptInput(pic))
    {
        DiscardUnattachedInput();
        return S_OK;
    }
    const bool deferredHasKana =
        m_deferredRomajiStart && !m_romajiBuffer.empty() &&
        !romaji::Convert(m_romajiBuffer).hira.empty();
    if ((m_pendingRomajiRange || (m_deferredRomajiStart && !deferredHasKana)) &&
        (GetKeyState(VK_CONTROL) < 0 || wParam == VK_RETURN || wParam == VK_ESCAPE ||
         wParam == VK_BACK || wParam == VK_DELETE || wParam == VK_LEFT ||
         wParam == VK_RIGHT || wParam == VK_UP || wParam == VK_DOWN ||
         wParam == VK_HOME || wParam == VK_END || wParam == VK_TAB))
    {
        // Host navigation/editing must not resume a consonant at its old caret.
        ClearPendingRomaji();
        m_romajiBuffer.clear();
    }
    *pfEaten = ShouldEat(wParam) ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyDown(ITfContext* pic, WPARAM wParam, LPARAM lParam, BOOL* pfEaten)
{
    ++m_continuationSeq;
    ++m_debertaSeq;
    ++m_bunsetsuDebertaSeq;
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;
    if (!CanAcceptInput(pic))
    {
        DiscardUnattachedInput();
        return S_OK;
    }
    TrackPredictionContext(pic);

    if (m_deferredRomajiStart && m_deferredRomajiContext != pic)
    {
        ClearDeferredRomajiStart();
        m_romajiBuffer.clear();
    }
    // If a deferred kana composition start (scheduled via PostMessage after an
    // implicit commit) has not flushed yet and a non-alpha key arrives first
    // (e.g. fast Space/Enter/Backspace right after a vowel), open the
    // composition synchronously now so the key operates on it cleanly.
    if (m_deferredRomajiStart && !IsAlphaKey(wParam) &&
        !m_romajiBuffer.empty() && !romaji::Convert(m_romajiBuffer).hira.empty())
    {
        FlushDeferredCompositionStart();
    }

    if (m_pendingRomajiRange)
    {
        ITfContext* pendingContext = nullptr;
        const HRESULT hr = m_pendingRomajiRange->GetContext(&pendingContext);
        const bool sameContext = SUCCEEDED(hr) && pendingContext == pic;
        if (pendingContext) pendingContext->Release();
        if (!sameContext)
        {
            ClearPendingRomaji();
            m_romajiBuffer.clear();
        }
    }

    // カタカナひらがなローマ字 key. The physical key reports:
    //   - VK_DBE_HIRAGANA (0xF2) when pressed alone or with Ctrl
    //   - VK_DBE_KATAKANA (0xF1) when pressed with Shift
    // (VK_KANA = 0x15 is a fallback for layouts that report it.)
    // MS-IME-compatible behavior:
    //   - VK_DBE_HIRAGANA without Ctrl → ひらがな mode (and IME on)
    //   - VK_DBE_HIRAGANA with Ctrl    → IME off (romaji passthrough)
    //   - VK_DBE_KATAKANA              → 全角カタカナ mode (and IME on)
    // We treat VK_KANA the same as VK_DBE_HIRAGANA.
    if (wParam == 0xF2 /* VK_DBE_HIRAGANA */ || wParam == VK_KANA)
    {
        bool ctrl = (GetKeyState(VK_CONTROL) < 0);
        if (ctrl)
        {
            if (m_isImeOn) SetImeOpenClose(FALSE);
        }
        else
        {
            SetImeMode(ImeMode::Hiragana);
            if (!m_isImeOn) SetImeOpenClose(TRUE);
        }
        *pfEaten = TRUE;
        return S_OK;
    }
    if (wParam == 0xF1 /* VK_DBE_KATAKANA */)
    {
        SetImeMode(ImeMode::FullKatakana);
        if (!m_isImeOn) SetImeOpenClose(TRUE);
        *pfEaten = TRUE;
        return S_OK;
    }

    // Mode-switch key handling intentionally absent — see ShouldEat() comment.
    if (!m_isImeOn) return S_OK;

    // Ctrl+Shift+F5 fallback: preserved-key delivery is preferred but
    // observationally unreliable in some hosts. When ShouldEat claimed
    // this combo (matching predicate above), route it into the same
    // logger. AppendDebugLine breadcrumb makes it clear WHICH path
    // fired — preserved key vs OnKeyDown — for future diagnosis.
    if (wParam == VK_F5
        && (GetKeyState(VK_CONTROL) < 0)
        && (GetKeyState(VK_SHIFT) < 0))
    {
        AppendDebugLine(L"[GenerativeIME] Ctrl+Shift+F5 hit via OnKeyDown fallback");
        // OnPreservedKey と同じ分岐: 候補窓可視 → bad_candidates.log、
        // 非可視 → misconversions.log (従来通り)。
        if (m_pCandWnd && m_pCandWnd->IsVisible())
            LogBadCandidateAttempt();
        else
            LogMisconversionAttempt();
        *pfEaten = TRUE;
        return S_OK;
    }

    // Multi-bunsetsu direct jump: Ctrl+1..9 moves focus straight to clause 1..9.
    if (InBunsetsuMode() && m_bunsetsuList.size() >= 2
        && m_pCandWnd && m_pCandWnd->IsVisible()
        && (GetKeyState(VK_CONTROL) < 0)
        && (GetKeyState(VK_MENU) >= 0)
        && (GetKeyState(VK_SHIFT) >= 0)
        && wParam >= '1' && wParam <= '9')
    {
        const size_t target = static_cast<size_t>(wParam - '1');
        if (target < m_bunsetsuList.size() && target != m_focusedBunsetsu)
        {
            SyncFocusedBunsetsuSelection();
            m_focusedBunsetsu = target;
            wchar_t logbuf[160];
            swprintf_s(logbuf,
                       L"[GenerativeIME] Phase B (Ctrl+%zu): focus -> %zu (reading=%s)\n",
                       target + 1,
                       m_focusedBunsetsu,
                       m_bunsetsuList[m_focusedBunsetsu].reading.c_str());
            OutputDebugStringW(logbuf);
            RepaintBunsetsu(pic);
        }
        *pfEaten = TRUE;
        return S_OK;
    }

    // Ctrl-modified keys are host shortcuts (Ctrl+X / C / V / A / Z / S /
    // …) and never produce IME input. ShouldEat already returns false for
    // them so OnTestKeyDown signals "don't eat" to TSF — but OnKeyDown
    // still gets the call, and falling through to IsAlphaKey would push
    // the letter into m_romajiBuffer (a Ctrl+V would type "v" into the
    // composition while the host pastes around it). Bail out before any
    // input branch runs.
    if (GetKeyState(VK_CONTROL) < 0)
    {
        *pfEaten = FALSE;
        return S_OK;
    }

    // 全角英数 mode: resolve the key to the character the layout would emit
    // (ToUnicode honors both Shift and CapsLock, so Shift+I → 'I' → 'Ｉ'),
    // widen it, and drop it straight into the document with no composition.
    // This matches MS-IME's 全角英数 behavior: each keystroke commits a
    // full-width character immediately, and uppercase letters are typeable.
    if (m_imeMode == ImeMode::FullAlnum && !m_pComposition)
    {
        wchar_t ch = ResolveSymbolChar(wParam, lParam);
        if (ch >= 0x20 && ch <= 0x7E) // printable ASCII incl. space (→ 全角)
        {
            std::wstring full = ToFullWidthAscii(std::wstring(1, ch));
            if (pic) RequestEditSession(pic, EditAction::InsertDirect, full);
            AppendCommittedText(full, /*watchable=*/false);
            *pfEaten = TRUE;
            return S_OK;
        }
        // Non-printable keys (Enter, Backspace, arrows) fall through to the
        // host — they were never claimed by ShouldEat in this mode.
    }

    if (IsAlphaKey(wParam))
    {
        // If a candidate was already chosen (m_compositionConverted), close it
        // out first so this alpha key starts a NEW composition rather than
        // mutating m_romajiBuffer underneath the kanji.
        //
        // `committed` tracks whether the auto-commit actually fired. When it did,
        // the composition just ended (or is about to end via async EndCommit),
        // and the FOLLOWING RequestEditSession MUST be StartAndUpdate —
        // trusting `m_pComposition == nullptr` alone is unsafe because some
        // hosts defer our sync EndCommit to the async fallback path, so
        // m_pComposition can still be non-null when we reach the branch below.
        // Without this, the 2nd bunsetsu's first romaji pair landed as raw
        // ASCII ("k a") because we did Update on the stale 私 composition
        // instead of starting a fresh one.
        bool committed = CommitConvertedIfAny(pic);
        // Shift detection: GetKeyState alone is unreliable in the TSF
        // keystroke-sink context — the calling thread's cached key state
        // isn't always updated by the time OnKeyDown fires, so a physical
        // Shift+alpha in 全角ひらがな mode came through lowercase ("ime" →
        // 「いめ」). GetAsyncKeyState reads the live physical key state and
        // fills that gap; either signal counts as Shift held.
        bool shift = (GetKeyState(VK_SHIFT) < 0) || (GetAsyncKeyState(VK_SHIFT) < 0);
        wchar_t ch;
        if (!shift)
        {
            ch = static_cast<wchar_t>(wParam - 'A' + 'a'); // canonical lowercase romaji
        }
        else if (m_imeMode == ImeMode::Hiragana)
        {
            // 全角ひらがな mode: Shift+alpha injects a full-width UPPERCASE
            // letter ('A'-'Z' → 'Ａ'-'Ｚ') straight into the composition, so
            // typing Shift+I,M,E shows 「ＩＭＥ」. It stays un-converted (the
            // new full-width branch in romaji::Convert passes it through), so
            // the user can commit it as-is or open the candidate window to
            // swap to half-width before committing.
            ch = static_cast<wchar_t>(wParam + 0xFEE0);
        }
        else
        {
            // Other modes keep the historical half-width uppercase behavior
            // that feeds SKK direct entries like「Gすぽっと /Gスポット/」.
            ch = static_cast<wchar_t>(wParam); // 'A'-'Z' verbatim
        }
        m_romajiBuffer.push_back(ch);
        m_compositionConverted = FALSE;
        if (m_pCandWnd) m_pCandWnd->Hide();
        std::wstring display = DisplayForMode(m_romajiBuffer, m_imeMode);
        const bool resumeDeferred = m_deferredRomajiStart;
        if ((committed || resumeDeferred) &&
            (m_imeMode == ImeMode::Hiragana || m_imeMode == ImeMode::FullKatakana ||
             m_imeMode == ImeMode::HalfKatakana))
        {
            const auto pending = romaji::Convert(m_romajiBuffer);
            if (pending.hira.empty() && !pending.remaining.empty())
            {
                // Starting a raw consonant immediately after EndComposition
                // lets Zed finalize it before the vowel; committed text cannot
                // reliably be read back through that host's text store.
                if (!resumeDeferred)
                {
                    m_deferredRomajiStart = true;
                    m_deferredRomajiContext = pic;
                    if (pic) pic->AddRef();
                }
                OutputDebugStringW(L"[GenerativeIME] Deferred composition start until romaji produces kana\n");
                *pfEaten = TRUE;
                return S_OK;
            }
            if (committed && !pending.hira.empty() && pic && m_hwndMsg)
            {
                // Even when the first key after an implicit commit is a vowel
                // (e.g. 「田中」+ 'a' → 「あ」), starting a new composition in
                // the same OnKeyDown right after EndComposition causes hosts
                // like Zed (GPUI) to immediately terminate/commit that first
                // kana. Deferring StartAndUpdate to the next message-pump turn
                // lets EndComposition settle first without dropping the kana.
                ClearDeferredRomajiStart();
                m_deferredRomajiStart = true;
                m_deferredRomajiContext = pic;
                pic->AddRef();
                PostMessageW(m_hwndMsg, WM_DEFERRED_START_COMPOSITION, 0, 0);
                OutputDebugStringW(L"[GenerativeIME] Deferred post-commit kana composition start to next tick\n");
                *pfEaten = TRUE;
                return S_OK;
            }
        }
        if (resumeDeferred) ClearDeferredRomajiStart();
        if (pic)
        {
            bool fresh = committed || resumeDeferred || (m_pComposition == nullptr);
            EditAction action = fresh ? EditAction::StartAndUpdate : EditAction::Update;
            // Harvest the surrounding document text BEFORE the composition
            // opens, so the slice reflects committed content only.
            if (fresh)
            {
                ScanDocumentVocab(pic);
                // caret 直後が「」等なら、その手前の挿入位置を保持する。
                TryCaptureClosingBracket(pic);
            }
            RequestEditSession(pic, action, display);
            UpdatePrediction(pic);
        }
        *pfEaten = TRUE;
    }
    else if (wParam >= '0' && wParam <= '9'
        && GetKeyState(VK_SHIFT) >= 0
        && (!m_romajiBuffer.empty()
            || m_imeMode == ImeMode::Hiragana
            || m_imeMode == ImeMode::FullKatakana)
        && (wParam == '0' || (m_predictionActive && !m_compositionConverted) ||
            !m_pCandWnd || !m_pCandWnd->IsVisible()))
    {
        // UNSHIFTED digit inside an active composition (ShouldEat gate
        // above matches the same condition). Pushed as its literal ASCII
        // char so the romaji buffer looks like "dai1kai", which Convert()
        // then folds into「だい1かい」via its digit-passthrough branch.
        // Space afterwards runs the whole composition through the
        // SKK/MeCab conversion stack as usual. Shift+digit must NOT land
        // here — it's number-row punctuation (! " # …) and belongs to the
        // IsSymbolKey branch below; without the shift check, the second
        // key of「!!」was swallowed as「1」(「！１」bug).
        //
        // While typing, a prediction popup still allows digits in the reading.
        // Once a prediction is adopted, its visible rows use the same 1-9
        // shortcuts as conversion candidates in the candidate-pick branch below.
        // '0' has no pick row, so it stays buffer input either way.
        bool committed = CommitConvertedIfAny(pic);
        m_romajiBuffer.push_back(static_cast<wchar_t>(wParam));
        m_compositionConverted = FALSE;
        if (m_pCandWnd) m_pCandWnd->Hide();
        std::wstring display = DisplayForMode(m_romajiBuffer, m_imeMode);
        if (pic)
        {
            bool fresh = committed || (m_pComposition == nullptr);
            EditAction action = fresh ? EditAction::StartAndUpdate : EditAction::Update;
            if (fresh) TryCaptureClosingBracket(pic);
            RequestEditSession(pic, action, display);
            UpdatePrediction(pic);
        }
        *pfEaten = TRUE;
    }
    else if (IsSymbolKey(wParam))
    {
        wchar_t ch = ResolveSymbolChar(wParam, lParam);
        if (ch != L'\0' && ch >= 0x20 && ch < 0x7F)
        {
            // Same as alpha path: commit the previously chosen kanji first
            // so the symbol doesn't overwrite it via BuildCompositionDisplay.
            bool committed = CommitConvertedIfAny(pic);
            m_romajiBuffer.push_back(ch);
            m_compositionConverted = FALSE;
            if (m_pCandWnd) m_pCandWnd->Hide();
            std::wstring display = DisplayForMode(m_romajiBuffer, m_imeMode);
            if (pic)
            {
                bool fresh = committed || (m_pComposition == nullptr);
                EditAction action = fresh ? EditAction::StartAndUpdate : EditAction::Update;
                if (fresh) TryCaptureClosingBracket(pic);
                RequestEditSession(pic, action, display);
                UpdatePrediction(pic);
            }
            // Auto-commit on terminal punctuation removed: shortcut typing
            // was overriding user intent — a full-width 「？」 should stay
            // in the composition so the user can pick その他の候補 (？/?)
            // or back it out before Enter confirms. The candidate window
            // for full/half-width swapping is opened by Space via
            // TryConvertAsync's PunctPairs fast path, not here.
        }
        *pfEaten = TRUE;
    }
    else if (wParam == VK_BACK && !m_romajiBuffer.empty())
    {
        // Backspace-one-kana. When the buffer is fully resolved to kana
        // ("aka" → "あか"), dropping just the last romaji char would leave
        // "あk" on screen — the user sees the previous kana visibly split
        // in half. Instead, when Convert has no unresolved tail, walk the
        // buffer back by the length of the last kana-producing chunk so
        // "あか" → "あ" (buffer "aka" → "a") in one press. When there IS
        // an unresolved tail ("aky" → "あky"), pop_back is still correct:
        // the user is fixing a typo mid-romaji and expects the single
        // trailing letter to disappear.
        auto rConv = romaji::Convert(m_romajiBuffer);
        size_t drop = 1;
        if (rConv.remaining.empty())
        {
            size_t step = romaji::LastKanaLen(m_romajiBuffer);
            if (step > 0 && step <= m_romajiBuffer.size()) drop = step;
        }
        m_romajiBuffer.erase(m_romajiBuffer.size() - drop);
        m_compositionConverted = FALSE;
        // A new whole-reading list cannot be indexed into the previous clauses.
        LeaveBunsetsuMode();
        if (m_pCandWnd) m_pCandWnd->Hide();
        std::wstring display = DisplayForMode(m_romajiBuffer, m_imeMode);
        if (pic)
        {
            EditAction action = m_romajiBuffer.empty() ? EditAction::EndCancel : EditAction::Update;
            RequestEditSession(pic, action, display);
            // Empty buffer just cancelled the composition; UpdatePrediction
            // then only clears the prediction state (prefix too short).
            UpdatePrediction(pic);
        }
        *pfEaten = TRUE;
    }
    else if (wParam == VK_BACK && !m_pComposition && m_romajiBuffer.empty()
        && !m_backspaceWatchBuffer.empty())
    {
        // Post-commit backspace watch (armed by AppendCommittedText). If the
        // char to the left of the caret matches the tail of the committed
        // run, we delete it ourselves and pop the watch buffer. When the
        // buffer drains empty the entire commit has been backspaced away —
        // treat that as "user rejected the conversion" and append the same
        // block Ctrl+F5 writes to misconversions.log, then trim the deleted
        // run out of m_recentContext so the LLM prompt for the NEXT
        // composition doesn't include phantom text.
        wchar_t expected = m_backspaceWatchBuffer.back();
        bool consumed = TryConsumeCommittedTailChar(pic, expected);
        if (!consumed)
        {
            // Verification failed — caret was moved or the doc was edited
            // between commit and now. Drop the watch and hand the key back
            // to the host so it can delete whatever is actually there.
            m_backspaceWatchBuffer.clear();
            *pfEaten = FALSE;
            return S_OK;
        }
        m_backspaceWatchBuffer.pop_back();
        *pfEaten = TRUE;
        if (m_backspaceWatchBuffer.empty())
        {
            // LogMisconversionAttempt reads m_recentContext WITH the deleted
            // run still present at its tail — that's the useful state for
            // the log analyzer (shows what the user was doing at the moment
            // of confusion). Only trim after the write.
            LogMisconversionAttempt();
            size_t n = m_lastCommittedText.length();
            if (m_recentContext.size() >= n)
                m_recentContext.erase(m_recentContext.size() - n);
            else
                m_recentContext.clear();
            AppendDebugLine(L"[GenerativeIME] backspace erased commit -> logged misconversion");
        }
    }
    else if (wParam == VK_RETURN && m_pComposition)
    {
        if (InBunsetsuMode())
        {
            // Sync the focused bunsetsu's pick from whatever the candidate
            // window is showing, then commit the joined-selected text.
            SyncFocusedBunsetsuSelection();
            std::wstring text = bunsetsu::JoinSelected(m_bunsetsuList);
            std::wstring joinedReading;
            std::vector<std::wstring> clauseReadings;
            // Per-bunsetsu learning: each (reading, chosen kanji) pair gets
            // recorded independently so future SKK/MeCab lookups of that
            // same reading promote what the user picked this time. Since
            // 2026-09-04 the record is deviation-only — b.selected == 0
            // means the user passively accepted the default, which can be
            // a DeBERTa rerank result the user never explicitly chose;
            // recording those creates short-reading noise (まし→マシ etc.)
            // that then gets pinned by the fav guard.
            if (m_pLearning)
            {
                AppContext ctx = AppContext::Capture();
                for (const auto& b : m_bunsetsuList)
                {
                    if (b.reading.empty() || b.candidates.empty()) continue;
                    if (b.selected >= b.candidates.size()) continue;
                    if (b.selected == 0) { joinedReading += b.reading; clauseReadings.push_back(b.reading); continue; }
                    m_pLearning->Record(b.reading, b.candidates[b.selected], ctx);
                    joinedReading += b.reading;
                    clauseReadings.push_back(b.reading);
                }
                // Also seed the whole-phrase learning (see the matching
                // comment in CommitConvertedIfAny's Phase B branch). Next
                // time the same multi-clause reading comes in, the fav
                // fast path in TryConvertAsync hands back the
                // committed sentence directly and Phase B is skipped.
                if (!joinedReading.empty() && !text.empty() && m_bunsetsuList.size() >= 2)
                {
                    m_pLearning->Record(joinedReading, text, ctx);
                }
            }
            AppendCommittedText(text);
            if (!joinedReading.empty()) m_lastCommittedReading = joinedReading;
            m_lastCommittedClauseReadings = std::move(clauseReadings);
            if (pic) RequestEditSession(pic, EditAction::EndCommit, text);
            LeaveBunsetsuMode();
        }
        else if (m_compositionConverted)
        {
            // Range already holds the converted text. Remember the user's choice
            // so the same reading puts that candidate first next time. F6-F10
            // conversions live in m_fkeyConvertedText (the candidate window
            // was hidden when the F-key fired), normal candidate picks live
            // in m_pCandWnd's selection.
            std::wstring picked;
            if (!m_fkeyConvertedText.empty())
                picked = m_fkeyConvertedText;
            else if (m_pCandWnd)
                picked = m_pCandWnd->GetSelected();
            if (!picked.empty())
            {
                if (m_pLearning && !m_lastReading.empty())
                    m_pLearning->Record(m_lastReading, picked, AppContext::Capture());
                AppendCommittedText(picked);
                if (!m_lastReading.empty()) m_lastCommittedReading = m_lastReading;
            }
            size_t caretShift = BracketPairCaretBackShift(picked);
            // Pass picked as the final range text — see the matching commit
            // in CommitConvertedIfAny for why (Chromium contenteditable may
            // not preserve the range's Update'd content across Enter).
            if (pic) RequestEditSession(pic, EditAction::EndCommit, picked, caretShift);
        }
        else
        {
            // No conversion happened: resolve any trailing lone "n" to ん and commit.
            auto r = romaji::Convert(m_romajiBuffer);
            std::wstring finalText = r.hira + romaji::FinalizeTrailingN(r.remaining);
            // Mirror DisplayForMode: in the full-width kana modes commit the
            // form the user actually saw in the composition. Without this a
            // bare digit '1' was displayed as '１' via WidenAsciiDigits but
            // Enter committed the half-width '1' from the buffer (Bug 1).
            // FullKatakana additionally needs the kana widened to katakana.
            if (m_imeMode == ImeMode::FullKatakana)
                finalText = ToFullKatakana(finalText);
            if (m_imeMode == ImeMode::Hiragana || m_imeMode == ImeMode::FullKatakana)
                finalText = WidenAsciiDigits(finalText);
            AppendCommittedText(finalText);
            size_t caretShift = BracketPairCaretBackShift(finalText);
            if (pic) RequestEditSession(pic, EditAction::EndCommit, finalText, caretShift);
        }
        m_romajiBuffer.clear();
        m_compositionConverted = FALSE;
        m_lastReading.clear();
        m_fkeyConvertedText.clear();
        m_nonconvertCycle = 0;
        m_predictionActive = false;
        m_predictionReadings.clear();
        // Defense in depth: only the InBunsetsuMode branch above calls
        // LeaveBunsetsuMode explicitly, but m_bunsetsuList residue leaked
        // into the next composition when a converted-single-candidate or
        // no-conversion Enter path somehow left it populated. Downstream
        // ApplyCandidateSelection's InBunsetsuMode branch then overwrote
        // the new composition with JoinSelected of the OLD clauses (bug:
        // 「使って良い」変換後に「１」変換でコンポジションに「使って良い」が
        // 残る). Idempotent when the list is already empty.
        LeaveBunsetsuMode();
        if (m_pCandWnd) m_pCandWnd->Hide();
        *pfEaten = TRUE;
    }
    else if (wParam == VK_ESCAPE && m_pComposition)
    {
        if (pic) RequestEditSession(pic, EditAction::EndCancel, L"");
        m_romajiBuffer.clear();
        m_compositionConverted = FALSE;
        m_fkeyConvertedText.clear();
        m_nonconvertCycle = 0;
        m_predictionActive = false;
        m_predictionReadings.clear();
        LeaveBunsetsuMode();
        if (m_pCandWnd) m_pCandWnd->Hide();
        *pfEaten = TRUE;
    }
    else if (wParam == VK_SPACE && m_pComposition)
    {
        // When the popup is already up, Space cycles to the next candidate
        // (matches typical IME behavior). Otherwise kick off a fresh
        // conversion. Speculative predictions are the exception: while the
        // popup only shows predictions the user hasn't entered (composition
        // still raw kana), Space means "convert what I typed" — same as if
        // the popup weren't there. Once they HAVE entered the prediction
        // list, Space cycles through it like any candidate list.
        if (m_pCandWnd && m_pCandWnd->IsVisible())
        {
            if (m_predictionActive && !m_compositionConverted)
            {
                m_pCandWnd->Hide();
                if (pic) TryConvertAsync(pic);
            }
            else if (m_predictionActive)
            {
                NavigatePrediction(+1, pic);
            }
            else
            {
                m_pCandWnd->SelectNext();
                { m_conversionEvents.Action(L"candidate_select"); ApplyCandidateSelection(pic); }
            }
        }
        else if (pic)
        {
            TryConvertAsync(pic);
        }
        *pfEaten = TRUE;
    }
    else if (wParam == VK_CONVERT)
    {
        // 変換 key. Three behaviors depending on state:
        //   - Composition + candidate window up → cycle next candidate
        //     (same as Space).
        //   - Composition without candidate window → start conversion
        //     (same as Space).
        //   - No composition + host has a selection → re-convert the
        //     selected text (TryReconvertFromSelection).
        if (m_pComposition)
        {
            if (m_pCandWnd && m_pCandWnd->IsVisible())
            {
                // Same prediction-aware routing as VK_SPACE above.
                if (m_predictionActive && !m_compositionConverted)
                {
                    m_pCandWnd->Hide();
                    if (pic) TryConvertAsync(pic);
                }
                else if (m_predictionActive)
                {
                    NavigatePrediction(+1, pic);
                }
                else
                {
                    m_pCandWnd->SelectNext();
                    { m_conversionEvents.Action(L"candidate_select"); ApplyCandidateSelection(pic); }
                }
            }
            else if (pic)
            {
                TryConvertAsync(pic);
            }
        }
        else if (pic)
        {
            TryReconvertFromSelection(pic);
        }
        *pfEaten = TRUE;
    }
    else if (wParam == VK_NONCONVERT && m_pComposition)
    {
        // 無変換 key. Two modes depending on whether the candidate window
        // is up:
        //   - Window visible (mid-conversion) → cancel back to the bare
        //     hiragana reading. Drops the kanji choice and dismisses the
        //     popup; Enter still commits, learning records the reading
        //     itself as the picked form.
        //   - No window / pre-conversion → cycle the composition's kana
        //     form (ひらがな / 全角カナ / 半角カナ / ローマ字).
        if (InBunsetsuMode())
        {
            // 無変換 as bad-candidate signal: same rejection semantics as
            // Ctrl+Shift+F5. User pressed 無変換 to escape the conversion —
            // whatever the window is showing right now is a bad set. Log
            // BEFORE the revert (below overwrites m_pCandWnd's contents /
            // Phase B state via RepaintBunsetsu) so the log captures the
            // rejected candidates verbatim.
            LogBadCandidateAttempt();

            // Phase B (multi-bunsetsu): revert ONLY the focused clause to its
            // bare reading and keep every other clause intact. The old code
            // called LeaveBunsetsuMode()+Update(m_lastReading), but in Phase B
            // m_lastReading is just the FOCUSED clause's reading (set by
            // RepaintBunsetsu), so that replaced the whole composition with
            // one clause's kana and dropped all the others — the "無変換で
            // 他の文節が消える" bug. Instead, point the focused clause at its
            // reading (insert it as a candidate if absent) and repaint the
            // joined composition so the other clauses survive.
            Bunsetsu& cur = m_bunsetsuList[m_focusedBunsetsu];
            auto it = std::find(cur.candidates.begin(), cur.candidates.end(), cur.reading);
            if (it != cur.candidates.end())
            {
                cur.selected = static_cast<size_t>(std::distance(cur.candidates.begin(), it));
            }
            else
            {
                cur.candidates.insert(cur.candidates.begin(), cur.reading);
                cur.selected = 0;
            }
            RepaintBunsetsu(pic);
        }
        else if (m_pCandWnd && m_pCandWnd->IsVisible() && !m_lastReading.empty())
        {
            // Prediction popup 無変換 = "cycle kana form" (falls through to the
            // else below); skip logging for that path. Only genuine post-Space
            // candidate windows are treated as rejection.
            if (!m_predictionActive) LogBadCandidateAttempt();

            m_pCandWnd->Hide();
            if (pic) RequestEditSession(pic, EditAction::Update, m_lastReading);
            m_compositionConverted = TRUE;
            m_conversionEvents.Action(L"form_change");
            m_fkeyConvertedText = m_lastReading;
            m_nonconvertCycle = 0;
            m_predictionActive = false;
            m_predictionReadings.clear();
        }
        else
        {
            // Dismiss an un-entered prediction popup first — the kana-form
            // cycle changes the composition text out from under it.
            if (m_predictionActive && m_pCandWnd)
            {
                m_pCandWnd->Hide();
                m_predictionActive = false;
                m_predictionReadings.clear();
            }
            CycleNonconvertForm(pic);
        }
        *pfEaten = TRUE;
    }
    else if (wParam == VK_DOWN && m_pCandWnd && m_pCandWnd->IsVisible())
    {
        if (m_predictionActive)
        {
            NavigatePrediction(+1, pic);
        }
        else
        {
            m_pCandWnd->SelectNext();
            if (pic) { m_conversionEvents.Action(L"candidate_select"); ApplyCandidateSelection(pic); }
        }
        *pfEaten = TRUE;
    }
    else if (wParam == VK_UP && m_pCandWnd && m_pCandWnd->IsVisible())
    {
        if (m_predictionActive)
        {
            NavigatePrediction(-1, pic);
        }
        else
        {
            m_pCandWnd->SelectPrev();
            if (pic) { m_conversionEvents.Action(L"candidate_select"); ApplyCandidateSelection(pic); }
        }
        *pfEaten = TRUE;
    }
    else if (wParam == VK_TAB && m_pCandWnd && m_pCandWnd->IsVisible())
    {
        if (m_predictionActive)
        {
            NavigatePrediction(GetKeyState(VK_SHIFT) < 0 ? -1 : +1, pic);
        }
        else if (InBunsetsuMode() && m_bunsetsuList.size() > 1)
        {
            // Phase B: Tab moves bunsetsu focus, not candidate selection.
            // Save the current focus's pick first so re-entering this
            // bunsetsu later restores what the user landed on.
            SyncFocusedBunsetsuSelection();

            size_t n = m_bunsetsuList.size();
            if (GetKeyState(VK_SHIFT) < 0)
                m_focusedBunsetsu = (m_focusedBunsetsu + n - 1) % n;
            else
                m_focusedBunsetsu = (m_focusedBunsetsu + 1) % n;

            wchar_t logbuf[160];
            swprintf_s(logbuf,
                       L"[GenerativeIME] Phase B: focus -> %zu (reading=%s)\n",
                       m_focusedBunsetsu,
                       m_bunsetsuList[m_focusedBunsetsu].reading.c_str());
            OutputDebugStringW(logbuf);
            RepaintBunsetsu(pic);
        }
        else
        {
            // Single-bunsetsu mode: Tab cycles candidate window selection.
            if (GetKeyState(VK_SHIFT) < 0) m_pCandWnd->SelectPrev();
            else m_pCandWnd->SelectNext();
            if (pic) { m_conversionEvents.Action(L"candidate_select"); ApplyCandidateSelection(pic); }
        }
        *pfEaten = TRUE;
    }
    else if ((wParam == VK_LEFT || wParam == VK_RIGHT) && CanSplitWholeReading())
    {
        // Shift+←/→ pressed while showing a whole-reading single candidate
        // (SKK direct hit for「パーキンソン病」/「アルツハイマー病」/loan
        // words / etc.) - auto-enter Phase B by splitting the reading into
        // two bunsetsu at (len-1, 1). ResizeFocusedBunsetsu then handles
        // any further shrink/grow the user requests. Without this, whole-
        // reading matches short-circuited past bunsetsu mode and Shift+
        // ←/→ silently no-op'd on those inputs.
        auto* mecab = MecabAnalyzer::GetGlobal();
        auto* skk = SkkDictionary::GetGlobal();
        size_t cut = m_lastReading.size() - 1;
        std::wstring headR = m_lastReading.substr(0, cut);
        std::wstring tailR = m_lastReading.substr(cut);
        std::vector<Bunsetsu> parts;
        parts.push_back(RebuildClause(headR, mecab, skk, m_pLearning));
        parts.push_back(RebuildClause(tailR, mecab, skk, m_pLearning));
        if (m_pLearning)
        {
            for (auto& b : parts)
            {
                if (!b.candidates.empty())
                {
                    b.candidates = m_pLearning->Reorder(b.reading, b.candidates, true);
                    b.selected = 0;
                }
            }
        }
        EnterBunsetsuMode(std::move(parts), pic);
        // If the user pressed Shift+Right (grow), the split we just made
        // is by 1 char too small - fold the tail char back in. Shift+Left
        // (shrink) needs no follow-up because "split off 1 to tail" IS the
        // shrink for a single-bunsetsu source.
        if (wParam == VK_RIGHT)
        {
            ResizeFocusedBunsetsu(+1, pic);
        }
        *pfEaten = TRUE;
    }
    else if ((wParam == VK_LEFT || wParam == VK_RIGHT) &&
        InBunsetsuMode() &&
        m_pCandWnd && m_pCandWnd->IsVisible())
    {
        // Shift+←/→ resize the focused bunsetsu's reading by one char,
        // pushing or pulling the character across the boundary with the
        // next bunsetsu. Plain ←/→ navigate between bunsetsu. We use
        // Shift instead of Alt because Alt-modified keys arrive as
        // WM_SYSKEYDOWN, which TSF's ITfKeyEventSink doesn't see — and
        // Shift+←/→ is the MS-IME standard for clause resizing anyway.
        bool shiftDown = (GetKeyState(VK_SHIFT) < 0);
        if (shiftDown)
        {
            ResizeFocusedBunsetsu(wParam == VK_RIGHT ? +1 : -1, pic);
        }
        else if (m_bunsetsuList.size() > 1)
        {
            SyncFocusedBunsetsuSelection();

            size_t n = m_bunsetsuList.size();
            if (wParam == VK_LEFT)
                m_focusedBunsetsu = (m_focusedBunsetsu + n - 1) % n;
            else
                m_focusedBunsetsu = (m_focusedBunsetsu + 1) % n;

            wchar_t logbuf[160];
            swprintf_s(logbuf,
                       L"[GenerativeIME] Phase B (arrow): focus -> %zu (reading=%s)\n",
                       m_focusedBunsetsu,
                       m_bunsetsuList[m_focusedBunsetsu].reading.c_str());
            OutputDebugStringW(logbuf);
            RepaintBunsetsu(pic);
        }
        *pfEaten = TRUE;
    }
    else if (wParam == VK_NEXT && m_pCandWnd && m_pCandWnd->IsVisible())
    {
        m_pCandWnd->PageNext();
        if (m_predictionActive) NavigatePrediction(0, pic);
        else if (pic) { m_conversionEvents.Action(L"candidate_select"); ApplyCandidateSelection(pic); }
        *pfEaten = TRUE;
    }
    else if (wParam == VK_PRIOR && m_pCandWnd && m_pCandWnd->IsVisible())
    {
        m_pCandWnd->PagePrev();
        if (m_predictionActive) NavigatePrediction(0, pic);
        else if (pic) { m_conversionEvents.Action(L"candidate_select"); ApplyCandidateSelection(pic); }
        *pfEaten = TRUE;
    }
    else if (wParam == VK_DELETE)
    {
        wchar_t logbuf[200];
        bool shift = (GetKeyState(VK_SHIFT) < 0);
        bool ctrl = (GetKeyState(VK_CONTROL) < 0);
        bool wndVis = (m_pCandWnd && m_pCandWnd->IsVisible());
        swprintf_s(logbuf,
                   L"[GenerativeIME] VK_DELETE: shift=%d ctrl=%d wndVisible=%d bunsetsu=%d\n",
                   shift, ctrl, wndVis, InBunsetsuMode());
        OutputDebugStringW(logbuf);
        if (shift && wndVis)
        {
            // Shift+Delete: opt-out. Behavior depends on mode.
            if (InBunsetsuMode())
            {
                // Phase B: blacklist the CURRENT bunsetsu boundary pattern.
                // The user declared that this partition itself is wrong
                // (not just the per-bunsetsu picks). Record reading-total
                // → end-offset array so next time SplitMecab tries the
                // same shape we recognise it as forbidden and try an
                // alternative segmentation.
                if (m_pLearning && !m_bunsetsuList.empty())
                {
                    std::wstring fullReading;
                    std::vector<size_t> endOffsets;
                    for (const auto& b : m_bunsetsuList)
                    {
                        fullReading += b.reading;
                        endOffsets.push_back(fullReading.size());
                    }
                    // Drop the trailing entry (always equals reading.size()
                    // by construction) so the same boundary array compares
                    // equal regardless of total length.
                    if (!endOffsets.empty()) endOffsets.pop_back();
                    m_pLearning->BlacklistBoundary(fullReading, endOffsets);
                    wchar_t logbuf[300];
                    std::wstring joined;
                    for (size_t i = 0; i < endOffsets.size(); ++i)
                    {
                        if (i) joined.push_back(L',');
                        joined += std::to_wstring(endOffsets[i]);
                    }
                    swprintf_s(logbuf,
                               L"[GenerativeIME] BlacklistBoundary: reading=%s ends=[%s]\n",
                               fullReading.c_str(), joined.c_str());
                    OutputDebugStringW(logbuf);
                }
                // Leave Phase B for now; the user will retype (or hit Esc)
                // and the next conversion will avoid this boundary shape.
                if (m_pCandWnd) m_pCandWnd->Hide();
                LeaveBunsetsuMode();
                if (pic) RequestEditSession(pic, EditAction::EndCancel, L"");
                m_romajiBuffer.clear();
                m_compositionConverted = FALSE;
                m_lastReading.clear();
            }
            else
            {
                const int sel = m_pCandWnd->GetSelectedIndex();
                auto cur = m_pCandWnd->GetCandidates();
                // Only the clause UI exposes a partition that the user can reject.
                // Before navigation, a prediction has a full reading but m_lastReading is still empty.
                const auto reading = m_predictionActive && sel >= 0 && sel < static_cast<int>(m_predictionReadings.size())
                    ? m_predictionReadings[sel] : m_lastReading;
                if (sel >= 0 && sel < static_cast<int>(cur.size()) && !reading.empty())
                {
                    std::wstring victim = cur[sel];
                    if (m_pLearning && !victim.empty())
                    {
                        m_pLearning->Blacklist(reading, victim);
                        wchar_t logbuf[200];
                        swprintf_s(logbuf,
                                   L"[GenerativeIME] Blacklist: reading=%s word=%s\n",
                                   reading.c_str(), victim.c_str());
                        OutputDebugStringW(logbuf);
                    }
                    cur.erase(cur.begin() + sel);
                    const bool prediction = m_predictionActive;
                    if (prediction)
                    {
                        ++m_predictionSeq;
                        if (m_hwndMsg) KillTimer(m_hwndMsg, kPredictionTimer);
                        m_predictionContextCount = 0;
                        m_predictionWords.clear();
                        m_predictionBuffer.clear();
                        if (sel < static_cast<int>(m_predictionReadings.size()))
                            m_predictionReadings.erase(m_predictionReadings.begin() + sel);
                        if (m_predictionReadings.size() > cur.size())
                            m_predictionReadings.resize(cur.size());
                        m_predictionActive = !cur.empty();
                    }
                    if (cur.empty()) m_pCandWnd->Hide();
                    m_pCandWnd->SetCandidates(cur);
                    if (prediction || cur.empty())
                    {
                        // Hiding the popup leaves its selection readable by both commit paths.
                        // Navigating here would adopt a replacement the user never chose.
                        const bool restore = m_compositionConverted;
                        m_compositionConverted = FALSE;
                        m_lastReading.clear();
                        m_fkeyConvertedText.clear();
                        if (m_predictionActive) m_pCandWnd->SetPredictionLabel(false);
                        if (restore && pic)
                            RequestEditSession(pic, EditAction::Update, DisplayForMode(m_romajiBuffer, m_imeMode));
                    }
                    else
                    {
                        m_conversionEvents.Action(L"candidate_select");
                        ApplyCandidateSelection(pic);
                    }
                }
            }
            *pfEaten = TRUE;
        }
    }
    else if (wParam == VK_F5)
    {
        // Unicode-codepoint input. When the current buffer is exactly
        // 4 hex digits (half-width digits, half/full-width A-F, or full-
        // width digits — any casing), replace the composition with the
        // corresponding BMP scalar value's character. Anything else is
        // left untouched (key is still eaten so it doesn't reach the
        // host and open a menu / trigger a browser refresh).
        //
        // The main use case is inserting a combining voiced-sound mark
        // right after a character:
        //   ふ [commit] → ３０９Ａ F5 [commit] → ぷ
        //   任 [commit] → ３０９９ F5 [commit] → 任゙
        // because U+3099 / U+309A are combining marks that bind to the
        // preceding base character on render. The IME just makes the
        // codepoint typeable — the combining semantics are up to the
        // font/shaper on the host side.
        auto hexVal = [](wchar_t c) -> int
        {
            if (c >= L'0' && c <= L'9') return c - L'0';
            if (c >= L'a' && c <= L'f') return 10 + (c - L'a');
            if (c >= L'A' && c <= L'F') return 10 + (c - L'A');
            if (c >= 0xFF10 && c <= 0xFF19) return c - 0xFF10; // '０'-'９'
            if (c >= 0xFF41 && c <= 0xFF46) return 10 + (c - 0xFF41); // 'ａ'-'ｆ'
            if (c >= 0xFF21 && c <= 0xFF26) return 10 + (c - 0xFF21); // 'Ａ'-'Ｆ'
            return -1;
        };
        if (m_pComposition)
        {
            // Forward: 4-6 hex digits → Unicode scalar value.
            // 4 digits addresses the BMP directly; 5-6 digits address the
            // supplementary planes and get UTF-16 surrogate-pair encoded.
            //
            // Source is normally the romaji buffer (the user typed the
            // hex directly). For the roundtrip case — reverse F5 wrote
            // its hex string into m_fkeyConvertedText and cleared the
            // buffer to keep DisplayForMode from mangling it — we fall
            // back to that field so a second F5 tap flips「4EFB」back
            // to「任」.
            const std::wstring& src = !m_romajiBuffer.empty()
                                          ? m_romajiBuffer
                                          : m_fkeyConvertedText;
            const size_t n = src.size();
            if (n >= 4 && n <= 6)
            {
                unsigned cp = 0;
                bool ok = true;
                for (size_t i = 0; i < n; ++i)
                {
                    int v = hexVal(src[i]);
                    if (v < 0)
                    {
                        ok = false;
                        break;
                    }
                    cp = (cp << 4) | static_cast<unsigned>(v);
                }
                // Valid Unicode scalar: 0..10FFFF minus the surrogate
                // range D800..DFFF (those are code units, not scalar
                // values on their own).
                if (ok && cp <= 0x10FFFF && (cp < 0xD800 || cp > 0xDFFF))
                {
                    std::wstring text;
                    if (cp <= 0xFFFF)
                    {
                        text.push_back(static_cast<wchar_t>(cp));
                    }
                    else
                    {
                        // Supplementary plane → UTF-16 surrogate pair.
                        // U+1F600 → 0xD83D 0xDE00 = a 😀 emoji.
                        unsigned s = cp - 0x10000;
                        text.push_back(static_cast<wchar_t>(0xD800 | (s >> 10)));
                        text.push_back(static_cast<wchar_t>(0xDC00 | (s & 0x3FF)));
                    }
                    if (m_pCandWnd) m_pCandWnd->Hide();
                    if (pic) RequestEditSession(pic, EditAction::Update, text);
                    m_compositionConverted = TRUE;
                    m_conversionEvents.Action(L"form_change");
                    m_fkeyConvertedText = text;
                    m_lastReading = src;
                    m_predictionActive = false;
                    m_predictionReadings.clear();
                }
            }
        }
        else if (!m_lastCommittedText.empty() && pic)
        {
            // Idle F5 → in-place toggle. If the last commit was a normal
            // character (「任」), the trailing 1-2 wchars of the document
            // are swapped for the U+xxxx hex form ("4EFB"). If the last
            // commit was 4-6 hex chars we ourselves emitted, they're
            // swapped back for the encoded character. No composition
            // opens, no Enter needed — the doc mutates in place and F5
            // becomes a clean toggle key.
            //
            // We used to open a composition holding the hex string, but
            // that stranded「任」in the document (F5 → doc:「任4EFB[composition]」
            // → Enter →「任4EFB」 which is not what "show me the codepoint of
            // 任" was meant to produce). In-place matches the user's
            // mental model of "F5 replaces the last thing I typed with its
            // Unicode counterpart".
            ToggleCodepointInPlace(pic);
        }
        *pfEaten = TRUE;
    }
    else if (wParam >= VK_F6 && wParam <= VK_F10 && m_pComposition)
    {
        // MS-IME-compatible function-key conversions, applied to the current
        // romaji buffer. Each is treated as a final form — Enter then commits
        // the range as-is via the m_compositionConverted path.
        auto r = romaji::Convert(m_romajiBuffer);
        std::wstring hira = r.hira + romaji::FinalizeTrailingN(r.remaining);
        std::wstring text;
        switch (wParam)
        {
        case VK_F6: text = hira;
            break;
        case VK_F7: text = ToFullKatakana(hira);
            break;
        case VK_F8: text = ToHalfKatakana(ToFullKatakana(hira));
            break;
        case VK_F9: text = ToFullWidthAscii(m_romajiBuffer);
            break;
        case VK_F10: text = m_romajiBuffer;
            break;
        }
        // A fixed whole-reading form replaces the previous clause selection.
        // Hiding the popup alone leaves Enter/implicit commit on the bunsetsu
        // path, which writes the old candidates over the F-key form.
        LeaveBunsetsuMode();
        ++m_debertaSeq;
        ++m_bunsetsuDebertaSeq;
        if (m_pCandWnd) m_pCandWnd->Hide();
        if (pic && !text.empty()) RequestEditSession(pic, EditAction::Update, text);
        m_compositionConverted = TRUE;
        m_conversionEvents.Action(L"form_change");
        m_fkeyConvertedText = text;
        m_lastReading = hira; // learning key for the F-key form
        m_predictionActive = false; // F-key form supersedes predictions
        m_predictionReadings.clear();
        *pfEaten = TRUE;
    }
    else if (wParam == VK_F4 && !m_pComposition && !m_lastCommittedText.empty()
        && GetKeyState(VK_MENU) >= 0)
    {
        // Repeat-paste (記号連打): re-insert the previous commit verbatim,
        // no composition round-trip. AppendCommittedText keeps the LLM
        // context buffer in sync (m_lastCommittedText is overwritten with
        // the same string, so repeats keep repeating).
        if (pic) RequestEditSession(pic, EditAction::InsertDirect, m_lastCommittedText);
        AppendCommittedText(m_lastCommittedText, /*watchable=*/false);
        *pfEaten = TRUE;
    }
    else if (wParam >= '1' && wParam <= '9' && m_pCandWnd && m_pCandWnd->IsVisible())
    {
        // Number key: jump to that row of the current page (the rendered
        // index is 1-based per page, not per full candidate list).
        int idx = m_pCandWnd->GetPageStart() + static_cast<int>(wParam - '1');
        if (idx < m_pCandWnd->GetPageStart() + m_pCandWnd->PageSize() &&
            idx < static_cast<int>(m_pCandWnd->Count()))
        {
            m_pCandWnd->SelectDisplayIndex(idx);
            m_conversionEvents.Action(L"candidate_select");
            if (m_predictionActive) NavigatePrediction(0, pic);
            else ApplyCandidateSelection(pic);
            if (InBunsetsuMode())
            {
                // Phase B: mirror the VK_RETURN bunsetsu-commit path. The
                // number key picked ONE clause; ApplyCandidateSelection has
                // already synced that pick into m_bunsetsuList and rendered
                // JoinSelected into the composition range. Commit the full
                // join (not just the single clause's Selected()) and record
                // per-clause learning like Enter does. Without this branch
                // the previous code committed only the focused clause's
                // text to AppendCommittedText / learning, and left
                // m_bunsetsuList behind — the next composition then hit
                // ApplyCandidateSelection's InBunsetsuMode branch and
                // painted a stale JoinSelected over its display.
                SyncFocusedBunsetsuSelection();
                std::wstring text = bunsetsu::JoinSelected(m_bunsetsuList);
                std::wstring joinedReading;
                std::vector<std::wstring> clauseReadings;
                if (m_pLearning)
                {
                    AppContext ctx = AppContext::Capture();
                    for (const auto& b : m_bunsetsuList)
                    {
                        if (b.reading.empty() || b.candidates.empty()) continue;
                        if (b.selected >= b.candidates.size()) continue;
                        // Deviation-only Record (see the matching guard in
                        // CommitConvertedIfAny's Phase B branch).
                        if (b.selected == 0) { joinedReading += b.reading; clauseReadings.push_back(b.reading); continue; }
                        m_pLearning->Record(b.reading, b.candidates[b.selected], ctx);
                        joinedReading += b.reading;
                        clauseReadings.push_back(b.reading);
                    }
                    if (!joinedReading.empty() && !text.empty() && m_bunsetsuList.size() >= 2)
                    {
                        m_pLearning->Record(joinedReading, text, ctx);
                    }
                }
                AppendCommittedText(text);
                if (!joinedReading.empty()) m_lastCommittedReading = joinedReading;
                m_lastCommittedClauseReadings = std::move(clauseReadings);
                if (pic) RequestEditSession(pic, EditAction::EndCommit, text);
                LeaveBunsetsuMode();
            }
            else
            {
                std::wstring picked = m_pCandWnd->GetSelected();
                if (m_pLearning && !m_lastReading.empty())
                {
                    m_pLearning->Record(m_lastReading, picked, AppContext::Capture());
                }
                AppendCommittedText(picked);
                if (!m_lastReading.empty()) m_lastCommittedReading = m_lastReading;
                size_t caretShift = BracketPairCaretBackShift(picked);
                if (pic) RequestEditSession(pic, EditAction::EndCommit, picked, caretShift);
            }
            m_romajiBuffer.clear();
            m_compositionConverted = FALSE;
            m_lastReading.clear();
            m_fkeyConvertedText.clear();
            m_predictionActive = false;
            m_predictionReadings.clear();
            m_pCandWnd->Hide();
        }
        *pfEaten = TRUE;
    }
    return S_OK;
}

STDMETHODIMP CTextService::OnTestKeyUp(ITfContext* pic, WPARAM wParam, LPARAM /*lParam*/, BOOL* pfEaten)
{
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = CanAcceptInput(pic) && ShouldEat(wParam) ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnKeyUp(ITfContext* pic, WPARAM wParam, LPARAM /*lParam*/, BOOL* pfEaten)
{
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = CanAcceptInput(pic) && ShouldEat(wParam) ? TRUE : FALSE;
    return S_OK;
}

STDMETHODIMP CTextService::OnPreservedKey(ITfContext* /*pic*/, REFGUID rguid, BOOL* pfEaten)
{
    if (!pfEaten) return E_INVALIDARG;
    *pfEaten = FALSE;

    if (IsEqualGUID(rguid, c_guidKeyKanji) ||
        IsEqualGUID(rguid, c_guidKeyImeOn) ||
        IsEqualGUID(rguid, c_guidKeyImeOff))
    {
        // All three preserved keys map to the same physical 半角/全角 key
        // on JIS keyboards — the choice between VK_KANJI, VK_OEM_AUTO
        // ("activate IME"), and VK_OEM_ENLW ("deactivate IME") is what
        // Windows emits based on ITS view of the OPENCLOSE compartment.
        // The old handler trusted that view: OEM_AUTO → SetImeOpenClose(TRUE),
        // OEM_ENLW → SetImeOpenClose(FALSE). That works while Windows and
        // our m_isImeOn agree, but breaks when they drift.
        //
        // Observed drift (cmd launched from Explorer): m_isImeOn defaults
        // to TRUE in the constructor and Activate assumes the follow-on
        // SetIMEStateCompartments(TRUE) reaches the global OPENCLOSE.
        // In conhost that write can silently no-op (foreign-writer
        // gating), leaving OPENCLOSE=0 while our cache still says TRUE.
        // Windows then emits VK_OEM_AUTO on the first 半角/全角 tap ("I
        // think IME is off, turn it on"), and our old handler called
        // SetImeOpenClose(TRUE) — which merely synced the compartment
        // up to what m_isImeOn already claimed. Nothing visibly changed.
        // The user tapped again, Windows now saw OPENCLOSE=1, emitted
        // VK_OEM_ENLW, and only THEN did the IME turn off. Two taps to
        // reach half-width instead of one.
        //
        // Fix: sync m_isImeOn from the compartment first (so a stale
        // cache doesn't trip us), then toggle. All three keys go through
        // this same path because the physical intent is identical —
        // "give me the opposite of whatever state I'm in now."
        SyncImeStateFromCompartments();
        SetImeOpenClose(!m_isImeOn);
        *pfEaten = TRUE;
    }
    else if (IsEqualGUID(rguid, c_guidKeyDebugLog))
    {
        // Ctrl+Shift+F5: 候補窓が開いている間は「表示中の候補群がおか
        // しい」用の bad_candidates.log に、それ以外(確定後 / 変換前)は
        // 従来通り misconversions.log に追記する。
        //   - 候補窓可視 = ユーザーが今まさに Space/PageDown で候補を
        //     眺めていて「この読みでこの候補列はおかしい」と判定した
        //     瞬間 → 辞書 / 生成側の問題として記録し、学習は触らない
        //   - 候補窓非可視 = 既に確定した文字列が明らかに誤変換
        //     → 従来の misconversion path (ログ + ForgetReading)
        if (m_pCandWnd && m_pCandWnd->IsVisible())
            LogBadCandidateAttempt();
        else
            LogMisconversionAttempt();
        *pfEaten = TRUE;
    }
    return S_OK;
}

STDMETHODIMP CTextService::OnCompositionTerminated(TfEditCookie ecWrite, ITfComposition* pComposition)
{
    // Ending an older composition can notify after the next input has begun.
    // Its callback must not clear the new consonant buffer or conversion state.
    if (!pComposition || pComposition != m_pComposition) return S_OK;
    m_conversionEvents.Abandon(L"host_terminated");
    // Called when the OS forcibly ends the composition (focus change, mouse click, etc.).
    {
        wchar_t buf[200];
        swprintf_s(buf,
                   L"[GenerativeIME] OnCompositionTerminated buffer=[%s] converted=%d\n",
                   m_romajiBuffer.c_str(), static_cast<int>(m_compositionConverted));
        OutputDebugStringW(buf);
    }

    // Zed can commit its cached raw text after this notification returns.
    // Removing it here therefore leaves a stranded consonant despite S_OK;
    // retain its range and replace it in the next writable edit instead.
    ClearPendingRomaji();
    bool preserveBuffer = false;
    if (pComposition && !m_romajiBuffer.empty() && !m_compositionConverted)
    {
        auto r = romaji::Convert(m_romajiBuffer);
        if (r.hira.empty() && !r.remaining.empty())
        {
            ITfRange* pRange = nullptr;
            if (SUCCEEDED(pComposition->GetRange(&pRange)) && pRange)
            {
                m_pendingRomajiRange = pRange;
                m_pendingRomajiText = r.remaining;
                preserveBuffer = true;
                OutputDebugStringW(
                    L"[GenerativeIME] Deferred raw partial romaji recovery from aborted composition\n");
            }
        }
    }

    SetComposition(nullptr);
    if (!preserveBuffer) m_romajiBuffer.clear();
    m_compositionConverted = FALSE;
    // Full state reset — mirror the VK_RETURN commit path. Previously only
    // the romaji buffer and the converted flag were cleared, so a forced
    // termination mid-conversion left m_bunsetsuList / m_lastReading /
    // m_fkeyConvertedText behind. InBunsetsuMode() then stayed true into the
    // NEXT fresh composition, and a bare Enter re-committed the PREVIOUS
    // conversion's JoinSelected — the "直前の変換結果がコンポジションに出る"
    // bug. Clearing all of it here makes the next input start clean.
    LeaveBunsetsuMode();
    m_lastReading.clear();
    m_fkeyConvertedText.clear();
    m_nonconvertCycle = 0;
    m_predictionActive = false;
    m_predictionReadings.clear();
    // ホスト終了時は未使用の挿入アンカーも破棄する。
    ClearPendingBracket();
    if (m_pCandWnd) m_pCandWnd->Hide();
    return S_OK;
}

void CTextService::SetComposition(ITfComposition* pComposition)
{
    if (m_pComposition)
    {
        m_pComposition->Release();
        m_pComposition = nullptr;
    }
    if (pComposition)
    {
        m_pComposition = pComposition;
        m_pComposition->AddRef();
    }
}

HRESULT CTextService::RequestEditSession(ITfContext* pContext, EditAction action, const std::wstring& text,
                                         size_t caretOffsetFromEnd)
{
    // 既存の閉じ括弧は文書に残す。入力・確定・取消の文字列に付加しない。
    const std::wstring& effectiveText = text;
    const size_t effectiveCaret = caretOffsetFromEnd;

    if (action == EditAction::EndCommit && !m_conversionEvents.Active() &&
        m_compositionConverted && !m_lastReading.empty())
    {
        const auto ctx = contextranking::Context(m_docContext, m_recentContext);
        m_conversionEvents.Begin(m_lastReading, ctx.first, ctx.second);
        CaptureConversionEvent(L"proposal", L"prediction_or_form_fallback");
    }
    auto pSession = new CEditSession(this, pContext, action, effectiveText);
    if (action == EditAction::StartAndUpdate && m_pendingRomajiRange)
    {
        pSession->SetRomajiRecoveryRange(m_pendingRomajiRange, m_pendingRomajiText);
        ClearPendingRomaji();
    }
    if (action == EditAction::StartAndUpdate && m_pendingBracketRange)
    {
        pSession->SetStartRange(m_pendingBracketRange, m_pendingClosingBracket);
        m_pendingBracketRange->Release();
        m_pendingBracketRange = nullptr;
        m_pendingClosingBracket = 0;
    }
    if (action == EditAction::EndCommit)
        CaptureConversionEvent(L"final_selection", L"commit_selection");
    if (action == EditAction::EndCommit || action == EditAction::EndCancel)
        pSession->SetConversionEvent(m_conversionEvents.Finish(
            action == EditAction::EndCommit ? L"commit" : L"cancel", effectiveText));

    // When we're in Phase B AND the action is an Update of the live
    // composition, attach per-bunsetsu display attributes so the focused clause
    // gets the focus style and (when saturation rotation or colorblind support
    // is enabled) each non-focused clause gets a rotating slot tint.
    if (InBunsetsuMode() && action == EditAction::Update)
    {
        const auto spec = displayattributesettings::LoadCachedSpec();
        const bool useSlotRotation =
            m_bunsetsuList.size() >= 2 &&
            (spec.bunsetsu.tintRotation ||
             spec.bunsetsu.colorBlindMode != displayattributesettings::ColorBlindMode::Off);

        if (useSlotRotation)
        {
            std::vector<bunsetsuattribute::SegmentSpan> spans;
            spans.reserve(m_bunsetsuList.size());
            size_t offset = 0;
            for (size_t i = 0; i < m_bunsetsuList.size(); ++i)
            {
                const size_t len = m_bunsetsuList[i].Selected().size();
                if (len > 0)
                {
                    TfGuidAtom atom = TF_INVALID_GUIDATOM;
                    if (i == m_focusedBunsetsu)
                    {
                        if (g_gaDisplayAttributeBunsetsuFocusMulti != TF_INVALID_GUIDATOM)
                            atom = g_gaDisplayAttributeBunsetsuFocusMulti;
                        else if (g_gaDisplayAttributeBunsetsuFocus != TF_INVALID_GUIDATOM)
                            atom = g_gaDisplayAttributeBunsetsuFocus;
                        else
                            atom = g_gaDisplayAttributeInput;
                    }
                    else
                    {
                        const TfGuidAtom slotAtom = g_gaDisplayAttributeBunsetsuSlots[i % c_bunsetsuSlotCount];
                        atom = (slotAtom != TF_INVALID_GUIDATOM) ? slotAtom : g_gaDisplayAttributeInput;
                    }
                    spans.push_back({static_cast<ULONG>(offset), static_cast<ULONG>(len), atom});
                }
                offset += len;
            }
            if (!spans.empty()) pSession->SetBunsetsuSegments(std::move(spans));
        }
        else
        {
            size_t start = 0;
            for (size_t i = 0; i < m_focusedBunsetsu && i < m_bunsetsuList.size(); ++i)
                start += m_bunsetsuList[i].Selected().size();
            size_t len = (m_focusedBunsetsu < m_bunsetsuList.size())
                             ? m_bunsetsuList[m_focusedBunsetsu].Selected().size()
                             : 0;
            if (len > 0) pSession->SetBunsetsuFocus(start, len);
        }
    }
    else if (action == EditAction::Update &&
             m_pCandWnd && m_pCandWnd->IsVisible() &&
             (!m_predictionActive || m_compositionConverted) &&
             !effectiveText.empty())
    {
        // Single-clause conversion with candidate dialog open: highlight the
        // entire composition as the active conversion segment.
        pSession->SetBunsetsuFocus(0, effectiveText.size());
    }

    if (effectiveCaret > 0)
        pSession->SetCaretOffsetFromEnd(effectiveCaret);

    if (action == EditAction::EndCommit || action == EditAction::EndCancel)
        ClearPendingBracket();

    // First try synchronous read-write.
    HRESULT hrSession = S_OK;
    HRESULT hr = pContext->RequestEditSession(m_tfClientId, pSession, TF_ES_SYNC | TF_ES_READWRITE, &hrSession);
    if (FAILED(hr) || FAILED(hrSession))
    {
        wchar_t syncBuf[200];
        swprintf_s(syncBuf, L"[GenerativeIME] RequestEditSession sync rejected action=%d hr=0x%08X session=0x%08X\n",
                   static_cast<int>(action), static_cast<unsigned>(hr), static_cast<unsigned>(hrSession));
        OutputDebugStringW(syncBuf);
        hrSession = S_OK;
        hr = pContext->RequestEditSession(m_tfClientId, pSession, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &hrSession);
        wchar_t buf[200];
        swprintf_s(buf, L"[GenerativeIME] RequestEditSession fell back to async hr=0x%08X session=0x%08X\n",
                   static_cast<unsigned>(hr), static_cast<unsigned>(hrSession));
        OutputDebugStringW(buf);
    }
    pSession->Release();

    // Chromium <div contenteditable> host caveat. `<input>` and `<textarea>`
    // are Blink text controls that respect our DoEnd double-SetSelection
    // (pre + post EndComposition) — bracket-inside caret works. Pure
    // contenteditable goes through Blink's Editing/InputEvents pipeline
    // which resets selection to composition end AFTER TSF's edit session
    // completes AND after any TF_ES_ASYNCDONTCARE follow-up we queue
    // (verified via WDAC E2E on caret-test.html #ce-div: async
    // CSetCaretSession ran but valueCurrent stayed 「」あ). Deferred to a
    // future iteration — a fix likely needs Blink-specific plumbing (e.g.
    // InputEvent 'insertCompositionText' with selection hints, or a
    // Windows-message-timer deferred SetSelection past the JS event loop
    // tick). For now the async helper is registered but not fired to
    // avoid regressing the working `<input>` path.
    (void)action;
    (void)effectiveCaret;
    return hr;
}
