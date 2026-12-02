#pragma once
#include <msctf.h>
#include <string>
namespace bracketedit {
// Capture a closing bracket without changing either text or selection.
// Range is templated so the same edit sequence can be tested with a host
// that relocates its selection when text changes.
template<class Range, class Predicate>
Range* Capture(Range* selection, TfEditCookie ec, wchar_t& closing, Predicate isClosing)
{
    closing = 0;
    BOOL empty = FALSE;
    if (!selection || FAILED(selection->IsEmpty(ec, &empty)) || !empty) return nullptr;
    Range* range = nullptr;
    if (FAILED(selection->Clone(&range)) || !range) return nullptr;
    LONG shifted = 0;
    wchar_t ch = 0;
    ULONG got = 0;
    if (FAILED(range->ShiftEnd(ec, 1, &shifted, nullptr)) || shifted != 1 ||
        FAILED(range->GetText(ec, 0, &ch, 1, &got)) || got != 1 || !isClosing(ch))
    { range->Release(); return nullptr; }
    closing = ch;
    return range;
}
template<class Range>
HRESULT InsertBefore(Range* range, TfEditCookie ec, wchar_t expected, const std::wstring& text)
{
    wchar_t current[2]{};
    ULONG got = 0;
    HRESULT hr = range->GetText(ec, 0, current, 2, &got);
    if (FAILED(hr)) return hr;
    // A queued edit must not use a range the host changed meanwhile.
    if (got != 1 || current[0] != expected) return TF_E_DISCONNECTED;
    // Leave the existing bracket outside the composition. Chromium may treat
    // composition startup as insertion even when TSF requested replacement.
    hr = range->Collapse(ec, TF_ANCHOR_START);
    if (FAILED(hr)) return hr;
    return range->SetText(ec, 0, text.c_str(), static_cast<LONG>(text.size()));
}
}
