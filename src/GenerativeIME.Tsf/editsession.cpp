#include "bracketedit.h"
#include "bunsetsuattribute.h"
#include "romajirecovery.h"
#include "editsession.h"
#include "textservice.h"
#include <stdio.h>

namespace
{
    HRESULT SetAttributeOnRange(TfEditCookie ec, ITfProperty* pProp,
                                ITfRange* pRange, TfGuidAtom atom)
    {
        VARIANT v;
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = static_cast<LONG>(atom);
        return pProp->SetValue(ec, pRange, &v);
    }

    // Stamps the entire composition with the plain "input" attribute.
    // Used when Phase B isn't active or when there's no focus information.
    HRESULT ApplyInputAttributeToComposition(TfEditCookie ec, ITfContext* pContext, ITfComposition* pComposition)
    {
        if (!pContext || !pComposition || g_gaDisplayAttributeInput == TF_INVALID_GUIDATOM)
            return E_UNEXPECTED;

        ITfRange* pRange = nullptr;
        HRESULT hr = pComposition->GetRange(&pRange);
        if (FAILED(hr) || !pRange) return hr;

        ITfProperty* pProp = nullptr;
        hr = pContext->GetProperty(GUID_PROP_ATTRIBUTE, &pProp);
        if (SUCCEEDED(hr) && pProp)
        {
            hr = SetAttributeOnRange(ec, pProp, pRange, g_gaDisplayAttributeInput);
            pProp->Release();
        }
        pRange->Release();
        return hr;
    }

    // Phase B: split the composition into three contiguous sub-ranges
    // (pre / focused / post) and stamp the focused middle one with the
    // BunsetsuFocus attribute, the others with Input. If the BunsetsuFocus
    // atom didn't register we fall back to the plain Input stamp.
    HRESULT ApplyBunsetsuAttributesToComposition(
        TfEditCookie ec, ITfContext* pContext, ITfComposition* pComposition,
        ULONG focusedStart, ULONG focusedLen)
    {
        if (!pContext || !pComposition) return E_UNEXPECTED;
        if (g_gaDisplayAttributeBunsetsuFocus == TF_INVALID_GUIDATOM)
            return ApplyInputAttributeToComposition(ec, pContext, pComposition);

        ITfRange* pFull = nullptr;
        HRESULT hr = pComposition->GetRange(&pFull);
        if (FAILED(hr) || !pFull) return hr;

        ITfProperty* pProp = nullptr;
        hr = pContext->GetProperty(GUID_PROP_ATTRIBUTE, &pProp);
        if (FAILED(hr) || !pProp)
        {
            pFull->Release();
            return hr;
        }

        hr = bunsetsuattribute::Apply(
            ec, pFull, pProp,
            focusedStart, focusedLen,
            g_gaDisplayAttributeInput, g_gaDisplayAttributeBunsetsuFocus);

        pProp->Release();
        pFull->Release();
        return hr;
    }

    HRESULT ApplyBunsetsuSegmentsToComposition(
        TfEditCookie ec, ITfContext* pContext, ITfComposition* pComposition,
        const std::vector<bunsetsuattribute::SegmentSpan>& segments)
    {
        if (!pContext || !pComposition) return E_UNEXPECTED;
        if (segments.empty())
            return ApplyInputAttributeToComposition(ec, pContext, pComposition);

        ITfRange* pFull = nullptr;
        HRESULT hr = pComposition->GetRange(&pFull);
        if (FAILED(hr) || !pFull) return hr;

        ITfProperty* pProp = nullptr;
        hr = pContext->GetProperty(GUID_PROP_ATTRIBUTE, &pProp);
        if (FAILED(hr) || !pProp)
        {
            pFull->Release();
            return hr;
        }

        hr = bunsetsuattribute::ApplySegments(ec, pFull, pProp, segments);

        pProp->Release();
        pFull->Release();
        return hr;
    }
}

