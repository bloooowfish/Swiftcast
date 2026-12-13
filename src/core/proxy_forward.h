// core/proxy_forward.h - lazy System32 forwarding for version.dll or dinput8.dll.
#pragma once

#ifdef SWIFTCAST_PROXY_VERSION
#include "../version_proxy.h"
#else
static std::atomic<HMODULE> g_real{nullptr};
static FARPROC real_proc(const char* name)
{
    HMODULE h = g_real.load();
    if (!h) {
        wchar_t p[MAX_PATH];
        UINT n = GetSystemDirectoryW(p, MAX_PATH);
        if (n == 0 || n > MAX_PATH - 16) return nullptr;
        wcscat_s(p, L"\\dinput8.dll");
        h = LoadLibraryW(p);
        if (h == g_self) { FreeLibrary(h); h = nullptr; }
        HMODULE expected = nullptr;
        if (!g_real.compare_exchange_strong(expected, h)) { if (h) FreeLibrary(h); h = expected; }
    }
    return h ? GetProcAddress(h, name) : nullptr;
}
extern "C" HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE hinst, DWORD ver, REFIID riid, LPVOID* out, LPUNKNOWN outer)
{
    auto f = (HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN))real_proc("DirectInput8Create");
    return f ? f(hinst, ver, riid, out, outer) : E_FAIL;
}
extern "C" HRESULT WINAPI Proxy_DllCanUnloadNow()
{
    auto f = (HRESULT(WINAPI*)())real_proc("DllCanUnloadNow");
    return f ? f() : S_FALSE;
}
extern "C" HRESULT WINAPI Proxy_DllGetClassObject(REFCLSID c, REFIID r, LPVOID* o)
{
    auto f = (HRESULT(WINAPI*)(REFCLSID, REFIID, LPVOID*))real_proc("DllGetClassObject");
    return f ? f(c, r, o) : CLASS_E_CLASSNOTAVAILABLE;
}
extern "C" HRESULT WINAPI Proxy_DllRegisterServer()
{
    auto f = (HRESULT(WINAPI*)())real_proc("DllRegisterServer");
    return f ? f() : E_FAIL;
}
extern "C" HRESULT WINAPI Proxy_DllUnregisterServer()
{
    auto f = (HRESULT(WINAPI*)())real_proc("DllUnregisterServer");
    return f ? f() : E_FAIL;
}
extern "C" LPCVOID WINAPI Proxy_GetdfDIJoystick()
{
    auto f = (LPCVOID(WINAPI*)())real_proc("GetdfDIJoystick");
    return f ? f() : nullptr;
}
#endif  // SWIFTCAST_PROXY_VERSION
