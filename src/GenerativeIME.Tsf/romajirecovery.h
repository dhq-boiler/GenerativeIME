#pragma once
#include <msctf.h>
#include <string>
#include <vector>

namespace romajirecovery {
struct CaptureTrace
{
    HRESULT emptyResult = E_PENDING;
    HRESULT cloneResult = E_PENDING;
    HRESULT shiftResult = E_PENDING;
    HRESULT readResult = E_PENDING;
    BOOL empty = FALSE;
    LONG shifted = 0;
    ULONG got = 0;
    std::wstring current;
};
template<class Range>
Range* Capture(Range* selection, TfEditCookie ec, const std::wstring& expected,
               CaptureTrace* trace = nullptr)
{
    CaptureTrace local;
    if (!trace) trace = &local;
    if (!selection || expected.empty()) return nullptr;
    trace->emptyResult = selection->IsEmpty(ec, &trace->empty);
    if (FAILED(trace->emptyResult) || !trace->empty) return nullptr;
    Range* range = nullptr;
    trace->cloneResult = selection->Clone(&range);
    if (FAILED(trace->cloneResult) || !range) return nullptr;
    std::vector<wchar_t> current(expected.size() + 1);
    const LONG count = static_cast<LONG>(expected.size());
    trace->shiftResult = range->ShiftStart(ec, -count, &trace->shifted, nullptr);
    if (SUCCEEDED(trace->shiftResult) && trace->shifted == -count)
    {
        trace->readResult = range->GetText(ec, 0, current.data(), static_cast<ULONG>(current.size()), &trace->got);
        if (SUCCEEDED(trace->readResult)) trace->current.assign(current.data(), trace->got);
    }
    if (FAILED(trace->shiftResult) || trace->shifted != -count ||
        FAILED(trace->readResult) || trace->current != expected)
    {
        range->Release();
        return nullptr;
    }
    return range;
}

template<class Range>
HRESULT Replace(Range* range, TfEditCookie ec, const std::wstring& expected,
                const std::wstring& text)
{
    if (!range || expected.empty()) return E_INVALIDARG;
    std::vector<wchar_t> current(expected.size() + 1);
    ULONG got = 0;
    const HRESULT hr = range->GetText(ec, 0, current.data(),
                                     static_cast<ULONG>(current.size()), &got);
    if (FAILED(hr)) return hr;
    // A deferred recovery must not overwrite text the host or user changed.
    if (std::wstring(current.data(), got) != expected) return TF_E_DISCONNECTED;
    return range->SetText(ec, 0, text.c_str(), static_cast<LONG>(text.size()));
}
}