CEditSession::CEditSession(CTextService* pService, ITfContext* pContext, EditAction action, const std::wstring& text)
    : m_cRef(1)
      , m_pService(pService)
      , m_pContext(pContext)
      , m_action(action)
      , m_text(text)
{
    if (m_pContext) m_pContext->AddRef();
    InterlockedIncrement(&g_cRefDll);
}

CEditSession::~CEditSession()
{
    if (m_recoveryRange) m_recoveryRange->Release();
    if (m_startRange) m_startRange->Release();
    conversionevents::Session::Complete(m_conversionEvent, E_ABORT);
    if (m_pContext) m_pContext->Release();
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CEditSession::QueryInterface(REFIID riid, void** ppvObj)
{
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession))
    {
        *ppvObj = static_cast<ITfEditSession*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CEditSession::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CEditSession::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

STDMETHODIMP CEditSession::DoEditSession(TfEditCookie ec)
{
    switch (m_action)
    {
    case EditAction::StartAndUpdate: return DoStartAndUpdate(ec);
    case EditAction::Update: return DoUpdate(ec);
    case EditAction::EndCommit:
    case EditAction::EndCancel:
    {
        const bool hadComposition = m_pService->GetComposition() != nullptr;
        const HRESULT hr = DoEnd(ec, m_action == EditAction::EndCancel);
        conversionevents::Session::Complete(m_conversionEvent, hadComposition ? hr : E_UNEXPECTED);
        m_conversionEvent.clear();
        return hr;
    }
    case EditAction::InsertDirect: return DoInsertDirect(ec);
    }
    return E_UNEXPECTED;
}

HRESULT CEditSession::DoStartAndUpdate(TfEditCookie ec)
{
    // Defense in depth: if a previous composition is still live (e.g. a
    // CommitConvertedIfAny EndCommit was queued async by the host and hasn't
    // run yet, or the caller chose StartAndUpdate while m_pComposition was
    // still non-null), end it BEFORE inserting the new text. Without this,
    // the InsertTextAtSelection at the caret can land inside the still-open
    // composition and the following StartComposition may fail or create a
    // nested composition — the observed symptom was the 2nd bunsetsu's
    // first romaji pair appearing as raw ASCII (e.g. "k a") because the
    // fresh composition never actually started around them.
    ITfComposition* pOld = m_pService->GetComposition();
    if (pOld)
    {
        // EndComposition and host selection handlers can reenter the sink;
        // retaining and detaching first prevents them from resetting new input.
        pOld->AddRef();
        m_pService->SetComposition(nullptr);
        OutputDebugStringW(L"[GenerativeIME] DoStartAndUpdate: found leftover composition, ending it first\n");
        ITfRange* pOldRange = nullptr;
        if (SUCCEEDED(pOld->GetRange(&pOldRange)) && pOldRange)
        {
            pOldRange->Collapse(ec, TF_ANCHOR_END);
            TF_SELECTION oldSel = {};
            oldSel.range = pOldRange;
            oldSel.style.ase = TF_AE_END;
            oldSel.style.fInterimChar = FALSE;
            m_pContext->SetSelection(ec, 1, &oldSel);
            pOldRange->Release();
        }
        pOld->EndComposition(ec);
        pOld->Release();
    }

    ITfRange* pRangeInsert = nullptr;
    HRESULT hr;
    if (m_recoveryRange)
    {
        // The ended composition range can collapse in Zed. Read the current
        // caret instead, and never erase a selection or unrelated text.
        TF_SELECTION selection{};
        ULONG fetched = 0;
        hr = m_pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched);
        if (FAILED(hr) || !fetched || !selection.range) return FAILED(hr) ? hr : E_FAIL;
        romajirecovery::CaptureTrace trace;
        pRangeInsert = romajirecovery::Capture(selection.range, ec, m_recoveryText, &trace);
        wchar_t recoveryLog[512];
        swprintf_s(recoveryLog,
            L"[GenerativeIME] Romaji recovery capture expected=[%s] emptyHr=0x%08X empty=%d cloneHr=0x%08X shiftHr=0x%08X shifted=%ld readHr=0x%08X got=%lu current=[%s]\n",
            m_recoveryText.c_str(), static_cast<unsigned>(trace.emptyResult), trace.empty,
            static_cast<unsigned>(trace.cloneResult), static_cast<unsigned>(trace.shiftResult),
            trace.shifted, static_cast<unsigned>(trace.readResult), trace.got, trace.current.c_str());
        OutputDebugStringW(recoveryLog);
        selection.range->Release();
        if (!pRangeInsert) return TF_E_DISCONNECTED;
        hr = romajirecovery::Replace(pRangeInsert, ec, m_recoveryText, m_text);
        swprintf_s(recoveryLog, L"[GenerativeIME] Romaji recovery replace hr=0x%08X text=[%s]\n",
                   static_cast<unsigned>(hr), m_text.c_str());
        OutputDebugStringW(recoveryLog);
        if (FAILED(hr)) { pRangeInsert->Release(); return hr; }
    }
    else if (m_startRange)
    {
        // Insert only the input text before the bracket. Its original character
        // stays outside the composition during update, commit, and cancel.
        hr = bracketedit::InsertBefore(m_startRange, ec, m_startClosing, m_text);
        if (FAILED(hr)) return hr;
        pRangeInsert = m_startRange;
        pRangeInsert->AddRef();
    }
    else
    {
        ITfInsertAtSelection* pInsertAtSelection = nullptr;
        hr = m_pContext->QueryInterface(IID_ITfInsertAtSelection, (void**)&pInsertAtSelection);
        if (FAILED(hr)) return hr;
        hr = pInsertAtSelection->InsertTextAtSelection(ec, 0, m_text.c_str(), static_cast<LONG>(m_text.length()), &pRangeInsert);
        pInsertAtSelection->Release();
        if (FAILED(hr) || !pRangeInsert) return hr;
    }

    ITfContextComposition* pContextComposition = nullptr;
    hr = m_pContext->QueryInterface(IID_ITfContextComposition, (void**)&pContextComposition);
    if (FAILED(hr))
    {
        pRangeInsert->Release();
        return hr;
    }

    ITfComposition* pComposition = nullptr;
    hr = pContextComposition->StartComposition(ec, pRangeInsert, m_pService, &pComposition);
    if (!m_recoveryText.empty())
    {
        wchar_t buf[200];
        swprintf_s(buf, L"[GenerativeIME] Romaji recovery StartComposition hr=0x%08X composition=%p\n",
                   static_cast<unsigned>(hr), pComposition);
        OutputDebugStringW(buf);
    }
    pContextComposition->Release();
    pRangeInsert->Release();
    if (FAILED(hr) || !pComposition) return hr;

    // Move the caret to the end of the composition (or offset from end when
    // a trailing char like an absorbed 」 needs the caret placed inside it).
    ITfRange* pRange = nullptr;
    if (SUCCEEDED(pComposition->GetRange(&pRange)) && pRange)
    {
        pRange->Collapse(ec, TF_ANCHOR_END);
        if (m_caretOffsetFromEnd > 0)
        {
            LONG shifted = 0;
            pRange->ShiftStart(ec, -static_cast<LONG>(m_caretOffsetFromEnd),
                               &shifted, nullptr);
            pRange->Collapse(ec, TF_ANCHOR_START);
        }
        TF_SELECTION sel = {};
        sel.range = pRange;
        sel.style.ase = TF_AE_END;
        sel.style.fInterimChar = FALSE;
        m_pContext->SetSelection(ec, 1, &sel);
        pRange->Release();
    }

    m_pService->SetComposition(pComposition);
    if (!m_segments.empty())
        ApplyBunsetsuSegmentsToComposition(ec, m_pContext, pComposition, m_segments);
    else if (m_hasFocus)
        ApplyBunsetsuAttributesToComposition(ec, m_pContext, pComposition,
                                             static_cast<ULONG>(m_focusedStart), static_cast<ULONG>(m_focusedLen));
    else
        ApplyInputAttributeToComposition(ec, m_pContext, pComposition);
    pComposition->Release();
    return S_OK;
}

