#include <windows.h>
#include <unknwn.h>
#include <strsafe.h>

namespace {
HMODULE self;
HMODULE engine;
INIT_ONCE once = INIT_ONCE_STATIC_INIT;
BOOL CALLBACK LoadEngine(PINIT_ONCE, PVOID, PVOID*)
{
    wchar_t path[32768];
    DWORD n = GetModuleFileNameW(self, path, ARRAYSIZE(path));
    if (!n || n >= ARRAYSIZE(path)) { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    wchar_t* slash = wcsrchr(path, L'\\');
    if (!slash) { SetLastError(ERROR_BAD_PATHNAME); return FALSE; }
    if (FAILED(StringCchCopyW(slash + 1, ARRAYSIZE(path) - (slash + 1 - path), L"GenerativeIME.Tsf.dll")))
    { SetLastError(ERROR_INSUFFICIENT_BUFFER); return FALSE; }
    // Resolve dependencies beside the engine and in System32. Never modify
    // the host process's DLL search path, and never load under DllMain.
    engine = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    return engine != nullptr;
}
HRESULT EnsureEngine()
{
    if (!InitOnceExecuteOnce(&once, LoadEngine, nullptr, nullptr)) return HRESULT_FROM_WIN32(GetLastError());
    return S_OK;
}
}
BOOL WINAPI DllMain(HMODULE module, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) self = module;
    return TRUE;
}
extern "C" HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** value)
{
    if (!value) return E_POINTER;
    *value = nullptr;
    HRESULT hr = EnsureEngine();
    if (FAILED(hr)) return hr;
    auto fn = reinterpret_cast<HRESULT(WINAPI*)(REFCLSID, REFIID, void**)>(GetProcAddress(engine, "DllGetClassObject"));
    return fn ? fn(clsid, iid, value) : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}
// Core objects and asynchronous workers can outlive individual COM calls.
// Keep both modules resident until the host exits, avoiding unload races.
extern "C" HRESULT WINAPI DllCanUnloadNow() { return S_FALSE; }
extern "C" HRESULT WINAPI DllRegisterServer()
{
    HRESULT hr = EnsureEngine(); if (FAILED(hr)) return hr;
    auto fn = reinterpret_cast<HRESULT(WINAPI*)()>(GetProcAddress(engine, "DllRegisterServer"));
    return fn ? fn() : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}
extern "C" HRESULT WINAPI DllUnregisterServer()
{
    HRESULT hr = EnsureEngine(); if (FAILED(hr)) return hr;
    auto fn = reinterpret_cast<HRESULT(WINAPI*)()>(GetProcAddress(engine, "DllUnregisterServer"));
    return fn ? fn() : HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND);
}
