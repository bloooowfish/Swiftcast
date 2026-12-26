// core/config_log.h - build macros, Config, INI loading, thread-safe logging, CPUID helpers, and shared VERIFY stats.
#pragma once

#ifndef SWIFTCAST_VERSION
#define SWIFTCAST_VERSION "1.4.0" // x-release-please-version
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
    wchar_t dataDir[MAX_PATH];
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
    int dlssOverride, dlssDllSource, dlssMode, dlssCustomScale, dlssPreset, dlssDrsLock;
    int dlssRcas, dlssRcasSharpness, dlssRcasMotion;
    wchar_t dlssCustomDll[MAX_PATH];
    int gpuV28, gpuV28Interval, gpuAutoBypass;
    int gpuCsmFar, gpuRefract, cpuCrowdAnim;
    int ui;                                                                  // ui_tray: tray icon + control window
    int uiToast;                                                             // ui_toast: startup & hotkey toast popups (default 1)
    int statsSec;
    long long verifyMaxCalls;
    int verifyLogMax;
    int firstRun;                                                            // swiftcast.ini was missing at startup (defaults written)
    int migratedLegacyIni;                                                   // 1 if legacy <dllDir>\swiftcast.ini was migrated on this startup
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
    char buf[6144];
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

static void strip_trailing_slashes(wchar_t* path)
{
    if (!path) return;
    size_t len = wcslen(path);
    while (len > 0 && (path[len - 1] == L'\\' || path[len - 1] == L'/')) {
        if (len == 3 && path[1] == L':') break;   // preserve drive root "X:\"
        path[--len] = 0;
    }
}

static bool path_is_file(const wchar_t* path)
{
    if (!path || !path[0]) return false;
    const DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

static bool path_is_dir(const wchar_t* path)
{
    if (!path || !path[0]) return false;
    const DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

static bool ensure_dir_recursive(const wchar_t* dir)
{
    if (!dir || !dir[0]) return false;
    wchar_t buf[MAX_PATH];
    if (wcsncpy_s(buf, _countof(buf), dir, _TRUNCATE) != 0) return false;
    strip_trailing_slashes(buf);
    if (!buf[0]) return false;
    if (path_is_dir(buf)) return true;
    if (path_is_file(buf)) return false;

    size_t start = 0;
    if (wcsncmp(buf, L"\\\\?\\", 4) == 0) start = 4;
    if (buf[start] && buf[start + 1] == L':' && (buf[start + 2] == L'\\' || buf[start + 2] == L'/')) {
        start += 3;
    } else if (start == 0 && buf[0] == L'\\' && buf[1] == L'\\') {
        // UNC path: skip \\server\share\ prefix
        size_t i = 2;
        while (buf[i] && buf[i] != L'\\' && buf[i] != L'/') ++i;
        if (buf[i]) ++i;
        while (buf[i] && buf[i] != L'\\' && buf[i] != L'/') ++i;
        if (buf[i]) ++i;
        start = i;
    }

    for (wchar_t* p = buf + start; ; ++p) {
        if (*p == L'\\' || *p == L'/' || *p == 0) {
            const wchar_t saved = *p;
            if (p != buf + start) {
                *p = 0;
                const DWORD attr = GetFileAttributesW(buf);
                if (attr == INVALID_FILE_ATTRIBUTES) {
                    if (!CreateDirectoryW(buf, nullptr)) {
                        const DWORD err = GetLastError();
                        if (err != ERROR_ALREADY_EXISTS || !path_is_dir(buf)) {
                            *p = saved;
                            return false;
                        }
                    }
                } else if ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0) {
                    *p = saved;
                    return false;
                }
                *p = saved;
            }
            if (saved == 0) break;
        }
    }
    return path_is_dir(buf);
}

static bool ensure_parent_dir(const wchar_t* filePath)
{
    if (!filePath || !filePath[0]) return false;
    wchar_t buf[MAX_PATH];
    if (wcsncpy_s(buf, _countof(buf), filePath, _TRUNCATE) != 0) return false;
    wchar_t* slash = wcsrchr(buf, L'\\');
    wchar_t* fslash = wcsrchr(buf, L'/');
    if (fslash && (!slash || fslash > slash)) slash = fslash;
    if (!slash) return true;
    if (slash == buf + 2 && buf[1] == L':') return true;
    *slash = 0;
    if (!buf[0]) return true;
    return ensure_dir_recursive(buf);
}

static void clear_readonly_attr(const wchar_t* path)
{
    if (!path || !path[0]) return;
    const DWORD attr = GetFileAttributesW(path);
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_READONLY))
        SetFileAttributesW(path, attr & ~FILE_ATTRIBUTE_READONLY);
}