// F4 repeat-paste: drop the text straight into the document at the caret
// with NO composition — the text is already final (it's the previous
// commit), so opening a composition would just add an underline flash and
// an extra Enter for the user.
HRESULT CEditSession::DoInsertDirect(TfEditCookie ec)
{
    if (m_text.empty()) return S_OK;

    ITfInsertAtSelection* pInsertAtSelection = nullptr;
    HRESULT hr = m_pContext->QueryInterface(IID_ITfInsertAtSelection, (void**)&pInsertAtSelection);
    if (FAILED(hr)) return hr;

    ITfRange* pRange = nullptr;
    hr = pInsertAtSelection->InsertTextAtSelection(ec, 0, m_text.c_str(), static_cast<LONG>(m_text.length()), &pRange);
    pInsertAtSelection->Release();
    if (FAILED(hr) || !pRange) return hr;

    // Caret to the end of the inserted text so repeated presses chain
    // (‼️‼️‼️ …) instead of inserting in front of the previous paste.
    pRange->Collapse(ec, TF_ANCHOR_END);
    TF_SELECTION sel = {};
    sel.range = pRange;
    sel.style.ase = TF_AE_END;
    sel.style.fInterimChar = FALSE;
    m_pContext->SetSelection(ec, 1, &sel);
    pRange->Release();
    return S_OK;
}

