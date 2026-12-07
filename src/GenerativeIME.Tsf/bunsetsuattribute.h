#pragma once
#include <msctf.h>
#include <limits>
#include <type_traits>
#include <vector>

namespace bunsetsuattribute {

struct SegmentSpan
{
    ULONG start = 0;
    ULONG length = 0;
    TfGuidAtom atom = TF_INVALID_GUIDATOM;
};

template<class Property, class Range>
HRESULT SetAttributeOnRange(TfEditCookie ec, Property* pProp, Range* pRange, TfGuidAtom atom)
{
    if (!pProp || !pRange) return E_INVALIDARG;
    VARIANT v{};
    v.vt = VT_I4;
    v.lVal = static_cast<LONG>(atom);
    return pProp->SetValue(ec, pRange, &v);
}

// Clamp a sub-range so it stays strictly inside [pFull.start, pFull.end] even if
// a host ignores TF_HALTCOND. Returns true when the clamped range is non-empty.
template<class Range>
bool ClampSubRangeToFull(TfEditCookie ec, Range* pSub, Range* pFull)
{
    if (!pSub || !pFull) return false;
    LONG cmpStartVsEnd = 0;
    if (SUCCEEDED(pSub->CompareStart(ec, pFull, TF_ANCHOR_END, &cmpStartVsEnd)) && cmpStartVsEnd >= 0)
        return false;
    LONG cmpEndVsEnd = 0;
    if (SUCCEEDED(pSub->CompareEnd(ec, pFull, TF_ANCHOR_END, &cmpEndVsEnd)) && cmpEndVsEnd > 0)
    {
        if (FAILED(pSub->ShiftEndToRange(ec, pFull, TF_ANCHOR_END)))
            return false;
    }
    BOOL empty = TRUE;
    if (FAILED(pSub->IsEmpty(ec, &empty)) || empty)
        return false;
    return true;
}

// Split a composition range into up to three non-overlapping sub-ranges
// [0, focusedStart), [focusedStart, focusedStart + focusedLen),
// [focusedStart + focusedLen, compLen) and apply DisplayAttribute atoms.
// Never shifts past pFull's end anchor or stamps empty ranges.
template<class Range, class Property>
HRESULT Apply(
    TfEditCookie ec,
    Range* pFull,
    Property* pProp,
    ULONG focusedStart,
    ULONG focusedLen,
    TfGuidAtom inputAtom,
    TfGuidAtom focusAtom)
{
    if (!pFull || !pProp) return E_INVALIDARG;

    BOOL fullEmpty = TRUE;
    if (FAILED(pFull->IsEmpty(ec, &fullEmpty)) || fullEmpty)
        return S_OK;

    TF_HALTCOND haltEnd{};
    const TF_HALTCOND* pHaltEnd = nullptr;
    if constexpr (std::is_base_of_v<ITfRange, Range>)
    {
        haltEnd.pHaltRange = pFull;
        haltEnd.aHaltPos = TF_ANCHOR_END;
        haltEnd.dwFlags = 0;
        pHaltEnd = &haltEnd;
    }

    auto toLongClamped = [](ULONG v) -> LONG {
        const ULONG maxLong = static_cast<ULONG>((std::numeric_limits<LONG>::max)());
        return static_cast<LONG>(v > maxLong ? maxLong : v);
    };

    if (focusedStart > 0 && inputAtom != TF_INVALID_GUIDATOM)
    {
        Range* pPre = nullptr;
        if (SUCCEEDED(pFull->Clone(&pPre)) && pPre)
        {
            // Collapse to START before shifting END forward; otherwise ShiftEnd
            // extends past the composition's end anchor into document text.
            if (SUCCEEDED(pPre->Collapse(ec, TF_ANCHOR_START)))
            {
                LONG shifted = 0;
                pPre->ShiftEnd(ec, toLongClamped(focusedStart), &shifted, pHaltEnd);
                if (ClampSubRangeToFull(ec, pPre, pFull))
                    SetAttributeOnRange(ec, pProp, pPre, inputAtom);
            }
            pPre->Release();
        }
    }

    if (focusedLen > 0 && focusAtom != TF_INVALID_GUIDATOM)
    {
        Range* pFocused = nullptr;
        if (SUCCEEDED(pFull->Clone(&pFocused)) && pFocused)
        {
            LONG shifted = 0;
            if (focusedStart > 0)
                pFocused->ShiftStart(ec, toLongClamped(focusedStart), &shifted, pHaltEnd);
            if (SUCCEEDED(pFocused->Collapse(ec, TF_ANCHOR_START)))
            {
                pFocused->ShiftEnd(ec, toLongClamped(focusedLen), &shifted, pHaltEnd);
                if (ClampSubRangeToFull(ec, pFocused, pFull))
                    SetAttributeOnRange(ec, pProp, pFocused, focusAtom);
            }
            pFocused->Release();
        }
    }

    if (inputAtom != TF_INVALID_GUIDATOM)
    {
        const unsigned long long postOffsetU64 =
            static_cast<unsigned long long>(focusedStart) + static_cast<unsigned long long>(focusedLen);
        const ULONG postOffset = postOffsetU64 > static_cast<unsigned long long>((std::numeric_limits<LONG>::max)())
            ? static_cast<ULONG>((std::numeric_limits<LONG>::max)())
            : static_cast<ULONG>(postOffsetU64);

        Range* pPost = nullptr;
        if (SUCCEEDED(pFull->Clone(&pPost)) && pPost)
        {
            LONG shifted = 0;
            if (postOffset > 0)
                pPost->ShiftStart(ec, toLongClamped(postOffset), &shifted, pHaltEnd);
            if (ClampSubRangeToFull(ec, pPost, pFull))
                SetAttributeOnRange(ec, pProp, pPost, inputAtom);
            pPost->Release();
        }
    }

    return S_OK;
}

// Stamp an arbitrary list of non-overlapping [start, start + length) sub-ranges
// inside pFull with their respective DisplayAttribute atoms. Clamps every sub-range
// strictly within [pFull.start, pFull.end] and skips empty or invalid-atom spans.
template<class Range, class Property>
HRESULT ApplySegments(
    TfEditCookie ec,
    Range* pFull,
    Property* pProp,
    const std::vector<SegmentSpan>& segments)
{
    if (!pFull || !pProp) return E_INVALIDARG;

    BOOL fullEmpty = TRUE;
    if (FAILED(pFull->IsEmpty(ec, &fullEmpty)) || fullEmpty)
        return S_OK;

    TF_HALTCOND haltEnd{};
    const TF_HALTCOND* pHaltEnd = nullptr;
    if constexpr (std::is_base_of_v<ITfRange, Range>)
    {
        haltEnd.pHaltRange = pFull;
        haltEnd.aHaltPos = TF_ANCHOR_END;
        haltEnd.dwFlags = 0;
        pHaltEnd = &haltEnd;
    }

    auto toLongClamped = [](ULONG v) -> LONG {
        const ULONG maxLong = static_cast<ULONG>((std::numeric_limits<LONG>::max)());
        return static_cast<LONG>(v > maxLong ? maxLong : v);
    };

    for (const auto& seg : segments)
    {
        if (seg.length == 0 || seg.atom == TF_INVALID_GUIDATOM)
            continue;

        Range* pSub = nullptr;
        if (SUCCEEDED(pFull->Clone(&pSub)) && pSub)
        {
            LONG shifted = 0;
            if (seg.start > 0)
                pSub->ShiftStart(ec, toLongClamped(seg.start), &shifted, pHaltEnd);
            if (SUCCEEDED(pSub->Collapse(ec, TF_ANCHOR_START)))
            {
                pSub->ShiftEnd(ec, toLongClamped(seg.length), &shifted, pHaltEnd);
                if (ClampSubRangeToFull(ec, pSub, pFull))
                    SetAttributeOnRange(ec, pProp, pSub, seg.atom);
            }
            pSub->Release();
        }
    }

    return S_OK;
}

} // namespace bunsetsuattribute