static bool resolve_data_dir(wchar_t* out, size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = 0;
    wchar_t base[MAX_PATH];
    auto try_base = [&](const wchar_t* suffix) -> bool {
        strip_trailing_slashes(base);
        if (!base[0]) return false;
        const int n = _snwprintf_s(out, cap, _TRUNCATE, L"%s%s", base, suffix);
        if (n <= 0) { out[0] = 0; return false; }
        return true;
    };
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (n > 0 && n < MAX_PATH && try_base(L"\\Swiftcast")) return true;
    n = GetEnvironmentVariableW(L"APPDATA", base, MAX_PATH);
    if (n > 0 && n < MAX_PATH && try_base(L"\\Swiftcast")) return true;
    n = GetEnvironmentVariableW(L"USERPROFILE", base, MAX_PATH);
    if (n > 0 && n < MAX_PATH && try_base(L"\\AppData\\Local\\Swiftcast")) return true;
    n = GetTempPathW(MAX_PATH, base);
    if (n > 0 && n < MAX_PATH && try_base(L"\\Swiftcast")) return true;
    return false;
}

static bool ensure_ini_utf16le(const wchar_t* path)
{
    if (!path || !path[0]) return false;
    ensure_parent_dir(path);
    HANDLE hr = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hr == INVALID_HANDLE_VALUE) {
        HANDLE hw = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hw == INVALID_HANDLE_VALUE) return path_is_file(path);
        static const uint8_t kEmpty[] = {0xFF, 0xFE, '[',0, 's',0, 'w',0, 'i',0, 'f',0, 't',0, 'c',0, 'a',0, 's',0, 't',0, ']',0, '\r',0, '\n',0};
        DWORD w = 0;
        const bool ok = WriteFile(hw, kEmpty, sizeof(kEmpty), &w, nullptr) && w == sizeof(kEmpty);
        CloseHandle(hw);
        return ok;
    }
    LARGE_INTEGER fsz = {};
    if (!GetFileSizeEx(hr, &fsz) || fsz.QuadPart < 0 || fsz.QuadPart > 65536) {
        CloseHandle(hr);
        return false;
    }
    if (fsz.QuadPart >= 2) {
        uint8_t bom[2] = {};
        DWORD rd = 0;
        if (ReadFile(hr, bom, 2, &rd, nullptr) && rd == 2 && bom[0] == 0xFF && bom[1] == 0xFE) {
            CloseHandle(hr);
            return true;
        }
    }
    LARGE_INTEGER z = {};
    SetFilePointerEx(hr, z, nullptr, FILE_BEGIN);
    const DWORD rawLen = (DWORD)fsz.QuadPart;
    char raw[65536] = {};
    DWORD rd = 0;
    const bool readOk = (rawLen == 0) || (ReadFile(hr, raw, rawLen, &rd, nullptr) && rd == rawLen);
    CloseHandle(hr);
    if (!readOk) return false;
    wchar_t wbuf[65537] = {};
    wbuf[0] = 0xFEFF;
    int wlen = 0;
    if (rawLen > 0) {
        wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw, (int)rawLen, wbuf + 1, 65535);
        if (wlen <= 0)
            wlen = MultiByteToWideChar(CP_ACP, 0, raw, (int)rawLen, wbuf + 1, 65535);
        if (wlen < 0) return false;
    } else {
        static const wchar_t kHdr[] = L"[swiftcast]\r\n";
        wlen = (int)(_countof(kHdr) - 1);
        memcpy(wbuf + 1, kHdr, (size_t)wlen * sizeof(wchar_t));
    }
    clear_readonly_attr(path);
    HANDLE hw = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hw == INVALID_HANDLE_VALUE) return false;
    const DWORD bytes = (DWORD)((wlen + 1) * sizeof(wchar_t));
    DWORD wr = 0;
    const bool ok = WriteFile(hw, wbuf, bytes, &wr, nullptr) && wr == bytes;
    CloseHandle(hw);
    return ok;
}

