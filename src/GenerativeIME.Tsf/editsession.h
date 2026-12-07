#pragma once

#include "globals.h"
#include "bunsetsuattribute.h"
#include <msctf.h>
#include <string>
#include <vector>

class CTextService;

enum class EditAction
{
    StartAndUpdate, // start composition + set text
    Update, // update existing composition text
    EndCommit, // end composition keeping current text
    EndCancel, // end composition with empty text
    InsertDirect // insert text at the caret, no composition (F4 repeat-paste)
};

// Read-only session: queries the composition range's screen rect so the
// candidate window can be anchored under the actual text being composed,
// not just the (often-unavailable) Win32 caret.
class CGetRectSession : public ITfEditSession
{
public:
    CGetRectSession(ITfContext* ctx, ITfComposition* comp, POINT* outPos);

    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    STDMETHODIMP DoEditSession(TfEditCookie ec) override;

private:
    ~CGetRectSession();
    LONG m_cRef;
    ITfContext* m_ctx;
    ITfComposition* m_comp;
    POINT* m_outPos; // caller-owned; we write the bottom-left of the range
};

class CEditSession : public ITfEditSession
{
public:
    CEditSession(CTextService* pService, ITfContext* pContext, EditAction action, const std::wstring& text);

    // Phase B: ask the session to split the composition's display attribute
    // along bunsetsu boundaries when it writes the text. `focusedStart` and
    // `focusedLen` are character offsets into `text`; that range gets the
    // BunsetsuFocus attribute and everything else keeps the plain Input
    // attribute. Pass both as 0 (or omit this call) to use the legacy
    // single-attribute path.
    void SetBunsetsuFocus(size_t focusedStart, size_t focusedLen)
    {
        m_focusedStart = focusedStart;
        m_focusedLen = focusedLen;
        m_hasFocus = (focusedLen > 0);
    }

    void SetBunsetsuSegments(std::vector<bunsetsuattribute::SegmentSpan> segments)
    {
        m_segments = std::move(segments);
    }

    // EndCommit 時、確定範囲末尾から N 文字ぶんカーソルを左にずらす。
    // 括弧ペア (「」など) を確定したとき、閉じ括弧の直前 (=ペアの内側) に
    // キャレットを落とすための機能。0 なら従来どおり末尾。
    // StartAndUpdate/Update でも同様に適用され、コンポジション中でも
    // 末尾の閉じ括弧の直前にキャレットを保つ。
    void SetCaretOffsetFromEnd(size_t n) { m_caretOffsetFromEnd = n; }

    // EndCancel 分岐で、範囲を空にする代わりに指定テキストへ置換する。
    // 開始時に吸収した「」を、Esc キャンセル時に元通り残すために使う。
    void SetCancelReplacement(const std::wstring& s) { m_cancelReplacement = s; }

    void SetStartRange(ITfRange* range, wchar_t closing)
    {
        if (m_startRange) m_startRange->Release();
        m_startRange = range;
        if (m_startRange) m_startRange->AddRef();
        m_startClosing = closing;
    }

    void SetConversionEvent(std::string event) { m_conversionEvent = std::move(event); }

    void SetRomajiRecoveryRange(ITfRange* range, const std::wstring& expected)
    {
        if (m_recoveryRange) m_recoveryRange->Release();
        m_recoveryRange = range;
        if (m_recoveryRange) m_recoveryRange->AddRef();
        m_recoveryText = expected;
    }

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // ITfEditSession
    STDMETHODIMP DoEditSession(TfEditCookie ec) override;

private:
    ~CEditSession();

    HRESULT DoStartAndUpdate(TfEditCookie ec);
    HRESULT DoUpdate(TfEditCookie ec);
    HRESULT DoEnd(TfEditCookie ec, bool cancel);
    HRESULT DoInsertDirect(TfEditCookie ec);

    LONG m_cRef;
    CTextService* m_pService; // weak ref; owns this session's lifetime indirectly via RequestEditSession
    ITfContext* m_pContext; // strong ref
    EditAction m_action;
    std::wstring m_text;
    size_t m_focusedStart = 0;
    size_t m_focusedLen = 0;
    bool m_hasFocus = false;
    std::vector<bunsetsuattribute::SegmentSpan> m_segments;
    size_t m_caretOffsetFromEnd = 0;
    std::wstring m_cancelReplacement;
    std::string m_conversionEvent;
    ITfRange* m_startRange = nullptr;
    wchar_t m_startClosing = 0;
    ITfRange* m_recoveryRange = nullptr;
    std::wstring m_recoveryText;
};

// Post-commit caret correction. Chromium contenteditable resets the
// selection to the composition's END after EndComposition fires, ignoring
// the SetSelection we do in DoEnd — so 「[」+Space+Enter commits 「」 with
// caret at position 2, and the next keystroke lands as 「」X instead of
// 「X」. This session runs ASYNC after the EndCommit sync session, by
// which point Chromium's compositionend cleanup is finished, and we
// re-set the selection to the current position minus `offset` chars.
// Notepad-class hosts get the same call as a no-op at the same offset,
// so no regression.
class CSetCaretSession : public ITfEditSession
{
public:
    CSetCaretSession(ITfContext* pContext, size_t caretOffsetFromEnd);

    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    STDMETHODIMP DoEditSession(TfEditCookie ec) override;

private:
    ~CSetCaretSession();
    LONG m_cRef;
    ITfContext* m_pContext;
    size_t m_caretOffsetFromEnd;
};

// Read-only session that returns the screen rect of a substring of the
// composition. Used to anchor the candidate window to the focused
// bunsetsu's column rather than the composition's left edge.
class CGetBunsetsuRectSession : public ITfEditSession
{
public:
    CGetBunsetsuRectSession(ITfContext* ctx, ITfComposition* comp,
                            ULONG start, ULONG length, POINT* outPos);

    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    STDMETHODIMP DoEditSession(TfEditCookie ec) override;

private:
    ~CGetBunsetsuRectSession();
    LONG m_cRef;
    ITfContext* m_ctx;
    ITfComposition* m_comp;
    ULONG m_start;
    ULONG m_length;
    POINT* m_outPos;
};

// Read-only session that queries screen bounding rects for multiple bunsetsu
// sub-ranges in a single edit lock. Used to position per-bunsetsu number badges
// (1..9) above each clause, including across wrapped lines.
struct BunsetsuRangeQuery
{
    ULONG start = 0;
    ULONG length = 0;
};

class CGetBunsetsuRectsSession : public ITfEditSession
{
public:
    CGetBunsetsuRectsSession(ITfContext* ctx, ITfComposition* comp,
                             std::vector<BunsetsuRangeQuery> queries,
                             std::vector<RECT>* outRects);

    STDMETHODIMP QueryInterface(REFIID riid, void** ppvObj) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;
    STDMETHODIMP DoEditSession(TfEditCookie ec) override;

private:
    ~CGetBunsetsuRectsSession();
    LONG m_cRef;
    ITfContext* m_ctx;
    ITfComposition* m_comp;
    std::vector<BunsetsuRangeQuery> m_queries;
    std::vector<RECT>* m_outRects;
};
