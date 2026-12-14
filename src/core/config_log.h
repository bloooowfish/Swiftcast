// core/config_log.h - build macros, Config, INI loading, thread-safe logging, CPUID helpers, and shared VERIFY stats.
#pragma once

#ifndef SWIFTCAST_VERSION
#define SWIFTCAST_VERSION "1.0.2" // x-release-please-version
#endif
#ifdef SWIFTCAST_PROXY_VERSION
#define PROXY_DLL_NAME "version"
#else
#define PROXY_DLL_NAME "dinput8"
#endif
#ifndef SOURCE_HASH
#define SOURCE_HASH "dev"
#endif
#ifdef VERIFY_EQUIVALENCE
#define BUILD_KIND "verify"
#else
#define BUILD_KIND "perf"
#endif

#include "feature_list.h"

// Runtime features (generated from SWIFTCAST_FEATURES in core/feature_list.h).
#define SWIFTCAST_FEAT_ENUM(E, ...) E,
enum Feat { SWIFTCAST_FEATURES(SWIFTCAST_FEAT_ENUM) F_COUNT };
#undef SWIFTCAST_FEAT_ENUM

struct FeatInfo { const char* key; aob::Target target, depTarget; uint8_t iniOnVal, uiGroup, uiOrder; };
#define SWIFTCAST_FEAT_INFO(E, fld, key, tgt, dep, iniOn, grp, ord, ops) {key, aob::tgt, aob::dep, iniOn, grp, ord},
static const FeatInfo kFeat[F_COUNT] = { SWIFTCAST_FEATURES(SWIFTCAST_FEAT_INFO) };
#undef SWIFTCAST_FEAT_INFO

struct CpuCaps { bool ssse3, sse41, avx, avx2; };

// ------------------------------------------------------------------------------------------------
// Configuration & logging
// ------------------------------------------------------------------------------------------------
struct Config {
    wchar_t iniPath[MAX_PATH];
    wchar_t logDir[MAX_PATH];
    union {
        int feat[F_COUNT];
        struct {
#define SWIFTCAST_CFG_FIELD(E, fld, ...) int fld;
            SWIFTCAST_FEATURES(SWIFTCAST_CFG_FIELD)
#undef SWIFTCAST_CFG_FIELD
        };
    };
    int occlAvx, ptDist, ptLines, pcbSkipZero;
    int flip, flipTearing, flipBuffers, flipRebind, maxLatency;
    int ui;                                                                  // ui_tray: tray icon + control window
    int uiToast;                                                             // ui_toast: startup & hotkey toast popups (default 1)
    int statsSec;
    long long verifyMaxCalls;
    int verifyLogMax;
    int firstRun;                                                            // swiftcast.ini was missing at startup (defaults written)
};
struct ConfigFeatMirror {
#define SWIFTCAST_CFG_FIELD(E, fld, ...) int fld;
    SWIFTCAST_FEATURES(SWIFTCAST_CFG_FIELD)
#undef SWIFTCAST_CFG_FIELD
};
static_assert(sizeof(ConfigFeatMirror) == F_COUNT * sizeof(int), "feat union field count mismatch");
static_assert(sizeof(Config::feat) == sizeof(ConfigFeatMirror), "feat union size mismatch");
static Config g_cfg;
static HMODULE g_self;
static HANDLE g_log = INVALID_HANDLE_VALUE;
static SRWLOCK g_logLock = SRWLOCK_INIT;
static wchar_t g_logPath[MAX_PATH];
static ULONGLONG g_startTick;

static std::atomic<bool> g_detaching{false};

static void utf8_from_wide(const wchar_t* w, char* out, size_t cap)
{
    if (!out || cap == 0) return;
    out[0] = 0;
    if (!w || !w[0]) return;
    const int lim = cap > (size_t)INT_MAX ? INT_MAX : (int)cap;
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, out, lim, nullptr, nullptr);
    if (n > 0) return;
    if (GetLastError() == ERROR_INSUFFICIENT_BUFFER && cap > 1) {
        out[cap - 1] = 0;
        size_t len = cap - 1;
        while (len > 0 && (((unsigned char)out[len - 1] & 0xC0u) == 0x80u)) --len;
        if (len > 0 && ((unsigned char)out[len - 1] & 0x80u) != 0) --len;
        out[len] = 0;
    } else {
        out[0] = 0;
    }
}

