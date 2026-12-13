// version_proxy_selftest.cpp - loads the built version.dll proxy (default: ..\out\perf\version.dll next to this exe's
// folder, or argv[1]) into this ordinary process and checks that it is a pure pass-through here:
//   * export table: the 17 names of %SystemRoot%\System32\version.dll with the same ordinals (1..17) + the 2 Swiftcast
//     C exports; all 17 resolve with GetProcAddress
//   * the first calls come from 8 threads at once (lazy InitOnce load of the system DLL)
//   * GetFileVersionInfoSize[Ex]W/A, GetFileVersionInfo[Ex]W/A, VerQueryValueW/A, VerLanguageNameW/A, VerFindFileW/A
//     (8 arguments: 4 on the stack) through the proxy return exactly what the system DLL returns, for the retail and the
//     bench ffxiv_dx11.exe, this exe, kernel32.dll and a missing file (last error compared too)
//   * no thread was started by DllMain (host is not ffxiv_dx11.exe), the status export says "nothing resolved"
// The game files are only opened for reading by the version API (GetFileVersionInfo*).
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <string>
#include <vector>
#include <atomic>
#include "test_common_min.h"

static int g_fail;
static void check(bool ok, const char* fmt, ...)
{
    char b[600];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    printf("  %-110s %s\n", b, ok ? "ok" : "FAIL");
    if (!ok) ++g_fail;
}

static const char* const kNames[17] = {
    "GetFileVersionInfoA", "GetFileVersionInfoByHandle", "GetFileVersionInfoExA", "GetFileVersionInfoExW", "GetFileVersionInfoSizeA",
    "GetFileVersionInfoSizeExA", "GetFileVersionInfoSizeExW", "GetFileVersionInfoSizeW", "GetFileVersionInfoW", "VerFindFileA", "VerFindFileW",
    "VerInstallFileA", "VerInstallFileW", "VerLanguageNameA", "VerLanguageNameW", "VerQueryValueA", "VerQueryValueW"};