static bool write_default_ini(const wchar_t* path, DWORD* outErr = nullptr)
{
    if (outErr) *outErr = 0;
    ensure_parent_dir(path);
    HANDLE h = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (outErr) *outErr = GetLastError();
        return false;
    }
    char buf[6144];
    int o = snprintf(buf, sizeof(buf),
        "; Swiftcast settings (auto-generated on first run)\r\n"
        "; Every installed feature can be switched at run time in the tray window.\r\n"
        "; Setting a feature to 0 skips patching it at startup (takes effect on next launch),\r\n"
        "; as do dxgi_max_latency and dxgi_flip.\r\n"
        "[swiftcast]\r\n"
        "cfg_ver=3\r\n"
        "log_dir=swiftcast_logs\r\n");
    for (int f = 0; f < F_COUNT && o > 0 && o < (int)sizeof(buf) - 64; ++f)
        o += snprintf(buf + o, sizeof(buf) - o, "%s=%u\r\n", kFeat[f].key, (unsigned)kFeat[f].iniOnVal);
    if (o > 0 && o < (int)sizeof(buf) - 640) {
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
            "dlss_override=0\r\n"
            "dlss_dll_source=0\r\n"
            "dlss_custom_dll=\r\n"
            "dlss_mode=0\r\n"
            "dlss_custom_scale=75\r\n"
            "dlss_preset=11\r\n"
            "dlss_drs_lock=1\r\n"
            "dlss_rcas=0\r\n"
            "dlss_rcas_sharpness=20\r\n"
            "dlss_rcas_motion=0\r\n"
            "gpu_v28_shadow_throttle=0\r\n"
            "gpu_v28_moving_interval=2\r\n"
            "gpu_csm_far_throttle=0\r\n"
            "gpu_refract_coalesce=0\r\n"
            "cpu_crowd_anim_throttle=0\r\n"
            "gpu_perceptual_auto_bypass=1\r\n"
            "ui_tray=1\r\n"
            "ui_toast=1\r\n"
            "ui_lang=auto\r\n"
            "ui_hotkey=ctrl+shift+f12\r\n"
            "stats_sec=10\r\n"
            "verify_max_calls=0\r\n"
            "verify_log_max=20\r\n");
    }
    wchar_t wbuf[6145] = {};
    wbuf[0] = 0xFEFF;
    const int wlen = (o > 0 && o < (int)sizeof(buf))
        ? MultiByteToWideChar(CP_UTF8, 0, buf, o, wbuf + 1, 6144) : 0;
    const DWORD bytes = (wlen > 0) ? (DWORD)((wlen + 1) * sizeof(wchar_t)) : 0;
    DWORD w = 0;
    const bool ok = bytes > 0 && WriteFile(h, wbuf, bytes, &w, nullptr) && w == bytes;
    const DWORD err = ok ? 0 : GetLastError();
    CloseHandle(h);
    if (!ok) {
        if (outErr) *outErr = err;
        DeleteFileW(path);
    }
    return ok;
}