static void json_escape_utf8(const char* src, char* dst, size_t cap)
{
    if (!dst || cap == 0) return;
    if (!src) { dst[0] = 0; return; }
    size_t j = 0;
    for (const unsigned char* p = (const unsigned char*)src; *p; ++p) {
        const unsigned char c = *p;
        if (c == '"' || c == '\\') {
            if (j + 2 >= cap) break;
            dst[j++] = '\\'; dst[j++] = (char)c;
        } else if (c == '\b' || c == '\f' || c == '\n' || c == '\r' || c == '\t') {
            if (j + 2 >= cap) break;
            dst[j++] = '\\';
            dst[j++] = c == '\b' ? 'b' : c == '\f' ? 'f' : c == '\n' ? 'n' : c == '\r' ? 'r' : 't';
        } else if (c < 0x20) {
            if (j + 6 >= cap) break;
            static const char hex[] = "0123456789abcdef";
            dst[j++] = '\\'; dst[j++] = 'u'; dst[j++] = '0'; dst[j++] = '0';
            dst[j++] = hex[c >> 4]; dst[j++] = hex[c & 0xF];
        } else {
            if (j + 1 >= cap) break;
            dst[j++] = (char)c;
        }
    }
    dst[j] = 0;
}

static void logf(const char* fmt, ...)
{
    if (g_log == INVALID_HANDLE_VALUE) return;
    char buf[4096];
    SYSTEMTIME st; GetLocalTime(&st);
    int n = snprintf(buf, sizeof(buf), "%02u:%02u:%02u.%03u [%5lu] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                     GetCurrentThreadId());
    va_list ap; va_start(ap, fmt);
    int m = vsnprintf(buf + n, sizeof(buf) - n - 3, fmt, ap);
    va_end(ap);
    if (m < 0) m = 0;
    n += (m < (int)sizeof(buf) - n - 3) ? m : (int)sizeof(buf) - n - 3;
    buf[n++] = '\r'; buf[n++] = '\n';
    if (g_detaching.load(std::memory_order_acquire)) {
        if (!TryAcquireSRWLockExclusive(&g_logLock)) return;
    } else {
        AcquireSRWLockExclusive(&g_logLock);
    }
    if (g_log != INVALID_HANDLE_VALUE) {
        DWORD w; WriteFile(g_log, buf, (DWORD)n, &w, nullptr);
    }
    ReleaseSRWLockExclusive(&g_logLock);
}

static int ini_int(const wchar_t* key, int def) { return (int)GetPrivateProfileIntW(L"swiftcast", key, def, g_cfg.iniPath); }

static bool is_abs_path(const wchar_t* p)
{
    return p && ((p[0] && p[1] == L':') || (p[0] == L'\\' && p[1] == L'\\'));
}

static bool write_default_ini(const wchar_t* path)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    int o = snprintf(buf, sizeof(buf),
        "; Swiftcast settings (auto-generated on first run)\r\n"
        "; Every installed feature can be switched at run time in the tray window.\r\n"
        "; Setting a feature to 0 skips patching it at startup (takes effect on next launch),\r\n"
        "; as do dxgi_max_latency and dxgi_flip.\r\n"
        "[swiftcast]\r\n"
        "log_dir=swiftcast_logs\r\n");
    for (int f = 0; f < F_COUNT && o > 0 && o < (int)sizeof(buf) - 64; ++f)
        o += snprintf(buf + o, sizeof(buf) - o, "%s=%u\r\n", kFeat[f].key, (unsigned)kFeat[f].iniOnVal);
    if (o > 0 && o < (int)sizeof(buf) - 512) {
        o += snprintf(buf + o, sizeof(buf) - o,
            "occl_avx=1\r\n"
            "posttick_pf_dist=16\r\n"
            "posttick_pf_lines=2\r\n"
            "pcb_skip_zero=0\r\n"
            "dxgi_flip=0\r\n"
            "dxgi_tearing=1\r\n"
            "dxgi_buffers=2\r\n"
            "dxgi_rebind_rtv=1\r\n"
            "dxgi_max_latency=2\r\n"
            "ui_tray=1\r\n"
            "ui_toast=1\r\n"
            "ui_lang=auto\r\n"
            "ui_hotkey=ctrl+shift+f12\r\n"
            "stats_sec=10\r\n"
            "verify_max_calls=0\r\n"
            "verify_log_max=20\r\n");
    }
    DWORD w = 0;
    const bool ok = o > 0 && o < (int)sizeof(buf) && WriteFile(h, buf, (DWORD)o, &w, nullptr) && w == (DWORD)o;
    CloseHandle(h);
    return ok;
}