// threads of this process whose start address lies in [lo, hi) (all threads when lo == hi == 0). The loader's own
// parallel-load workers (ntdll) are not counted against the proxy: only a start address inside the proxy is.
static int thread_count(const uint8_t* lo = nullptr, const uint8_t* hi = nullptr)
{
    typedef LONG(NTAPI* PFN_NtQIT)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static const auto qit = (PFN_NtQIT)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = {sizeof(te)};
    int n = 0;
    if (Thread32First(s, &te)) do {
        if (te.th32OwnerProcessID != GetCurrentProcessId()) continue;
        if (!lo) { ++n; continue; }
        HANDLE t = OpenThread(THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        void* start = nullptr;
        if (t) { qit(t, 9 /* ThreadQuerySetWin32StartAddress */, &start, sizeof(start), nullptr); CloseHandle(t); }
        if ((const uint8_t*)start >= lo && (const uint8_t*)start < hi) ++n;
    } while (Thread32Next(s, &te));
    CloseHandle(s);
    return n;
}

// export directory of a loaded module: name -> ordinal
static std::vector<std::pair<std::string, WORD>> exports_of(HMODULE m)
{
    std::vector<std::pair<std::string, WORD>> v;
    auto b = (const uint8_t*)m;
    auto nt = (const IMAGE_NT_HEADERS64*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    auto e = (const IMAGE_EXPORT_DIRECTORY*)(b + d.VirtualAddress);
    auto names = (const DWORD*)(b + e->AddressOfNames);
    auto ords = (const WORD*)(b + e->AddressOfNameOrdinals);
    for (DWORD i = 0; i < e->NumberOfNames; ++i) v.push_back({(const char*)(b + names[i]), (WORD)(ords[i] + e->Base)});
    return v;
}

template <class F> static F P(HMODULE m, const char* n) { return (F)GetProcAddress(m, n); }

typedef DWORD(WINAPI* SizeW)(LPCWSTR, LPDWORD);
typedef DWORD(WINAPI* SizeA)(LPCSTR, LPDWORD);
typedef DWORD(WINAPI* SizeExW)(DWORD, LPCWSTR, LPDWORD);
typedef DWORD(WINAPI* SizeExA)(DWORD, LPCSTR, LPDWORD);
typedef BOOL(WINAPI* InfoW)(LPCWSTR, DWORD, DWORD, LPVOID);
typedef BOOL(WINAPI* InfoA)(LPCSTR, DWORD, DWORD, LPVOID);
typedef BOOL(WINAPI* InfoExW)(DWORD, LPCWSTR, DWORD, DWORD, LPVOID);
typedef BOOL(WINAPI* InfoExA)(DWORD, LPCSTR, DWORD, DWORD, LPVOID);
typedef BOOL(WINAPI* QueryW)(LPCVOID, LPCWSTR, LPVOID*, PUINT);
typedef BOOL(WINAPI* QueryA)(LPCVOID, LPCSTR, LPVOID*, PUINT);
typedef DWORD(WINAPI* LangW)(DWORD, LPWSTR, DWORD);
typedef DWORD(WINAPI* LangA)(DWORD, LPSTR, DWORD);
typedef DWORD(WINAPI* FindW)(DWORD, LPCWSTR, LPCWSTR, LPCWSTR, LPWSTR, PUINT, LPWSTR, PUINT);
typedef DWORD(WINAPI* FindA)(DWORD, LPCSTR, LPCSTR, LPCSTR, LPSTR, PUINT, LPSTR, PUINT);

struct Ver { DWORD size = 0, err = 0; std::vector<uint8_t> data; BOOL ok = FALSE; std::wstring fileVersion, product; VS_FIXEDFILEINFO ffi = {}; };

static Ver query_w(HMODULE m, const wchar_t* path)
{
    Ver v;
    DWORD h = 0;
    SetLastError(0xDEAD);
    v.size = P<SizeW>(m, "GetFileVersionInfoSizeW")(path, &h);
    v.err = GetLastError();
    if (!v.size) return v;
    v.data.assign(v.size, 0xCD);
    v.ok = P<InfoW>(m, "GetFileVersionInfoW")(path, 0, v.size, v.data.data());
    if (!v.ok) return v;
    VS_FIXEDFILEINFO* f = nullptr; UINT n = 0;
    if (P<QueryW>(m, "VerQueryValueW")(v.data.data(), L"\\", (LPVOID*)&f, &n) && f && n >= sizeof(*f)) v.ffi = *f;
    struct LC { WORD l, c; }* tr = nullptr;
    if (P<QueryW>(m, "VerQueryValueW")(v.data.data(), L"\\VarFileInfo\\Translation", (LPVOID*)&tr, &n) && tr && n >= 4) {
        wchar_t key[128]; wchar_t* s = nullptr; UINT sl = 0;
        swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileVersion", tr->l, tr->c);
        if (P<QueryW>(m, "VerQueryValueW")(v.data.data(), key, (LPVOID*)&s, &sl) && s) v.fileVersion = s;
        swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\ProductName", tr->l, tr->c);
        if (P<QueryW>(m, "VerQueryValueW")(v.data.data(), key, (LPVOID*)&s, &sl) && s) v.product = s;
    }
    return v;
}

static bool same(const Ver& a, const Ver& b)
{
    return a.size == b.size && a.err == b.err && a.ok == b.ok && a.data == b.data && !memcmp(&a.ffi, &b.ffi, sizeof(a.ffi)) &&
           a.fileVersion == b.fileVersion && a.product == b.product;
}

static int run_dinput8_test(const std::wstring& proxyPath)
{
    static const char* const kDiNames[6] = {
        "DirectInput8Create", "DllCanUnloadNow", "DllGetClassObject",
        "DllRegisterServer", "DllUnregisterServer", "GetdfDIJoystick"
    };
    wchar_t sys[MAX_PATH]; GetSystemDirectoryW(sys, MAX_PATH);
    const std::wstring sysPath = std::wstring(sys) + L"\\dinput8.dll";
    printf("dinput8 proxy self-test: %ls\n", proxyPath.c_str());
    check(GetModuleHandleW(L"dinput8.dll") == nullptr, "no dinput8.dll in this process before the test");

    const int threads0 = thread_count();
    HMODULE px = LoadLibraryW(proxyPath.c_str());
    if (!px) { printf("LoadLibraryW failed (%lu)\n", GetLastError()); return 2; }
    wchar_t got[MAX_PATH]; GetModuleFileNameW(px, got, MAX_PATH);
    check(_wcsicmp(got, proxyPath.c_str()) == 0 || wcsstr(got, L"\\out\\perf\\") || wcsstr(got, L"\\out\\verify\\"), "loaded the proxy: %ls", got);
    check(GetModuleHandleW(sysPath.c_str()) == nullptr, "DllMain did not load the system dinput8.dll");
    Sleep(200);
    const uint8_t* lo = (const uint8_t*)px;
    const uint8_t* hi = lo + ((const IMAGE_NT_HEADERS64*)(lo + ((const IMAGE_DOS_HEADER*)lo)->e_lfanew))->OptionalHeader.SizeOfImage;
    const int threads1 = thread_count(), ours1 = thread_count(lo, hi);
    check(ours1 == 0, "DllMain started no thread in a non-game host (threads %d -> %d, started in proxy: %d)", threads0, threads1, ours1);

    for (int i = 0; i < 6; ++i) check(GetProcAddress(px, kDiNames[i]) != nullptr, "GetProcAddress(proxy, %s)", kDiNames[i]);
    auto st = P<int(__cdecl*)(char*, int)>(px, "swiftcast_get_status");
    auto sf = P<int(__cdecl*)(const char*, int)>(px, "swiftcast_set_feature");
    check(st && sf, "swiftcast_get_status / swiftcast_set_feature exported");

    // 8 concurrent first calls to GetdfDIJoystick (lazy LoadLibraryW of System32\dinput8.dll)
    typedef LPCVOID(WINAPI* PFN_Joy)();
    std::atomic<int> go{0};
    LPCVOID joys[8] = {};
    struct DiArg { HMODULE m; std::atomic<int>* go; LPCVOID* out; } args[8];
    HANDLE th[8];
    for (int i = 0; i < 8; ++i) {
        args[i] = {px, &go, &joys[i]};
        th[i] = CreateThread(nullptr, 0, [](void* p) -> DWORD {
            DiArg* a = (DiArg*)p;
            while (!a->go->load()) YieldProcessor();
            *a->out = P<PFN_Joy>(a->m, "GetdfDIJoystick")();
            return 0;
        }, &args[i], 0, nullptr);
    }
    go = 1;
    WaitForMultipleObjects(8, th, TRUE, 10000);
    for (HANDLE h : th) CloseHandle(h);

    HMODULE sysm = GetModuleHandleW(sysPath.c_str());
    check(sysm != nullptr && sysm != px, "system dinput8.dll loaded on first call (%p), not proxy (%p)", (void*)sysm, (void*)px);
    if (!sysm) { FreeLibrary(px); return 1; }
    const LPCVOID sysJoy = P<PFN_Joy>(sysm, "GetdfDIJoystick")();
    bool joyOk = sysJoy != nullptr;
    for (int i = 0; i < 8; ++i) joyOk = joyOk && joys[i] == sysJoy;
    check(joyOk, "8 concurrent GetdfDIJoystick calls match System32 (%p)", sysJoy);

    typedef HRESULT(WINAPI* PFN_CanUnload)();
    const HRESULT cuPx = P<PFN_CanUnload>(px, "DllCanUnloadNow")();
    const HRESULT cuSys = P<PFN_CanUnload>(sysm, "DllCanUnloadNow")();
    check(cuPx == cuSys, "DllCanUnloadNow forwarded cleanly (hr=0x%08X == 0x%08X)", (unsigned)cuPx, (unsigned)cuSys);

    char js[8192] = {};
    const int n = st ? st(js, sizeof(js)) : 0;
    check(n > 0 && strstr(js, "\"resolved\": 0") != nullptr, "swiftcast_get_status: %d bytes, nothing resolved in this host", n);
    check(sf && sf("q40", 1) == 0 && sf("no_such_feature", 1) == -1, "swiftcast_set_feature: not installed -> 0, unknown key -> -1");

    const int ours2 = thread_count(lo, hi);
    check(ours2 == 0, "no thread of the proxy running (%d)", ours2);
    check(FreeLibrary(px) != 0, "FreeLibrary(proxy)");
    printf("\ndinput8 proxy self-test: %s (%d failed checks)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    wchar_t dir[MAX_PATH]; GetModuleFileNameW(nullptr, dir, MAX_PATH); *wcsrchr(dir, L'\\') = 0;
    bool dinput8Mode = false;
    std::wstring proxyPath;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--dinput8") == 0) dinput8Mode = true;
        else proxyPath = argv[i];
    }
    if (proxyPath.empty()) proxyPath = std::wstring(dir) + (dinput8Mode ? L"\\perf\\dinput8.dll" : L"\\perf\\version.dll");
    if (dinput8Mode) return run_dinput8_test(proxyPath);

    wchar_t sys[MAX_PATH]; GetSystemDirectoryW(sys, MAX_PATH);
    const std::wstring sysPath = std::wstring(sys) + L"\\version.dll";
    const std::wstring k32 = std::wstring(sys) + L"\\kernel32.dll";
    const wchar_t* retailExe = swiftcast_retail_exe();
    const wchar_t* benchExe = swiftcast_bench_exe();
    const bool hasRetail = GetFileAttributesW(retailExe) != INVALID_FILE_ATTRIBUTES;
    const bool hasBench = GetFileAttributesW(benchExe) != INVALID_FILE_ATTRIBUTES;
    const wchar_t* primaryW = hasRetail ? retailExe : k32.c_str();
    printf("version proxy self-test: %ls\n", proxyPath.c_str());
    check(GetModuleHandleW(L"version.dll") == nullptr, "no version.dll in this process before the test");

    const int threads0 = thread_count();
    HMODULE px = LoadLibraryW(proxyPath.c_str());
    if (!px) { printf("LoadLibraryW failed (%lu)\n", GetLastError()); return 2; }
    wchar_t got[MAX_PATH]; GetModuleFileNameW(px, got, MAX_PATH);
    check(_wcsicmp(got, proxyPath.c_str()) == 0 || wcsstr(got, L"\\out\\perf\\") || wcsstr(got, L"\\out\\verify\\"), "loaded the proxy: %ls", got);
    check(GetModuleHandleW(sysPath.c_str()) == nullptr, "DllMain did not load the system version.dll");
    Sleep(200);
    const uint8_t* lo = (const uint8_t*)px;
    const uint8_t* hi = lo + ((const IMAGE_NT_HEADERS64*)(lo + ((const IMAGE_DOS_HEADER*)lo)->e_lfanew))->OptionalHeader.SizeOfImage;
    const int threads1 = thread_count(), ours1 = thread_count(lo, hi);
    check(ours1 == 0, "DllMain started no thread in a non-game host (threads %d -> %d, started in the proxy: %d)", threads0, threads1, ours1);

    // export table vs System32 (read from the files' export directories once both are loaded)
    for (int i = 0; i < 17; ++i) check(GetProcAddress(px, kNames[i]) != nullptr, "GetProcAddress(proxy, %s)", kNames[i]);
    auto st = P<int(__cdecl*)(char*, int)>(px, "swiftcast_get_status");
    auto sf = P<int(__cdecl*)(const char*, int)>(px, "swiftcast_set_feature");
    check(st && sf, "swiftcast_get_status / swiftcast_set_feature exported");

    // first calls: 8 threads at once
    std::atomic<int> go{0}; DWORD sizes[8] = {};
    struct Arg { HMODULE m; std::atomic<int>* go; DWORD* out; const wchar_t* path; } args[8];
    HANDLE th[8];
    for (int i = 0; i < 8; ++i) {
        args[i] = {px, &go, &sizes[i], primaryW};
        th[i] = CreateThread(nullptr, 0, [](void* p) -> DWORD {
            Arg* a = (Arg*)p;
            while (!a->go->load()) YieldProcessor();
            DWORD h; *a->out = P<SizeW>(a->m, "GetFileVersionInfoSizeW")(a->path, &h);
            return 0;
        }, &args[i], 0, nullptr);
    }
    go = 1;
    WaitForMultipleObjects(8, th, TRUE, 10000);
    for (HANDLE h : th) CloseHandle(h);
    bool allSame = sizes[0] != 0;
    for (int i = 1; i < 8; ++i) allSame = allSame && sizes[i] == sizes[0];
    check(allSame, "8 concurrent first calls of GetFileVersionInfoSizeW (lazy load): all %lu", sizes[0]);
    HMODULE sysm = GetModuleHandleW(sysPath.c_str());
    check(sysm != nullptr && sysm != px, "system version.dll loaded on the first call (%p), not the proxy (%p)", (void*)sysm, (void*)px);
    if (!sysm) return 1;
    {
        auto pe = exports_of(px), se = exports_of(sysm);
        int match = 0;
        for (auto& s : se)
            for (auto& p : pe) if (p.first == s.first && p.second == s.second) { ++match; break; }
        check(se.size() == 17 && match == 17, "export names + ordinals: %d/%zu of System32 version.dll matched (proxy exports %zu)", match, se.size(), pe.size());
    }

    // results: proxy vs system
    char modA[MAX_PATH]; GetSystemDirectoryA(modA, MAX_PATH); strcat_s(modA, "\\kernel32.dll");   // ANSI path with a version resource
    wchar_t modW[MAX_PATH]; GetModuleFileNameW(nullptr, modW, MAX_PATH);
    std::vector<const wchar_t*> files;
    if (hasRetail) files.push_back(retailExe);
    if (hasBench) files.push_back(benchExe);
    files.push_back(modW);
    files.push_back(k32.c_str());
    files.push_back(L"C:\\does\\not\\exist\\ffxiv_dx11.exe");
    for (const wchar_t* f : files) {
        const Ver a = query_w(px, f), b = query_w(sysm, f);
        check(same(a, b), "W: %-70ls size %lu err %lu FileVersion '%ls'", f, a.size, a.err, a.fileVersion.c_str());
    }
    if (hasRetail) {
        const Ver a = query_w(px, retailExe);
        printf("    retail ffxiv_dx11.exe: FileVersion '%ls', ProductName '%ls', fixed %u.%u.%u.%u\n", a.fileVersion.c_str(), a.product.c_str(),
               HIWORD(a.ffi.dwFileVersionMS), LOWORD(a.ffi.dwFileVersionMS), HIWORD(a.ffi.dwFileVersionLS), LOWORD(a.ffi.dwFileVersionLS));
    }
    // A + Ex variants on ANSI / Wide paths
    {
        DWORD h1 = 0, h2 = 0;
        const DWORD s1 = P<SizeA>(px, "GetFileVersionInfoSizeA")(modA, &h1), s2 = P<SizeA>(sysm, "GetFileVersionInfoSizeA")(modA, &h2);
        std::vector<uint8_t> d1(s1 + 16, 0xAB), d2(s2 + 16, 0xAB);
        const BOOL r1 = P<InfoA>(px, "GetFileVersionInfoA")(modA, 0, s1, d1.data()), r2 = P<InfoA>(sysm, "GetFileVersionInfoA")(modA, 0, s2, d2.data());
        char* v1 = nullptr; char* v2 = nullptr; UINT n1 = 0, n2 = 0;
        P<QueryA>(px, "VerQueryValueA")(d1.data(), "\\VarFileInfo\\Translation", (LPVOID*)&v1, &n1);
        P<QueryA>(sysm, "VerQueryValueA")(d2.data(), "\\VarFileInfo\\Translation", (LPVOID*)&v2, &n2);
        check(s1 && s1 == s2 && r1 && r1 == r2 && d1 == d2 && n1 == n2 && v1 && v2 && (v1 - (char*)d1.data()) == (v2 - (char*)d2.data()),
              "A: GetFileVersionInfoSizeA / GetFileVersionInfoA / VerQueryValueA on %s: size %lu, identical", modA, s1);

        DWORD exa1 = 0, exa2 = 0;
        const DWORD sa1 = P<SizeExA>(px, "GetFileVersionInfoSizeExA")(FILE_VER_GET_NEUTRAL, modA, &exa1);
        const DWORD sa2 = P<SizeExA>(sysm, "GetFileVersionInfoSizeExA")(FILE_VER_GET_NEUTRAL, modA, &exa2);
        std::vector<uint8_t> ba1(sa1, 0), ba2(sa2, 0);
        const BOOL ra1 = P<InfoExA>(px, "GetFileVersionInfoExA")(FILE_VER_GET_NEUTRAL, modA, 0, sa1, ba1.data());
        const BOOL ra2 = P<InfoExA>(sysm, "GetFileVersionInfoExA")(FILE_VER_GET_NEUTRAL, modA, 0, sa2, ba2.data());
        check(sa1 && sa1 == sa2 && ra1 && ra1 == ra2 && ba1 == ba2,
              "ExA: GetFileVersionInfoSizeExA / GetFileVersionInfoExA on %s: size %lu, identical", modA, sa1);

        DWORD e1 = 0, e2 = 0;
        const DWORD x1 = P<SizeExW>(px, "GetFileVersionInfoSizeExW")(FILE_VER_GET_NEUTRAL, primaryW, &e1);
        const DWORD x2 = P<SizeExW>(sysm, "GetFileVersionInfoSizeExW")(FILE_VER_GET_NEUTRAL, primaryW, &e2);
        std::vector<uint8_t> y1(x1, 0), y2(x2, 0);
        const BOOL z1 = P<InfoExW>(px, "GetFileVersionInfoExW")(FILE_VER_GET_NEUTRAL, primaryW, 0, x1, y1.data());
        const BOOL z2 = P<InfoExW>(sysm, "GetFileVersionInfoExW")(FILE_VER_GET_NEUTRAL, primaryW, 0, x2, y2.data());
        check(x1 && x1 == x2 && z1 == z2 && y1 == y2, "ExW: GetFileVersionInfoSizeExW / GetFileVersionInfoExW (FILE_VER_GET_NEUTRAL): size %lu, identical", x1);
    }
    // VerLanguageName (KERNEL32 forwarders in the system DLL)
    {
        wchar_t a[128] = {}, b[128] = {}; char c[128] = {}, d[128] = {};
        const DWORD n1 = P<LangW>(px, "VerLanguageNameW")(0x0412, a, 128), n2 = P<LangW>(sysm, "VerLanguageNameW")(0x0412, b, 128);
        const DWORD n3 = P<LangA>(px, "VerLanguageNameA")(0x0409, c, 128), n4 = P<LangA>(sysm, "VerLanguageNameA")(0x0409, d, 128);
        check(n1 == n2 && !wcscmp(a, b) && n3 == n4 && !strcmp(c, d), "VerLanguageNameW(0x0412) / VerLanguageNameA(0x0409): identical (%lu / %lu chars)", n1, n3);
    }
    // VerFindFile: 8 arguments (4 on the stack), no side effects
    {
        wchar_t cur1[MAX_PATH] = {}, dst1[MAX_PATH] = {}, cur2[MAX_PATH] = {}, dst2[MAX_PATH] = {};
        UINT cl1 = MAX_PATH, dl1 = MAX_PATH, cl2 = MAX_PATH, dl2 = MAX_PATH;
        const DWORD f1 = P<FindW>(px, "VerFindFileW")(0, L"kernel32.dll", nullptr, sys, cur1, &cl1, dst1, &dl1);
        const DWORD f2 = P<FindW>(sysm, "VerFindFileW")(0, L"kernel32.dll", nullptr, sys, cur2, &cl2, dst2, &dl2);
        char ca[MAX_PATH] = {}, da[MAX_PATH] = {}, cb[MAX_PATH] = {}, db[MAX_PATH] = {};
        UINT a1 = MAX_PATH, a2 = MAX_PATH, b1 = MAX_PATH, b2 = MAX_PATH;
        const DWORD g1 = P<FindA>(px, "VerFindFileA")(VFFF_ISSHAREDFILE, "version.dll", nullptr, "C:\\", ca, &a1, da, &a2);
        const DWORD g2 = P<FindA>(sysm, "VerFindFileA")(VFFF_ISSHAREDFILE, "version.dll", nullptr, "C:\\", cb, &b1, db, &b2);
        check(f1 == f2 && cl1 == cl2 && dl1 == dl2 && !wcscmp(cur1, cur2) && !wcscmp(dst1, dst2) && g1 == g2 && a1 == b1 && a2 == b2 && !strcmp(ca, cb) &&
              !strcmp(da, db), "VerFindFileW / VerFindFileA (8 arguments, 4 on the stack): identical (cur '%ls', dest '%ls')", cur1, dst1);
    }
    // the status export in a non-game host
    {
        char js[8192] = {};
        const int n = st ? st(js, sizeof(js)) : 0;
        check(n > 0 && strstr(js, "\"resolved\": 0") != nullptr, "swiftcast_get_status: %d bytes, nothing resolved in this host", n);
        check(sf && sf("q40", 1) == 0 && sf("no_such_feature", 1) == -1, "swiftcast_set_feature: not installed -> 0, unknown key -> -1");
    }
    const int ours2 = thread_count(lo, hi);
    check(ours2 == 0, "no thread of the proxy running (%d)", ours2);
    check(FreeLibrary(px) != 0, "FreeLibrary(proxy)");
    printf("\nversion proxy self-test: %s (%d failed checks)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
