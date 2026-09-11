#include <windows.h>
#include <msctf.h>
#include <cstdio>
int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) return 2;
    HMODULE dll = LoadLibraryExW(argv[1], nullptr, 0);
    if (!dll) { std::printf("LoadLibrary failed: %lu\n", GetLastError()); return 1; }
    auto create = reinterpret_cast<HRESULT(WINAPI*)(REFCLSID, REFIID, void**)>(GetProcAddress(dll, "DllGetClassObject"));
    const CLSID clsid = {0xd256c881,0x4b4f,0x4b8e,{0xbb,0xd6,0xe4,0x90,0xbe,0xdc,0x85,0xd9}};
    IClassFactory* factory = nullptr;
    HRESULT hr = create(clsid, IID_IClassFactory, reinterpret_cast<void**>(&factory));
    if (FAILED(hr)) { std::printf("DllGetClassObject failed: 0x%08lX\n", hr); FreeLibrary(dll); return 1; }
    ITfTextInputProcessorEx* ex = nullptr;
    hr = factory->CreateInstance(nullptr, __uuidof(ITfTextInputProcessorEx), reinterpret_cast<void**>(&ex));
    factory->Release();
    std::printf("Create ITfTextInputProcessorEx: 0x%08lX\n", hr);
    if (FAILED(hr)) { FreeLibrary(dll); return 1; }
    ITfTextInputProcessor* legacy = nullptr;
    hr = ex->QueryInterface(__uuidof(ITfTextInputProcessor), reinterpret_cast<void**>(&legacy));
    IUnknown *a = nullptr, *b = nullptr;
    ex->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(&a));
    if (legacy) legacy->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(&b));
    bool ok = SUCCEEDED(hr) && a && a == b;
    if (a) a->Release(); if (b) b->Release(); if (legacy) legacy->Release(); ex->Release();
    FreeLibrary(dll);
    std::printf("Legacy interface / COM identity: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
