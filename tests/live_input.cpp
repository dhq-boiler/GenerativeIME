#include "../src/GenerativeIME.Tsf/textservice.cpp"
#include <wrl/client.h>

#ifndef GENERATIVEIME_TEST_STORE
#error This host requires an isolated learning store
#endif

using Microsoft::WRL::ComPtr;
struct FkeyConversionTest
{
    CTextService* service = new CTextService();
    ComPtr<ITfThreadMgr> manager;
    ComPtr<ITfContext> context;

    HRESULT Attach()
    {
        // A separate TSF registration would also intercept keystrokes in other applications.
        HRESULT hr = CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER,
                                      IID_PPV_ARGS(&manager));
        if (FAILED(hr)) return hr;
        hr = manager->Activate(&service->m_tfClientId);
        if (FAILED(hr)) return hr;
        ComPtr<ITfDocumentMgr> document;
        hr = manager->GetFocus(&document);
        if (FAILED(hr) || !document) return E_HANDLE;
        hr = document->GetTop(&context);
        if (FAILED(hr) || !context) return E_NOINTERFACE;
        service->m_pCandWnd = new CCandidateWindow();
        hr = service->m_pCandWnd->Create();
        if (FAILED(hr)) return hr;
        return service->InitMessageWindow();
    }
    HRESULT Send(UINT key)
    {
        BOOL eaten = FALSE;
        const HRESULT hr = service->OnKeyDown(context.Get(), key, 1, &eaten);
        return FAILED(hr) ? hr : eaten ? S_OK : S_FALSE;
    }
};

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) g_hInst = module;
    return TRUE;
}

extern "C" __declspec(dllexport) HRESULT LiveKey(UINT key)
{
    static auto* host = new FkeyConversionTest();
    return key ? host->Send(key) : host->Attach();
}