HRESULT CEditSession::DoUpdate(TfEditCookie ec)
{
    ITfComposition* pComposition = m_pService->GetComposition();
    if (!pComposition) return S_OK;

    ITfRange* pRange = nullptr;
    HRESULT hr = pComposition->GetRange(&pRange);
    if (FAILED(hr) || !pRange) return hr;

    pRange->SetText(ec, 0, m_text.c_str(), static_cast<LONG>(m_text.length()));

    // Collapsing the range gives us a zero-width range at the composition's
    // end; pushing it into the context's selection moves the actual caret
    // there. Without this, the visible caret stays at the composition start
    // even as the displayed text grows, which feels broken to the user.
    // When a trailing char is present (absorbed 」 etc.), place the caret
    // N chars back so typing appends BEFORE the closing bracket.
    pRange->Collapse(ec, TF_ANCHOR_END);
    if (m_caretOffsetFromEnd > 0)
    {
        LONG shifted = 0;
        pRange->ShiftStart(ec, -static_cast<LONG>(m_caretOffsetFromEnd),
                           &shifted, nullptr);
        pRange->Collapse(ec, TF_ANCHOR_START);
    }
    TF_SELECTION sel = {};
    sel.range = pRange;
    sel.style.ase = TF_AE_END;
    sel.style.fInterimChar = FALSE;
    m_pContext->SetSelection(ec, 1, &sel);

    pRange->Release();

    // Re-stamp the attribute: SetText replaces the range contents and TSF
    // does not carry the property forward to the freshly-inserted characters.
    if (!m_segments.empty())
        ApplyBunsetsuSegmentsToComposition(ec, m_pContext, pComposition, m_segments);
    else if (m_hasFocus)
        ApplyBunsetsuAttributesToComposition(ec, m_pContext, pComposition,
                                             static_cast<ULONG>(m_focusedStart), static_cast<ULONG>(m_focusedLen));
    else
        ApplyInputAttributeToComposition(ec, m_pContext, pComposition);
    return S_OK;
}

// ---------------------------------------------------------------------------
// CGetRectSession
// ---------------------------------------------------------------------------

CGetRectSession::CGetRectSession(ITfContext* ctx, ITfComposition* comp, POINT* outPos)
    : m_cRef(1), m_ctx(ctx), m_comp(comp), m_outPos(outPos)
{
    if (m_ctx) m_ctx->AddRef();
    if (m_comp) m_comp->AddRef();
    InterlockedIncrement(&g_cRefDll);
}

