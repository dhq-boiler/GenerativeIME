#include "displayattribute.h"
#include "displayattributesettings.h"
#include <oleauto.h>

// Default rendering for "input" (uncommitted / non-focused composition) text.
// White text on black background; user-customizable via display-attributes.ini.
const TF_DISPLAYATTRIBUTE CDisplayAttributeInfoInput::s_defaultAttribute =
{
    {TF_CT_COLORREF, RGB(255, 255, 255)}, // text color (white)
    {TF_CT_COLORREF, RGB(0, 0, 0)}, // background (black)
    TF_LS_NONE, // underline style
    FALSE, // underline boldness
    {TF_CT_NONE, 0}, // underline color
    TF_ATTR_INPUT // attribute info
};

CDisplayAttributeInfoInput::CDisplayAttributeInfoInput()
    : m_cRef(1)
{
    InterlockedIncrement(&g_cRefDll);
}

CDisplayAttributeInfoInput::~CDisplayAttributeInfoInput()
{
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CDisplayAttributeInfoInput::QueryInterface(REFIID riid, void** ppvObj)
{
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfDisplayAttributeInfo))
    {
        *ppvObj = static_cast<ITfDisplayAttributeInfo*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CDisplayAttributeInfoInput::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CDisplayAttributeInfoInput::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

STDMETHODIMP CDisplayAttributeInfoInput::GetGUID(GUID* pguid)
{
    if (!pguid) return E_INVALIDARG;
    *pguid = c_guidDisplayAttributeInput;
    return S_OK;
}

STDMETHODIMP CDisplayAttributeInfoInput::GetDescription(BSTR* pbstrDesc)
{
    if (!pbstrDesc) return E_INVALIDARG;
    *pbstrDesc = SysAllocString(L"GenerativeIME Display Attribute (Input)");
    return *pbstrDesc ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CDisplayAttributeInfoInput::GetAttributeInfo(TF_DISPLAYATTRIBUTE* ptfDisplayAttr)
{
    if (!ptfDisplayAttr) return E_INVALIDARG;
    *ptfDisplayAttr = displayattributesettings::LoadCached().input;
    return S_OK;
}

// User customization is intentionally unsupported; we always render with the default.
STDMETHODIMP CDisplayAttributeInfoInput::SetAttributeInfo(const TF_DISPLAYATTRIBUTE* /*ptfDisplayAttr*/)
{
    return E_NOTIMPL;
}

STDMETHODIMP CDisplayAttributeInfoInput::Reset()
{
    return S_OK;
}

// ---------------------------------------------------------------------------

// Active conversion segment (candidate dialog target): white text on blue
// background; user-customizable via display-attributes.ini.
const TF_DISPLAYATTRIBUTE CDisplayAttributeInfoBunsetsuFocus::s_defaultAttribute =
{
    {TF_CT_COLORREF, RGB(255, 255, 255)},
    {TF_CT_COLORREF, RGB(0, 102, 204)},
    TF_LS_NONE,
    FALSE,
    {TF_CT_NONE, 0},
    TF_ATTR_TARGET_CONVERTED
};

CDisplayAttributeInfoBunsetsuFocus::CDisplayAttributeInfoBunsetsuFocus()
    : m_cRef(1)
{
    InterlockedIncrement(&g_cRefDll);
}

CDisplayAttributeInfoBunsetsuFocus::~CDisplayAttributeInfoBunsetsuFocus()
{
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocus::QueryInterface(REFIID riid, void** ppvObj)
{
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfDisplayAttributeInfo))
    {
        *ppvObj = static_cast<ITfDisplayAttributeInfo*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CDisplayAttributeInfoBunsetsuFocus::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CDisplayAttributeInfoBunsetsuFocus::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocus::GetGUID(GUID* pguid)
{
    if (!pguid) return E_INVALIDARG;
    *pguid = c_guidDisplayAttributeBunsetsuFocus;
    return S_OK;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocus::GetDescription(BSTR* pbstrDesc)
{
    if (!pbstrDesc) return E_INVALIDARG;
    *pbstrDesc = SysAllocString(L"GenerativeIME Display Attribute (Bunsetsu Focus)");
    return *pbstrDesc ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocus::GetAttributeInfo(TF_DISPLAYATTRIBUTE* ptfDisplayAttr)
{
    if (!ptfDisplayAttr) return E_INVALIDARG;
    *ptfDisplayAttr = displayattributesettings::LoadCached().focus;
    return S_OK;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocus::SetAttributeInfo(const TF_DISPLAYATTRIBUTE* /*ptfDisplayAttr*/)
{
    return E_NOTIMPL;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocus::Reset()
{
    return S_OK;
}

// ---------------------------------------------------------------------------

CDisplayAttributeInfoBunsetsuFocusMulti::CDisplayAttributeInfoBunsetsuFocusMulti()
    : m_cRef(1)
{
    InterlockedIncrement(&g_cRefDll);
}

CDisplayAttributeInfoBunsetsuFocusMulti::~CDisplayAttributeInfoBunsetsuFocusMulti()
{
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocusMulti::QueryInterface(REFIID riid, void** ppvObj)
{
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfDisplayAttributeInfo))
    {
        *ppvObj = static_cast<ITfDisplayAttributeInfo*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CDisplayAttributeInfoBunsetsuFocusMulti::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CDisplayAttributeInfoBunsetsuFocusMulti::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocusMulti::GetGUID(GUID* pguid)
{
    if (!pguid) return E_INVALIDARG;
    *pguid = c_guidDisplayAttributeBunsetsuFocusMulti;
    return S_OK;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocusMulti::GetDescription(BSTR* pbstrDesc)
{
    if (!pbstrDesc) return E_INVALIDARG;
    *pbstrDesc = SysAllocString(L"GenerativeIME Display Attribute (Bunsetsu Focus Multi)");
    return *pbstrDesc ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocusMulti::GetAttributeInfo(TF_DISPLAYATTRIBUTE* ptfDisplayAttr)
{
    if (!ptfDisplayAttr) return E_INVALIDARG;
    *ptfDisplayAttr = displayattributesettings::LoadCached().focusMulti;
    return S_OK;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocusMulti::SetAttributeInfo(const TF_DISPLAYATTRIBUTE* /*ptfDisplayAttr*/)
{
    return E_NOTIMPL;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuFocusMulti::Reset()
{
    return S_OK;
}

// ---------------------------------------------------------------------------

CDisplayAttributeInfoBunsetsuSlot::CDisplayAttributeInfoBunsetsuSlot(size_t slotIndex)
    : m_cRef(1)
    , m_slotIndex(slotIndex % c_bunsetsuSlotCount)
{
    InterlockedIncrement(&g_cRefDll);
}

CDisplayAttributeInfoBunsetsuSlot::~CDisplayAttributeInfoBunsetsuSlot()
{
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuSlot::QueryInterface(REFIID riid, void** ppvObj)
{
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfDisplayAttributeInfo))
    {
        *ppvObj = static_cast<ITfDisplayAttributeInfo*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CDisplayAttributeInfoBunsetsuSlot::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CDisplayAttributeInfoBunsetsuSlot::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuSlot::GetGUID(GUID* pguid)
{
    if (!pguid) return E_INVALIDARG;
    *pguid = c_guidDisplayAttributeBunsetsuSlots[m_slotIndex];
    return S_OK;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuSlot::GetDescription(BSTR* pbstrDesc)
{
    if (!pbstrDesc) return E_INVALIDARG;
    wchar_t buf[64];
    swprintf_s(buf, L"GenerativeIME Display Attribute (Bunsetsu Slot %zu)", m_slotIndex + 1);
    *pbstrDesc = SysAllocString(buf);
    return *pbstrDesc ? S_OK : E_OUTOFMEMORY;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuSlot::GetAttributeInfo(TF_DISPLAYATTRIBUTE* ptfDisplayAttr)
{
    if (!ptfDisplayAttr) return E_INVALIDARG;
    const auto set = displayattributesettings::LoadCached();
    *ptfDisplayAttr = set.slots[m_slotIndex % displayattributesettings::kBunsetsuSlotCount];
    return S_OK;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuSlot::SetAttributeInfo(const TF_DISPLAYATTRIBUTE* /*ptfDisplayAttr*/)
{
    return E_NOTIMPL;
}

STDMETHODIMP CDisplayAttributeInfoBunsetsuSlot::Reset()
{
    return S_OK;
}

// ---------------------------------------------------------------------------

CEnumDisplayAttributeInfo::CEnumDisplayAttributeInfo()
    : m_cRef(1)
      , m_index(0)
{
    InterlockedIncrement(&g_cRefDll);
}

CEnumDisplayAttributeInfo::~CEnumDisplayAttributeInfo()
{
    InterlockedDecrement(&g_cRefDll);
}

STDMETHODIMP CEnumDisplayAttributeInfo::QueryInterface(REFIID riid, void** ppvObj)
{
    if (!ppvObj) return E_INVALIDARG;
    *ppvObj = nullptr;
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumTfDisplayAttributeInfo))
    {
        *ppvObj = static_cast<IEnumTfDisplayAttributeInfo*>(this);
        AddRef();
        return S_OK;
    }
    return E_NOINTERFACE;
}

STDMETHODIMP_(ULONG) CEnumDisplayAttributeInfo::AddRef()
{
    return InterlockedIncrement(&m_cRef);
}

STDMETHODIMP_(ULONG) CEnumDisplayAttributeInfo::Release()
{
    LONG c = InterlockedDecrement(&m_cRef);
    if (c == 0) delete this;
    return c;
}

STDMETHODIMP CEnumDisplayAttributeInfo::Clone(IEnumTfDisplayAttributeInfo** ppEnum)
{
    if (!ppEnum) return E_INVALIDARG;
    auto pClone = new CEnumDisplayAttributeInfo();
    if (!pClone) return E_OUTOFMEMORY;
    pClone->m_index = m_index;
    *ppEnum = pClone;
    return S_OK;
}

STDMETHODIMP CEnumDisplayAttributeInfo::Next(ULONG ulCount, ITfDisplayAttributeInfo** rgInfo, ULONG* pcFetched)
{
    if (ulCount > 0 && !rgInfo) return E_INVALIDARG;

    constexpr LONG kTotal = static_cast<LONG>(3 + c_bunsetsuSlotCount);
    ULONG fetched = 0;
    while (fetched < ulCount && m_index < kTotal)
    {
        ITfDisplayAttributeInfo* p = nullptr;
        if (m_index == 0)
            p = new CDisplayAttributeInfoInput();
        else if (m_index == 1)
            p = new CDisplayAttributeInfoBunsetsuFocus();
        else if (m_index == 2)
            p = new CDisplayAttributeInfoBunsetsuFocusMulti();
        else
            p = new CDisplayAttributeInfoBunsetsuSlot(static_cast<size_t>(m_index - 3));
        if (!p) return E_OUTOFMEMORY;
        rgInfo[fetched++] = p;
        m_index++;
    }

    if (pcFetched) *pcFetched = fetched;
    return (fetched == ulCount) ? S_OK : S_FALSE;
}

STDMETHODIMP CEnumDisplayAttributeInfo::Reset()
{
    m_index = 0;
    return S_OK;
}

STDMETHODIMP CEnumDisplayAttributeInfo::Skip(ULONG ulCount)
{
    constexpr LONG kTotal = static_cast<LONG>(3 + c_bunsetsuSlotCount);
    m_index += static_cast<LONG>(ulCount);
    if (m_index > kTotal) m_index = kTotal;
    return S_OK;
}