static void load_config_from(const wchar_t* iniPath, const wchar_t* baseDir, const wchar_t* legacyIniPath = nullptr)
{
    wcsncpy_s(g_cfg.iniPath, _countof(g_cfg.iniPath), iniPath ? iniPath : L"", _TRUNCATE);
    wcsncpy_s(g_cfg.dataDir, _countof(g_cfg.dataDir), baseDir ? baseDir : L"", _TRUNCATE);
    strip_trailing_slashes(g_cfg.dataDir);
    g_cfg.migratedLegacyIni = 0;
    ensure_parent_dir(g_cfg.iniPath);

    bool iniMissing = false;
    if (path_is_file(g_cfg.iniPath)) {
        iniMissing = false;
    } else {
        if (legacyIniPath && legacyIniPath[0] && _wcsicmp(legacyIniPath, g_cfg.iniPath) != 0 && path_is_file(legacyIniPath)) {
            if (CopyFileW(legacyIniPath, g_cfg.iniPath, TRUE)) {
                clear_readonly_attr(g_cfg.iniPath);
                g_cfg.migratedLegacyIni = 1;
                iniMissing = false;
            } else if (GetLastError() == ERROR_FILE_EXISTS && path_is_file(g_cfg.iniPath)) {
                iniMissing = false;
            }
        }
        if (!g_cfg.migratedLegacyIni && !path_is_file(g_cfg.iniPath)) {
            DWORD err = 0;
            if (write_default_ini(g_cfg.iniPath, &err)) {
                iniMissing = true;
            } else if (err == ERROR_FILE_EXISTS && path_is_file(g_cfg.iniPath)) {
                iniMissing = false;
            } else {
                iniMissing = true;
            }
        }
    }
    g_cfg.firstRun = iniMissing ? 1 : 0;

    wchar_t rawLogDir[MAX_PATH] = {};
    GetPrivateProfileStringW(L"swiftcast", L"log_dir", L"swiftcast_logs", rawLogDir, MAX_PATH, g_cfg.iniPath);
    if (!rawLogDir[0]) wcsncpy_s(rawLogDir, _countof(rawLogDir), L"swiftcast_logs", _TRUNCATE);
    if (!is_abs_path(rawLogDir) && g_cfg.dataDir[0]) {
        if (_snwprintf_s(g_cfg.logDir, _countof(g_cfg.logDir), _TRUNCATE, L"%s\\%s", g_cfg.dataDir, rawLogDir) < 0)
            wcsncpy_s(g_cfg.logDir, _countof(g_cfg.logDir), rawLogDir, _TRUNCATE);
    } else {
        wcsncpy_s(g_cfg.logDir, _countof(g_cfg.logDir), rawLogDir, _TRUNCATE);
    }

    // If the ini was just missing, enable recommended defaults.
    // For upgrading v1.1.0 full user INIs (all 20 CPU keys present, cfg_ver < 2), default only the 4 new GPU keys ON;
    // for upgrading v1.2.0 full user INIs (all 24 keys present, cfg_ver < 3), default bone_spinlock ON.
    // Partial profiling/benchmark INIs keep all omitted keys OFF (0) to preserve their exact scope.
    auto ini_has_key = [&](const wchar_t* k) -> bool {
        wchar_t t[16] = {};
        return GetPrivateProfileStringW(L"swiftcast", k, L"", t, _countof(t), g_cfg.iniPath) > 0;
    };
    const int cfgVer = ini_int(L"cfg_ver", 0);
    bool hasAllV11CpuKeys = !iniMissing;
    for (int f = 0; f < F_GPU_COPY && hasAllV11CpuKeys; ++f) {
        wchar_t key[40]; _snwprintf_s(key, _countof(key), _TRUNCATE, L"%hs", kFeat[f].key);
        if (!ini_has_key(key)) hasAllV11CpuKeys = false;
    }
    bool hasAllV12Keys = hasAllV11CpuKeys;
    for (int f = F_GPU_COPY; f < F_BONESPIN && hasAllV12Keys; ++f) {
        wchar_t key[40]; _snwprintf_s(key, _countof(key), _TRUNCATE, L"%hs", kFeat[f].key);
        if (!ini_has_key(key)) hasAllV12Keys = false;
    }
    const bool upgradeFromV11 = !iniMissing && cfgVer < 2 && hasAllV11CpuKeys;
    const bool upgradeFromV12 = !iniMissing && cfgVer < 3 && hasAllV12Keys;
    for (int f = 0; f < F_COUNT; ++f) {
        wchar_t key[40]; _snwprintf_s(key, _countof(key), _TRUNCATE, L"%hs", kFeat[f].key);
        const bool defaultOn = iniMissing || (upgradeFromV11 && f >= F_GPU_COPY) || (upgradeFromV12 && f >= F_BONESPIN);
        g_cfg.feat[f] = ini_int(key, defaultOn ? kFeat[f].iniOnVal : 0);
    }
    g_cfg.occlAvx = ini_int(L"occl_avx", 1);
    g_cfg.ptDist = ini_int(L"posttick_pf_dist", 16);
    g_cfg.ptLines = ini_int(L"posttick_pf_lines", 2);
    g_cfg.pcbSkipZero = ini_int(L"pcb_skip_zero", 0);
    g_cfg.flip = ini_int(L"dxgi_flip", 0);
    g_cfg.flipTearing = ini_int(L"dxgi_tearing", 1);
    g_cfg.flipBuffers = ini_int(L"dxgi_buffers", 2);
    g_cfg.flipRebind = ini_int(L"dxgi_rebind_rtv", 1);
    // D-LAT: intentionally keep omitted dxgi_max_latency at 0 for partial profiling/benchmark INIs (default 2 when INI is missing).
    // Retail Blt (dxgi_flip=0) latency sweep (3 vs 2 vs 1) is measured separately before changing any Retail default.
    g_cfg.maxLatency = ini_int(L"dxgi_max_latency", iniMissing ? 2 : 0);
    g_cfg.dlssOverride = ini_int(L"dlss_override", 0) != 0 ? 1 : 0;
    g_cfg.dlssDllSource = ini_int(L"dlss_dll_source", 0);
    if (g_cfg.dlssDllSource < 0 || g_cfg.dlssDllSource > 2) g_cfg.dlssDllSource = 0;
    GetPrivateProfileStringW(L"swiftcast", L"dlss_custom_dll", L"", g_cfg.dlssCustomDll, _countof(g_cfg.dlssCustomDll), g_cfg.iniPath);
    g_cfg.dlssMode = ini_int(L"dlss_mode", 0);
    if (g_cfg.dlssMode < 0 || g_cfg.dlssMode > 7) g_cfg.dlssMode = 0;
    g_cfg.dlssCustomScale = ini_int(L"dlss_custom_scale", 75);
    if (g_cfg.dlssCustomScale < 33) g_cfg.dlssCustomScale = 33;
    if (g_cfg.dlssCustomScale > 100) g_cfg.dlssCustomScale = 100;
    g_cfg.dlssPreset = ini_int(L"dlss_preset", 11);
    switch (g_cfg.dlssPreset) {
    case 0: case 3: case 5: case 10: case 11: case 12: case 13: break;
    default: g_cfg.dlssPreset = 11; break;
    }
    g_cfg.dlssDrsLock = ini_int(L"dlss_drs_lock", 1) != 0 ? 1 : 0;
    g_cfg.dlssRcas = ini_int(L"dlss_rcas", 0) != 0 ? 1 : 0;
    g_cfg.dlssRcasSharpness = ini_int(L"dlss_rcas_sharpness", 20);
    if (g_cfg.dlssRcasSharpness < 0) g_cfg.dlssRcasSharpness = 0;
    if (g_cfg.dlssRcasSharpness > 100) g_cfg.dlssRcasSharpness = 100;
    g_cfg.dlssRcasMotion = ini_int(L"dlss_rcas_motion", 0);
    if (g_cfg.dlssRcasMotion < 0) g_cfg.dlssRcasMotion = 0;
    if (g_cfg.dlssRcasMotion > 100) g_cfg.dlssRcasMotion = 100;
    g_cfg.gpuV28 = ini_int(L"gpu_v28_shadow_throttle", 0) != 0 ? 1 : 0;
    g_cfg.gpuV28Interval = ini_int(L"gpu_v28_moving_interval", 2);
    if (g_cfg.gpuV28Interval < 2) g_cfg.gpuV28Interval = 2;
    if (g_cfg.gpuV28Interval > 4) g_cfg.gpuV28Interval = 4;
    g_cfg.gpuCsmFar = ini_int(L"gpu_csm_far_throttle", 0) != 0 ? 1 : 0;
    g_cfg.gpuRefract = ini_int(L"gpu_refract_coalesce", 0) != 0 ? 1 : 0;
    g_cfg.cpuCrowdAnim = ini_int(L"cpu_crowd_anim_throttle", 0) != 0 ? 1 : 0;
    g_cfg.gpuAutoBypass = ini_int(L"gpu_perceptual_auto_bypass", 1) != 0 ? 1 : 0;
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
    wchar_t dllDir[MAX_PATH] = {}, legacyIni[MAX_PATH] = {};
    const DWORD mlen = GetModuleFileNameW(g_self, dllDir, MAX_PATH);
    if (mlen == 0 || mlen >= MAX_PATH) dllDir[0] = 0;
    wchar_t* slash = wcsrchr(dllDir, L'\\');
    if (slash) *slash = 0;
    else dllDir[0] = 0;
    if (dllDir[0]) {
        if (_snwprintf_s(legacyIni, _countof(legacyIni), _TRUNCATE, L"%s\\swiftcast.ini", dllDir) <= 0)
            legacyIni[0] = 0;
    }

    wchar_t envIni[MAX_PATH] = {};
    const DWORD envLen = GetEnvironmentVariableW(L"SWIFTCAST_INI", envIni, MAX_PATH);
    if (envLen > 0 && envLen < MAX_PATH && envIni[0]) {
        wchar_t fullEnvIni[MAX_PATH] = {};
        const DWORD fullLen = GetFullPathNameW(envIni, MAX_PATH, fullEnvIni, nullptr);
        const wchar_t* useIni = (fullLen > 0 && fullLen < MAX_PATH) ? fullEnvIni : envIni;
        wchar_t envBaseDir[MAX_PATH] = {};
        wcsncpy_s(envBaseDir, _countof(envBaseDir), useIni, _TRUNCATE);
        wchar_t* s = wcsrchr(envBaseDir, L'\\');
        wchar_t* fs = wcsrchr(envBaseDir, L'/');
        if (fs && (!s || fs > s)) s = fs;
        if (s) {
            if (s == envBaseDir + 2 && envBaseDir[1] == L':') s[1] = 0;
            else *s = 0;
        } else {
            wcsncpy_s(envBaseDir, _countof(envBaseDir), dllDir, _TRUNCATE);
        }
        load_config_from(useIni, envBaseDir, nullptr);
        return;
    }

    wchar_t dataDir[MAX_PATH] = {}, iniPath[MAX_PATH] = {};
    if (resolve_data_dir(dataDir, _countof(dataDir)) &&
        _snwprintf_s(iniPath, _countof(iniPath), _TRUNCATE, L"%s\\swiftcast.ini", dataDir) > 0) {
        load_config_from(iniPath, dataDir, legacyIni[0] ? legacyIni : nullptr);
    } else {
        load_config_from(legacyIni[0] ? legacyIni : L"swiftcast.ini", dllDir, nullptr);
    }
}