CGetRectSession::~CGetRectSession()
{
    if (m_comp) m_comp->Release();
    if (m_ctx) m_ctx->Release();
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CGetRectSession::QueryInterface(REFIID riid, void** ppvObj)
{
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession))
    {
        *ppvObj = static_cast<ITfEditSession*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CGetRectSession::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CGetRectSession::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

STDMETHODIMP CGetRectSession::DoEditSession(TfEditCookie ec)
{
    if (!m_ctx || !m_comp || !m_outPos) return E_UNEXPECTED;
    ITfContextView* pView = nullptr;
    HRESULT hr = m_ctx->GetActiveView(&pView);
    if (FAILED(hr) || !pView) return hr;

    ITfRange* pRange = nullptr;
    hr = m_comp->GetRange(&pRange);
    if (FAILED(hr) || !pRange)
    {
        pView->Release();
        return hr;
    }

    RECT rc = {};
    BOOL clipped = FALSE;
    hr = pView->GetTextExt(ec, pRange, &rc, &clipped);
    if (SUCCEEDED(hr))
    {
        // Anchor the candidate popup just below the composition's bottom-left.
        m_outPos->x = rc.left;
        m_outPos->y = rc.bottom + 2;
    }

    pRange->Release();
    pView->Release();
    return hr;
}

// ---------------------------------------------------------------------------
// CGetBunsetsuRectSession
// ---------------------------------------------------------------------------

CGetBunsetsuRectSession::CGetBunsetsuRectSession(ITfContext* ctx, ITfComposition* comp,
                                                 ULONG start, ULONG length, POINT* outPos)
    : m_cRef(1), m_ctx(ctx), m_comp(comp), m_start(start), m_length(length), m_outPos(outPos)
{
    if (m_ctx) m_ctx->AddRef();
    if (m_comp) m_comp->AddRef();
    InterlockedIncrement(&g_cRefDll);
}

CGetBunsetsuRectSession::~CGetBunsetsuRectSession()
{
    if (m_comp) m_comp->Release();
    if (m_ctx) m_ctx->Release();
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CGetBunsetsuRectSession::QueryInterface(REFIID riid, void** ppvObj)
{
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession))
    {
        *ppvObj = static_cast<ITfEditSession*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CGetBunsetsuRectSession::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CGetBunsetsuRectSession::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

STDMETHODIMP CGetBunsetsuRectSession::DoEditSession(TfEditCookie ec)
{
    if (!m_ctx || !m_comp || !m_outPos) return E_UNEXPECTED;

    ITfContextView* pView = nullptr;
    HRESULT hr = m_ctx->GetActiveView(&pView);
    if (FAILED(hr) || !pView) return hr;

    ITfRange* pFull = nullptr;
    hr = m_comp->GetRange(&pFull);
    if (FAILED(hr) || !pFull)
    {
        pView->Release();
        return hr;
    }

    ITfRange* pSub = nullptr;
    hr = pFull->Clone(&pSub);
    if (FAILED(hr) || !pSub)
    {
        pFull->Release();
        pView->Release();
        return hr;
    }

    // Clamp the sub-range to the composition's end anchor so we never read
    // outside the composition into trailing document text or line breaks.
    TF_HALTCOND haltEnd{ pFull, TF_ANCHOR_END, 0 };
    LONG shifted = 0;
    if (m_start > 0)
        pSub->ShiftStart(ec, static_cast<LONG>(m_start), &shifted, &haltEnd);
    pSub->Collapse(ec, TF_ANCHOR_START);
    if (m_length > 0)
        pSub->ShiftEnd(ec, static_cast<LONG>(m_length), &shifted, &haltEnd);
    pFull->Release();

    RECT rc = {};
    BOOL clipped = FALSE;
    hr = pView->GetTextExt(ec, pSub, &rc, &clipped);
    if (SUCCEEDED(hr))
    {
        m_outPos->x = rc.left;
        m_outPos->y = rc.bottom + 2;
    }

    pSub->Release();
    pView->Release();
    return hr;
}

// ---------------------------------------------------------------------------
// CGetBunsetsuRectsSession
// ---------------------------------------------------------------------------

CGetBunsetsuRectsSession::CGetBunsetsuRectsSession(
    ITfContext* ctx, ITfComposition* comp,
    std::vector<BunsetsuRangeQuery> queries,
    std::vector<RECT>* outRects)
    : m_cRef(1), m_ctx(ctx), m_comp(comp),
      m_queries(std::move(queries)), m_outRects(outRects)
{
    if (m_ctx) m_ctx->AddRef();
    if (m_comp) m_comp->AddRef();
    InterlockedIncrement(&g_cRefDll);
}

CGetBunsetsuRectsSession::~CGetBunsetsuRectsSession()
{
    if (m_comp) m_comp->Release();
    if (m_ctx) m_ctx->Release();
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CGetBunsetsuRectsSession::QueryInterface(REFIID riid, void** ppvObj)
{
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession))
    {
        *ppvObj = static_cast<ITfEditSession*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CGetBunsetsuRectsSession::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CGetBunsetsuRectsSession::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

STDMETHODIMP CGetBunsetsuRectsSession::DoEditSession(TfEditCookie ec)
{
    if (!m_ctx || !m_comp || !m_outRects) return E_INVALIDARG;
    m_outRects->clear();

    ITfContextView* pView = nullptr;
    HRESULT hr = m_ctx->GetActiveView(&pView);
    if (FAILED(hr) || !pView) return hr;

    ITfRange* pFull = nullptr;
    hr = m_comp->GetRange(&pFull);
    if (FAILED(hr) || !pFull)
    {
        pView->Release();
        return hr;
    }

    TF_HALTCOND haltEnd{ pFull, TF_ANCHOR_END, 0 };
    m_outRects->reserve(m_queries.size());
    for (const auto& q : m_queries)
    {
        RECT rc = {};
        ITfRange* pSub = nullptr;
        if (SUCCEEDED(pFull->Clone(&pSub)) && pSub)
        {
            LONG shifted = 0;
            if (q.start > 0)
                pSub->ShiftStart(ec, static_cast<LONG>(q.start), &shifted, &haltEnd);
            pSub->Collapse(ec, TF_ANCHOR_START);
            if (q.length > 0)
                pSub->ShiftEnd(ec, static_cast<LONG>(q.length), &shifted, &haltEnd);
            BOOL clipped = FALSE;
            if (FAILED(pView->GetTextExt(ec, pSub, &rc, &clipped)))
                rc = {};
            pSub->Release();
        }
        m_outRects->push_back(rc);
    }

    pFull->Release();
    pView->Release();
    return S_OK;
}

HRESULT CEditSession::DoEnd(TfEditCookie ec, bool cancel)
{
    ITfComposition* pComposition = m_pService->GetComposition();
    if (!pComposition) return S_OK;

    // Host callbacks during this explicit ending belong to the old input,
    // even when the following consonant has already entered the buffer.
    pComposition->AddRef();
    m_pService->SetComposition(nullptr);

    ITfRange* pRange = nullptr;
    if (SUCCEEDED(pComposition->GetRange(&pRange)) && pRange)
    {
        if (cancel)
        {
            if (!m_cancelReplacement.empty())
                pRange->SetText(ec, 0, m_cancelReplacement.c_str(),
                                static_cast<LONG>(m_cancelReplacement.length()));
            else
                pRange->SetText(ec, 0, L"", 0);
        }
        else if (!m_text.empty())
        {
            // Commit: override range with caller-supplied final text. Used by
            // Enter when no Ollama conversion happened, to apply
            // FinalizeTrailingN ("kan" -> "かん"). When m_text is empty the
            // caller wants to keep whatever's already in the range (e.g. the
            // kanji that Space->Ollama already wrote).
            pRange->SetText(ec, 0, m_text.c_str(), static_cast<LONG>(m_text.length()));
        }

        // Anchor the caret at the END of the range BEFORE EndComposition.
        // Without this, EndComposition leaves the visible caret where the
        // composition started, so after committing "あああああ" the cursor
        // jumps back to before the first あ instead of staying at the end.
        // Cancel+置換 (吸収した」の復元) では、キャレットを置換文字の
        // 直前 (=元の caret 位置) に置いて「」の内側に戻す。
        if (cancel && !m_cancelReplacement.empty())
        {
            pRange->Collapse(ec, TF_ANCHOR_START);
        }
        else
        {
            pRange->Collapse(ec, TF_ANCHOR_END);
            if (!cancel && m_caretOffsetFromEnd > 0)
            {
                // 括弧ペア確定: 閉じ括弧の直前 (=ペア内側) にキャレットを落とす。
                LONG shifted = 0;
                pRange->ShiftStart(ec, -static_cast<LONG>(m_caretOffsetFromEnd),
                                   &shifted, nullptr);
                pRange->Collapse(ec, TF_ANCHOR_START);
            }
        }
        TF_SELECTION sel = {};
        sel.range = pRange;
        sel.style.ase = TF_AE_END;
        sel.style.fInterimChar = FALSE;
        m_pContext->SetSelection(ec, 1, &sel);

        // Chromium hosts (contenteditable / <input> via Blink) fire
        // selectionchange inside EndComposition and read document state
        // afterward — which overrides the SetSelection we just did and
        // slides the caret past the closing bracket. WDAC E2E on
        // caret-test.html confirmed the regression: typing 「[」+Space+Enter
        // then a plain 'X' lands as 「」X instead of 「X」. Re-apply the
        // selection AFTER EndComposition so Chromium's post-end handler
        // sees our intended position last. pRange is a document range and
        // survives composition close, so the same TF_SELECTION still
        // points at the desired caret offset. Notepad-class hosts get the
        // pre-end SetSelection above; both sees the same final index.
        pComposition->EndComposition(ec);
        if (!cancel && m_caretOffsetFromEnd > 0)
        {
            m_pContext->SetSelection(ec, 1, &sel);
        }

        pRange->Release();
    }
    else
    {
        pComposition->EndComposition(ec);
    }

    pComposition->Release();
    return S_OK;
}

// ---------------------------------------------------------------------------
// CSetCaretSession — post-commit caret correction for Chromium contenteditable
// ---------------------------------------------------------------------------

CSetCaretSession::CSetCaretSession(ITfContext* pContext, size_t caretOffsetFromEnd)
    : m_cRef(1), m_pContext(pContext), m_caretOffsetFromEnd(caretOffsetFromEnd)
{
    if (m_pContext) m_pContext->AddRef();
}

CSetCaretSession::~CSetCaretSession()
{
    if (m_pContext) m_pContext->Release();
}

STDMETHODIMP CSetCaretSession::QueryInterface(REFIID riid, void** ppvObj)
{
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfEditSession))
    {
        *ppvObj = static_cast<ITfEditSession*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CSetCaretSession::AddRef()
{
    return static_cast<ULONG>(InterlockedIncrement(&m_cRef));
}

STDMETHODIMP_(ULONG) CSetCaretSession::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return static_cast<ULONG>(c);
}

STDMETHODIMP CSetCaretSession::DoEditSession(TfEditCookie ec)
{
    if (!m_pContext || m_caretOffsetFromEnd == 0) return S_OK;

    // Read the current selection — Chromium's compositionend handler already
    // ran (this session is queued AFTER the sync commit session), so the
    // selection now reflects whatever Chromium landed it at, which is the
    // end of the committed range.
    TF_SELECTION sel = {};
    ULONG fetched = 0;
    HRESULT hr = m_pContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched);
    if (FAILED(hr) || fetched == 0 || !sel.range) return hr;

    // Shift the range's start back by N chars so start == desired caret,
    // then collapse to that start. Same shape as DoEnd's bracket-inside
    // math but applied to the CURRENT (post-EndComposition) selection
    // instead of the composition range.
    LONG shifted = 0;
    sel.range->ShiftStart(ec, -static_cast<LONG>(m_caretOffsetFromEnd),
                          &shifted, nullptr);
    sel.range->Collapse(ec, TF_ANCHOR_START);

    TF_SELECTION out = {};
    out.range = sel.range;
    out.style.ase = TF_AE_END;
    out.style.fInterimChar = FALSE;
    m_pContext->SetSelection(ec, 1, &out);

    sel.range->Release();
    return S_OK;
}