static void load_config_from(const wchar_t* iniPath, const wchar_t* dllDir)
{
    wcsncpy_s(g_cfg.iniPath, _countof(g_cfg.iniPath), iniPath ? iniPath : L"", _TRUNCATE);
    const bool iniMissing = (GetFileAttributesW(g_cfg.iniPath) == INVALID_FILE_ATTRIBUTES);
    g_cfg.firstRun = iniMissing;
    if (iniMissing) write_default_ini(g_cfg.iniPath);

    wchar_t rawLogDir[MAX_PATH] = {};
    GetPrivateProfileStringW(L"swiftcast", L"log_dir", L"swiftcast_logs", rawLogDir, MAX_PATH, g_cfg.iniPath);
    if (!rawLogDir[0]) wcsncpy_s(rawLogDir, _countof(rawLogDir), L"swiftcast_logs", _TRUNCATE);
    if (!is_abs_path(rawLogDir) && dllDir && dllDir[0]) {
        if (_snwprintf_s(g_cfg.logDir, _countof(g_cfg.logDir), _TRUNCATE, L"%s\\%s", dllDir, rawLogDir) < 0)
            wcsncpy_s(g_cfg.logDir, _countof(g_cfg.logDir), rawLogDir, _TRUNCATE);
    } else {
        wcsncpy_s(g_cfg.logDir, _countof(g_cfg.logDir), rawLogDir, _TRUNCATE);
    }

    // If the ini was just missing, enable recommended defaults; if an existing ini omits a key, keep it OFF (0)
    // so partial profiling/benchmark configs retain their exact scope.
    for (int f = 0; f < F_COUNT; ++f) {
        wchar_t key[40]; _snwprintf_s(key, _countof(key), _TRUNCATE, L"%hs", kFeat[f].key);
        g_cfg.feat[f] = ini_int(key, iniMissing ? kFeat[f].iniOnVal : 0);
    }
    g_cfg.occlAvx = ini_int(L"occl_avx", 1);
    g_cfg.ptDist = ini_int(L"posttick_pf_dist", 16);
    g_cfg.ptLines = ini_int(L"posttick_pf_lines", 2);
    g_cfg.pcbSkipZero = ini_int(L"pcb_skip_zero", 0);
    g_cfg.flip = ini_int(L"dxgi_flip", 0);
    g_cfg.flipTearing = ini_int(L"dxgi_tearing", 1);
    g_cfg.flipBuffers = ini_int(L"dxgi_buffers", 2);
    g_cfg.flipRebind = ini_int(L"dxgi_rebind_rtv", 1);
    g_cfg.maxLatency = ini_int(L"dxgi_max_latency", iniMissing ? 2 : 0);
    g_cfg.ui = ini_int(L"ui_tray", iniMissing ? 1 : 0);
    g_cfg.uiToast = ini_int(L"ui_toast", 1);
    g_cfg.statsSec = ini_int(L"stats_sec", 10);
    wchar_t vmcBuf[32] = {};
    GetPrivateProfileStringW(L"swiftcast", L"verify_max_calls", L"0", vmcBuf, _countof(vmcBuf), g_cfg.iniPath);
    g_cfg.verifyMaxCalls = _wcstoi64(vmcBuf, nullptr, 10);
    g_cfg.verifyLogMax = ini_int(L"verify_log_max", 20);
}

static void load_config()
{
    wchar_t dllDir[MAX_PATH] = {}, iniPath[MAX_PATH] = {};
    const DWORD mlen = GetModuleFileNameW(g_self, dllDir, MAX_PATH);
    if (mlen == 0 || mlen >= MAX_PATH) dllDir[0] = 0;
    wchar_t* slash = wcsrchr(dllDir, L'\\');
    if (slash) *slash = 0;
    else dllDir[0] = 0;
    if (dllDir[0]) {
        if (_snwprintf_s(iniPath, _countof(iniPath), _TRUNCATE, L"%s\\swiftcast.ini", dllDir) < 0)
            wcsncpy_s(iniPath, _countof(iniPath), L"swiftcast.ini", _TRUNCATE);
    } else {
        wcsncpy_s(iniPath, _countof(iniPath), L"swiftcast.ini", _TRUNCATE);
    }
    load_config_from(iniPath, dllDir);
}