static HANDLE try_open_log_in(const wchar_t* dir)
{
    if (!dir || !dir[0] || !ensure_dir_recursive(dir)) return INVALID_HANDLE_VALUE;
    wchar_t cleanDir[MAX_PATH];
    if (wcsncpy_s(cleanDir, _countof(cleanDir), dir, _TRUNCATE) != 0) return INVALID_HANDLE_VALUE;
    strip_trailing_slashes(cleanDir);
    SYSTEMTIME st; GetLocalTime(&st);
    wchar_t candidate[MAX_PATH];
    if (_snwprintf_s(candidate, _countof(candidate), _TRUNCATE, L"%s\\swiftcast_%04u%02u%02u_%02u%02u%02u_%u_%hs.log",
                     cleanDir, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId(),
                     BUILD_KIND) < 0) {
        return INVALID_HANDLE_VALUE;
    }
    HANDLE h = CreateFileW(candidate, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE)
        wcsncpy_s(g_logPath, _countof(g_logPath), candidate, _TRUNCATE);
    return h;
}

static void open_log(const wchar_t* fallbackDirOverride = nullptr)
{
    g_logPath[0] = 0;
    HANDLE h = try_open_log_in(g_cfg.logDir);
    if (h != INVALID_HANDLE_VALUE) {
        g_log = h;
        return;
    }
    wchar_t fbDir[MAX_PATH] = {}, fbLogDir[MAX_PATH] = {};
    bool hasFb = false;
    if (fallbackDirOverride && fallbackDirOverride[0]) {
        wcsncpy_s(fbDir, _countof(fbDir), fallbackDirOverride, _TRUNCATE);
        strip_trailing_slashes(fbDir);
        hasFb = fbDir[0] != 0;
    } else if (g_cfg.dataDir[0]) {
        wcsncpy_s(fbDir, _countof(fbDir), g_cfg.dataDir, _TRUNCATE);
        strip_trailing_slashes(fbDir);
        hasFb = fbDir[0] != 0;
    } else {
        hasFb = resolve_data_dir(fbDir, _countof(fbDir));
        if (hasFb) strip_trailing_slashes(fbDir);
    }
    if (hasFb && _snwprintf_s(fbLogDir, _countof(fbLogDir), _TRUNCATE, L"%s\\swiftcast_logs", fbDir) > 0 &&
        _wcsicmp(fbLogDir, g_cfg.logDir) != 0) {
        h = try_open_log_in(fbLogDir);
        if (h != INVALID_HANDLE_VALUE) {
            wcsncpy_s(g_cfg.logDir, _countof(g_cfg.logDir), fbLogDir, _TRUNCATE);
            g_log = h;
            return;
        }
    }
    g_logPath[0] = 0;
    g_log = INVALID_HANDLE_VALUE;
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