static void open_log()
{
    CreateDirectoryW(g_cfg.logDir, nullptr);
    SYSTEMTIME st; GetLocalTime(&st);
    if (_snwprintf_s(g_logPath, _countof(g_logPath), _TRUNCATE, L"%s\\swiftcast_%04u%02u%02u_%02u%02u%02u_%u_%hs.log",
                     g_cfg.logDir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId(),
                     BUILD_KIND) < 0) {
        g_logPath[0] = 0;
        g_log = INVALID_HANDLE_VALUE;
        return;
    }
    g_log = CreateFileW(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS,
                        FILE_ATTRIBUTE_NORMAL, nullptr);
}

KERN_TARGET("xsave") static bool os_avx()
{
    int r[4]; __cpuid(r, 1);
    const bool osxsave = (r[2] & (1 << 27)) != 0, avx = (r[2] & (1 << 28)) != 0;
    return osxsave && avx && ((_xgetbv(0) & 6) == 6);
}

static inline bool ranges_overlap(const void* a, size_t na, const void* b, size_t nb)
{
    return (const uint8_t*)a < (const uint8_t*)b + nb && (const uint8_t*)b < (const uint8_t*)a + na;
}

#ifdef VERIFY_EQUIVALENCE
struct KStats {
    std::atomic<long long> calls{0}, compared{0}, bitExact{0}, withinTol{0}, mismatches{0}, logged{0};
    std::atomic<long long> rej[4]{{0}, {0}, {0}, {0}}, sideEffects{0}, rejXz{0};
};
struct FStats { std::atomic<long long> calls{0}, verified{0}, ok{0}, mismatches{0}, fallbacks{0}, unverified{0}, logged{0}; };

static std::atomic<bool> g_verifyFail{false};

static bool should_verify(KStats&, long long n) { return g_cfg.verifyMaxCalls <= 0 || n < g_cfg.verifyMaxCalls; }
static bool take_log_slot(KStats& k) { return k.logged.fetch_add(1) < g_cfg.verifyLogMax; }
static uint32_t fbits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

// Equal for verification purposes: bit-identical, both NaN, or |a-b| < tol.
static bool close_enough(float a, float b, float tol, bool* bitExact)
{
    if (fbits(a) == fbits(b)) return true;
    *bitExact = false;
    if (a != a && b != b) return true;
    float diff = a - b; if (diff < 0) diff = -diff;
    return diff < tol;
}

static bool fin_verify(FStats&, long long idx) { return g_cfg.verifyMaxCalls <= 0 || idx < g_cfg.verifyMaxCalls; }
static bool fin_fail(FStats& k)
{
    k.mismatches.fetch_add(1);
    g_verifyFail.store(true);
    return k.logged.fetch_add(1) < g_cfg.verifyLogMax;
}

static void log_kstats(const char* name, KStats& k, bool sst)
{
    if (sst && g_cfg.sst == 2)
        logf("stats %-5s v2 calls=%lld pass=%lld rejXZ=%lld (%.2f%%) | verified=%lld ok=%lld mismatch=%lld", name, k.calls.load(), k.rej[0].load(),
             k.rejXz.load(), k.calls.load() ? 100.0 * k.rejXz.load() / k.calls.load() : 0.0, k.compared.load(), k.bitExact.load(), k.mismatches.load());
    else if (sst)
        logf("stats %-5s calls=%lld pass=%lld rejAABB=%lld rejFacing=%lld rejBehind=%lld | verified=%lld ok=%lld mismatch=%lld sideEffectWritesIgnoredByCallers=%lld",
             name, k.calls.load(), k.rej[0].load(), k.rej[1].load(), k.rej[2].load(), k.rej[3].load(), k.compared.load(), k.bitExact.load(),
             k.mismatches.load(), k.sideEffects.load());
    else
        logf("stats %-5s calls=%lld verified=%lld bitExact=%lld withinTol=%lld mismatch=%lld", name, k.calls.load(), k.compared.load(),
             k.bitExact.load(), k.withinTol.load(), k.mismatches.load());
}

static void log_fstats(const char* name, FStats& k)
{
    logf("stats %-9s calls=%lld verified=%lld ok=%lld mismatch=%lld fallbacks=%lld unverified=%lld", name, k.calls.load(), k.verified.load(),
         k.ok.load(), k.mismatches.load(), k.fallbacks.load(), k.unverified.load());
}
#endif  // VERIFY_EQUIVALENCE
