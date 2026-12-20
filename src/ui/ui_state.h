#pragma once
#include <shellapi.h>
#include <d2d1.h>
#include <wctype.h>

#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

namespace ui {

enum : UINT { WM_TRAY = WM_APP + 1, WM_UI_QUIT = WM_APP + 2, WM_UI_OPEN = WM_APP + 3, WM_UI_TOAST_TEST = WM_APP + 4, WM_UI_SYNC_PAINT = WM_APP + 5 };
static const WPARAM kTestMouseTag = 0x54455354u; // synthetic WM_MOUSEMOVE tag used by ui_selftest
enum : UINT_PTR { TIMER_WATCH = 1, TIMER_REFRESH = 2, TIMER_TEST_TIMEOUT = 3, TIMER_ANIM = 4, TIMER_TOAST = 5 };
enum ToastTone : int { TOAST_INFO = 0, TOAST_ON = 1, TOAST_OFF = 2, TOAST_WARN = 3 };
enum : int { IDM_STATUS = 1000, IDM_OPEN = 1001, IDM_LOGDIR = 1002, IDM_HIDE = 1003, IDM_MASTER = 1004 };
enum : int { HOTKEY_MASTER = 1 };
enum Tab : int { TAB_BASIC = 0, TAB_DETAIL = 1, TAB_INFO = 2, TAB_COUNT = 3 };
enum HitKind : int { H_NONE, H_TAB, H_MASTER, H_TILE, H_SEG, H_LANG, H_BTN, H_PILL };
enum : int { B_ALL, B_LOG, B_COPY, B_RESET, B_WEB, B_RELEASE, B_COUNT };
enum : int { GRP_RENDER = 0, GRP_MEM = 1, GRP_ANIM = 2, GRP_TERRAIN = 3, GRP_COUNT = 4 };
static const wchar_t* const kProjectUrl  = L"https://github.com/bloooowfish/Swiftcast";
static const wchar_t* const kReleasesUrl = L"https://github.com/bloooowfish/Swiftcast/releases";

typedef BOOL(WINAPI* PFN_ShellNotifyIconW)(DWORD, PNOTIFYICONDATAW);
typedef HINSTANCE(WINAPI* PFN_ShellExecuteW)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);
typedef HRESULT(WINAPI* PFN_CoInitializeEx)(LPVOID, DWORD);
typedef void(WINAPI* PFN_CoUninitialize)();
typedef HRESULT(WINAPI* PFN_DwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD);
typedef DPI_AWARENESS_CONTEXT(WINAPI* PFN_SetThreadDpiAwarenessContext)(DPI_AWARENESS_CONTEXT);
typedef UINT(WINAPI* PFN_GetDpiForWindow)(HWND);
typedef BOOL(WINAPI* PFN_AdjustWindowRectExForDpi)(LPRECT, DWORD, BOOL, DWORD, UINT);

static HANDLE g_thread;
static HANDLE g_ready;                    // set once the tray icon exists (or creation failed)
static std::atomic<HWND> g_hidden{nullptr};
static HWND g_win;
static HWND g_toast;
static wchar_t g_toastTitle[64], g_toastBody[256];
static ToastTone g_toastTone = TOAST_INFO;
static ULONGLONG g_toastHideAt;
static const ULONGLONG kToastHotkeyMs = 2000, kToastStartupMs = 3500, kToastFirstRunMs = 5000, kToastFadeMs = 240;
static bool g_startupToastPending;
static ULONGLONG g_gameVisibleAt;
static const ULONGLONG kStartupToastDelayMs = 1000;
static bool g_test;
static UINT g_testTimeoutMs = 20000;      // test mode: the thread closes itself after this
static HMODULE g_shell32, g_ole32;
static PFN_ShellNotifyIconW p_Shell_NotifyIconW;
static PFN_ShellExecuteW p_ShellExecuteW;
static PFN_DwmSetWindowAttribute p_DwmSetWindowAttribute;
static PFN_GetDpiForWindow p_GetDpiForWindow;
static PFN_AdjustWindowRectExForDpi p_AdjustWindowRectExForDpi;
static UINT g_msgTaskbarCreated;
static NOTIFYICONDATAW g_nid;
static HWND g_gameWnd;
static HICON g_iconSmall, g_iconBig;
static uint8_t g_want[F_COUNT];           // desired state per feature (auto-saved to swiftcast.ini)
static int g_wantLat;                     // desired dxgi_max_latency
static bool g_dirty;
static wchar_t g_msg[160];                // footer message
static ULONGLONG g_msgTick;               // when g_msg was set (cleared after kMsgMs unless saving failed)
static ULONGLONG g_resetArmUntil;         // Reset Defaults armed (first click) until this tick; 0 = not armed
static const ULONGLONG kMsgMs = 4000, kResetArmMs = 3000, kFlashMs = 1800;
static int g_tab = TAB_BASIC;
// test / diagnostics
static std::atomic<int> g_iconAdded{0}, g_iconDeleted{0}, g_saves{0}, g_copies{0}, g_threadExit{0}, g_paints{0}, g_paintErrors{0}, g_balloons{0};
static bool g_d2dOk;

// activity sampled on the 1 s refresh tick: -1 untracked/inactive, 0 idle, 1 seen in last second
static int8_t g_act[F_COUNT];

// global hotkey parsed from ui_hotkey (default ctrl+shift+f12; "none" disables)
struct Hotkey {
    UINT mods;
    UINT vk;
    bool disabled;
    bool valid;
    wchar_t label[48];
};
static Hotkey g_hk;
static bool g_hkRegistered;

static bool parse_hotkey(const wchar_t* spec, Hotkey* out)
{
    if (!out) return false;
    *out = Hotkey{};
    if (!spec) return false;
    while (*spec && iswspace(*spec)) ++spec;
    size_t len = wcslen(spec);
    while (len > 0 && iswspace(spec[len - 1])) --len;
    if (len == 0 || len >= 64) return false;

    wchar_t buf[64];
    wcsncpy_s(buf, spec, len);
    buf[len] = 0;
    if (_wcsicmp(buf, L"none") == 0) {
        out->disabled = true;
        return true;
    }

    UINT mods = 0, vk = 0;
    wchar_t keyName[16] = {};
    wchar_t* p = buf;
    for (;;) {
        wchar_t* plus = wcschr(p, L'+');
        if (plus) *plus = 0;
        while (*p && iswspace(*p)) ++p;
        size_t tlen = wcslen(p);
        while (tlen > 0 && iswspace(p[tlen - 1])) --tlen;
        p[tlen] = 0;
        if (tlen == 0) return false;

        if (_wcsicmp(p, L"ctrl") == 0 || _wcsicmp(p, L"control") == 0) {
            if (mods & MOD_CONTROL) return false;
            mods |= MOD_CONTROL;
        } else if (_wcsicmp(p, L"alt") == 0) {
            if (mods & MOD_ALT) return false;
            mods |= MOD_ALT;
        } else if (_wcsicmp(p, L"shift") == 0) {
            if (mods & MOD_SHIFT) return false;
            mods |= MOD_SHIFT;
        } else if (_wcsicmp(p, L"win") == 0) {
            if (mods & MOD_WIN) return false;
            mods |= MOD_WIN;
        } else {
            if (vk != 0) return false;
            if (tlen == 1 && ((p[0] >= L'a' && p[0] <= L'z') || (p[0] >= L'A' && p[0] <= L'Z'))) {
                const wchar_t ch = (wchar_t)towupper(p[0]);
                vk = (UINT)ch;
                keyName[0] = ch; keyName[1] = 0;
            } else if (tlen == 1 && p[0] >= L'0' && p[0] <= L'9') {
                vk = (UINT)p[0];
                keyName[0] = p[0]; keyName[1] = 0;
            } else if ((p[0] == L'f' || p[0] == L'F') && tlen >= 2 && tlen <= 3) {
                if (p[1] < L'1' || p[1] > L'9') return false;
                if (tlen == 3 && (p[2] < L'0' || p[2] > L'9')) return false;
                const int fn = (tlen == 2) ? (p[1] - L'0') : ((p[1] - L'0') * 10 + (p[2] - L'0'));
                if (fn < 1 || fn > 24) return false;
                vk = (UINT)(VK_F1 + fn - 1);
                swprintf_s(keyName, L"F%d", fn);
            } else {
                return false;
            }
        }
        if (!plus) break;
        p = plus + 1;
    }
    if (vk == 0) return false;
    // require at least one modifier for letter/digit keys so game typing is never hijacked
    if (vk < VK_F1 && mods == 0) return false;

    out->mods = mods;
    out->vk = vk;
    out->valid = true;
    wchar_t lbl[48] = {};
    auto addTok = [&](const wchar_t* tok) {
        if (lbl[0]) wcscat_s(lbl, L"+");
        wcscat_s(lbl, tok);
    };
    if (mods & MOD_CONTROL) addTok(L"Ctrl");
    if (mods & MOD_ALT)     addTok(L"Alt");
    if (mods & MOD_SHIFT)   addTok(L"Shift");
    if (mods & MOD_WIN)     addTok(L"Win");
    addTok(keyName);
    wcscpy_s(out->label, lbl);
    return true;
}

static void load_hotkey()
{
    wchar_t v[64] = {};
    GetPrivateProfileStringW(L"swiftcast", L"ui_hotkey", L"ctrl+shift+f12", v, ARRAYSIZE(v), g_iniPath);
    if (!parse_hotkey(v, &g_hk)) {
        logf("ui: invalid ui_hotkey '%ls' - global hotkey disabled", v);
        g_hk = Hotkey{};
    }
}

// 4 groups across 2 columns in TAB_DETAIL (col0 = groups 0,1; col1 = groups 2,3; built from kFeat[].uiGroup / uiOrder)
static int g_grpFeat[GRP_COUNT][F_COUNT];
static int g_grpCount[GRP_COUNT];
static int g_colFeat[2][F_COUNT];
static int g_colCount[2];
static bool g_colBuilt;
static void detail_layout_init()
{
    if (g_colBuilt) return;
    for (int g = 0; g < GRP_COUNT; ++g) g_grpCount[g] = 0;
    for (int f = 0; f < F_COUNT; ++f) {
        const int g = kFeat[f].uiGroup < GRP_COUNT ? (int)kFeat[f].uiGroup : 0;
        g_grpFeat[g][g_grpCount[g]++] = f;
    }
    for (int g = 0; g < GRP_COUNT; ++g) {
        for (int i = 1; i < g_grpCount[g]; ++i) {
            const int f = g_grpFeat[g][i];
            int j = i;
            while (j > 0 && kFeat[g_grpFeat[g][j - 1]].uiOrder > kFeat[f].uiOrder) {
                g_grpFeat[g][j] = g_grpFeat[g][j - 1];
                --j;
            }
            g_grpFeat[g][j] = f;
        }
    }
    g_colCount[0] = g_colCount[1] = 0;
    for (int c = 0; c < 2; ++c) {
        for (int gi = 0; gi < 2; ++gi) {
            const int g = c * 2 + gi;
            for (int r = 0; r < g_grpCount[g]; ++r)
                g_colFeat[c][g_colCount[c]++] = g_grpFeat[g][r];
        }
    }
    g_colBuilt = true;
}
static const int kSegVal[5] = {0, 1, 2, 3, 0};
static int g_segN = 4;                    // + 1 when dxgi_max_latency > 3

// ---------------------------------------------------------------- dark theme
struct Theme {
    D2D1_COLOR_F bg, tabBg, card, cardHover, stroke, text, text2, text3, accent, onAccent, ok, warn, bad, pending, accentHover;
};
static Theme g_th;
static D2D1_COLOR_F rgb(uint32_t v, float a = 1.0f) { return D2D1::ColorF(v, a); }
static D2D1_COLOR_F mix(const D2D1_COLOR_F& a, const D2D1_COLOR_F& b, float t)
{
    return D2D1::ColorF(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}
static COLORREF cref(const D2D1_COLOR_F& c) { return RGB((int)(c.r * 255 + .5f), (int)(c.g * 255 + .5f), (int)(c.b * 255 + .5f)); }

static void theme_load()
{
    Theme& t = g_th;
    t.bg = rgb(0x1E1E1E); t.tabBg = rgb(0x161616); t.card = rgb(0x282828); t.cardHover = rgb(0x313131); t.stroke = rgb(0x383838);
    t.text = rgb(0xFFFFFF); t.text2 = rgb(0xC4C4C4); t.text3 = rgb(0x9E9E9E);
    t.accent = rgb(0x4CC2FF); t.onAccent = rgb(0x000000); t.accentHover = rgb(0x62CCFF);
    t.ok = rgb(0x6CCB5F); t.warn = rgb(0xFCE100); t.bad = rgb(0xFF8C98); t.pending = rgb(0xFFB454);
}

// ---------------------------------------------------------------- icon (fallback: navy tile #0A1430 with cyan #40A0E0 bolt)
static bool in_bolt(float x, float y)
{
    static const float P[6][2] = {{0.60f, 0.12f}, {0.29f, 0.56f}, {0.47f, 0.56f}, {0.40f, 0.88f}, {0.72f, 0.42f}, {0.54f, 0.42f}};
    bool in = false;
    for (int i = 0, j = 5; i < 6; j = i++)
        if ((P[i][1] > y) != (P[j][1] > y) && x < (P[j][0] - P[i][0]) * (y - P[i][1]) / (P[j][1] - P[i][1]) + P[i][0]) in = !in;
    return in;
}
static bool in_tile(float x, float y)
{
    const float m = 0.04f, r = 0.24f;
    if (x < m || y < m || x > 1 - m || y > 1 - m) return false;
    const float cx = x < m + r ? m + r : x > 1 - m - r ? 1 - m - r : x, cy = y < m + r ? m + r : y > 1 - m - r ? 1 - m - r : y;
    return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}
static HICON make_icon(int n)
{
    if (n < 16) n = 16;
    if (n > 256) n = 256;
    BITMAPV5HEADER bh = {};
    bh.bV5Size = sizeof(bh); bh.bV5Width = n; bh.bV5Height = -n; bh.bV5Planes = 1; bh.bV5BitCount = 32; bh.bV5Compression = BI_BITFIELDS;
    bh.bV5RedMask = 0x00FF0000; bh.bV5GreenMask = 0x0000FF00; bh.bV5BlueMask = 0x000000FF; bh.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, (BITMAPINFO*)&bh, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    HBITMAP mask = CreateBitmap(n, n, 1, 1, nullptr);
    HICON ic = nullptr;
    if (color && mask && bits) {
        uint32_t* px = (uint32_t*)bits;
        const float tile[3] = {0x0A, 0x14, 0x30};   // Swiftcast navy tile (#0A1430)
        const float bolt[3] = {0x40, 0xA0, 0xE0};   // Swiftcast cyan bolt (#40A0E0)
        for (int y = 0; y < n; ++y)
            for (int x = 0; x < n; ++x) {
                float r = 0, g = 0, b = 0; int cov = 0;
                for (int sy = 0; sy < 4; ++sy)
                    for (int sx = 0; sx < 4; ++sx) {
                        const float u = (x + (sx + 0.5f) / 4) / n, v = (y + (sy + 0.5f) / 4) / n;
                        if (!in_tile(u, v)) continue;
                        ++cov;
                        if (in_bolt(u, v)) { r += bolt[0]; g += bolt[1]; b += bolt[2]; }
                        else { r += tile[0]; g += tile[1]; b += tile[2]; }
                    }
                px[y * n + x] = cov ? ((uint32_t)(cov * 255 / 16) << 24) | ((uint32_t)(r / cov + .5f) << 16) | ((uint32_t)(g / cov + .5f) << 8) |
                                          (uint32_t)(b / cov + .5f)
                                    : 0;
            }
        ICONINFO ii = {}; ii.fIcon = TRUE; ii.hbmColor = color; ii.hbmMask = mask;
        ic = CreateIconIndirect(&ii);
    }
    if (color) DeleteObject(color);
    if (mask) DeleteObject(mask);
    return ic;
}

// ---------------------------------------------------------------- tray icon & balloons
static void tip(wchar_t* d, size_t n)
{
    int on = 0, inst = 0;
    for (int f = 0; f < F_COUNT; ++f) { inst += g_feat[f].installed; on += g_feat[f].installed && g_feat[f].on.load(); }
    swprintf_s(d, n, S().trayTipFmt, SWIFTCAST_VERSION, on, inst);
}
static void menu_status_text(wchar_t* d, size_t n)
{
    int on = 0, inst = 0;
    for (int f = 0; f < F_COUNT; ++f) { inst += g_feat[f].installed; on += g_feat[f].installed && g_feat[f].on.load(); }
    swprintf_s(d, n, S().menuStatusFmt, SWIFTCAST_VERSION, on, inst);
}

static bool icon_add(HWND h)
{
    if (!p_Shell_NotifyIconW) return false;
    g_nid = NOTIFYICONDATAW();
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = h;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = g_iconSmall ? g_iconSmall : LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    tip(g_nid.szTip, ARRAYSIZE(g_nid.szTip));
    if (!p_Shell_NotifyIconW(NIM_ADD, &g_nid)) return false;
    g_nid.uVersion = NOTIFYICON_VERSION_4;
    p_Shell_NotifyIconW(NIM_SETVERSION, &g_nid);
    g_iconAdded.fetch_add(1);
    return true;
}
static void icon_tip_update()
{
    if (!p_Shell_NotifyIconW || !g_nid.hWnd) return;
    wchar_t t[128]; tip(t, ARRAYSIZE(t));
    if (wcscmp(t, g_nid.szTip) == 0) return;
    wcscpy_s(g_nid.szTip, t);
    g_nid.uFlags = NIF_TIP | NIF_SHOWTIP;
    p_Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}
static void icon_delete()
{
    if (!p_Shell_NotifyIconW || !g_nid.hWnd) return;
    NOTIFYICONDATAW d = NOTIFYICONDATAW();
    d.cbSize = sizeof(d); d.hWnd = g_nid.hWnd; d.uID = g_nid.uID;
    if (p_Shell_NotifyIconW(NIM_DELETE, &d)) g_iconDeleted.fetch_add(1);
    g_nid.hWnd = nullptr;
}

// ---------------------------------------------------------------- feature / master state
enum Tone { T_OK, T_NEUTRAL, T_WARN, T_BAD };
struct TileState { const wchar_t* label; const wchar_t* tag; Tone tone; bool enabled; bool on; };
static TileState tile_state(int f)
{
    const FeatState& s = g_feat[f];
    TileState r = {L"", L"", T_NEUTRAL, true, g_want[f] != 0};
    if (!feat_resolved(f)) {
        r.label = S().tilePatternMismatch;
        r.tone = T_WARN; r.enabled = false; r.on = false; return r;
    }
    if (s.requested && !s.installed) {
        r.label = S().tileInstallFailed;
        r.tone = T_BAD; r.enabled = false; r.on = false; return r;
    }
    if (s.installed && !feat_intact(f)) {
        r.label = S().tileOverwritten;
        r.tone = T_BAD; r.enabled = false; r.on = false; return r;
    }
    if (!s.installed) {
        r.label = S().tileDisabled;
        if (g_want[f]) r.tag = S().tileNextLaunchOn;
        return r;
    }
    const bool on = s.on.load() != 0;
    r.label = on ? S().tileOn : S().tileOff;
    r.tone = on ? T_OK : T_NEUTRAL;
    if ((g_want[f] != 0) != on)
        r.tag = g_want[f] ? S().tileNextLaunchOn : S().tileNextLaunchOff;
    return r;
}
static void describe_tile(int f, wchar_t* d, size_t n)
{
    const TileState t = tile_state(f);
    swprintf_s(d, n, L"[%s] %-26s %s%s%s", t.on ? L"x" : L" ", feat_text(f).name, t.label, *t.tag ? L" - " : L"", t.tag);
}
static void dxgi_status(wchar_t* d, size_t n, Tone* tone)
{
    const int b = g_latBefore.load(), a = g_latApplied.load();
    if (a >= 0) { swprintf_s(d, n, S().dxgiActiveFmt, b, a); *tone = T_OK; }
    else if (g_cfg.maxLatency > 0) { swprintf_s(d, n, S().dxgiPending); *tone = T_WARN; }
    else { swprintf_s(d, n, S().dxgiDefault); *tone = T_NEUTRAL; }
}
static void batch_counts(int* liveTotal, int* liveOn)
{
    int tot = 0, on = 0;
    for (int f = 0; f < F_COUNT; ++f) {
        if (g_feat[f].installed && g_feat[f].runtime && feat_intact(f)) {
            ++tot;
            if (g_feat[f].on.load()) ++on;
        }
    }
    *liveTotal = tot;
    *liveOn = on;
}

struct MasterState {
    int total, instTotal, instOn, enabledCount, onCount, bad, warn, pending;
    bool toggleOn;
};
static MasterState master_state()
{
    MasterState r = {F_COUNT, 0, 0, 0, 0, 0, 0, 0, false};
    for (int f = 0; f < F_COUNT; ++f) {
        const TileState s = tile_state(f);
        if (s.tone == T_BAD) ++r.bad;
        else if (s.tone == T_WARN) ++r.warn;
        if (*s.tag) ++r.pending;
        if (g_feat[f].installed) {
            ++r.instTotal;
            if (g_feat[f].on.load()) ++r.instOn;
            if (g_feat[f].runtime && feat_intact(f)) {
                ++r.enabledCount;
                if (g_feat[f].on.load()) ++r.onCount;
            }
        }
    }
    r.toggleOn = r.onCount > 0;
    return r;
}

static int warn_count()
{
    int w = 0;
    for (int f = 0; f < F_COUNT; ++f) if (tile_state(f).tone == T_WARN) ++w;
    return w;
}

static int first_problem_tile()
{
    detail_layout_init();
    int firstWarn = -1;
    for (int c = 0; c < 2; ++c) {
        for (int r = 0; r < g_colCount[c]; ++r) {
            const int f = g_colFeat[c][r];
            const Tone tn = tile_state(f).tone;
            if (tn == T_BAD) return f;
            if (tn == T_WARN && firstWarn < 0) firstWarn = f;
        }
    }
    return firstWarn;
}

static void activity_poll()
{
    for (int f = 0; f < F_COUNT; ++f) {
        if (g_feat[f].installed && g_feat[f].on.load() && feat_intact(f))
            g_act[f] = (int8_t)feat_activity(f);
        else
            g_act[f] = -1;
    }
}

static size_t format_diag(wchar_t* out, size_t cap)
{
    if (!out || cap == 0) return 0;
    const aob::Result& r = g_res;
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t* en = wcsrchr(exe, L'\\'); en = en ? en + 1 : exe;
    Tone dtn; wchar_t ds[64]; dxgi_status(ds, ARRAYSIZE(ds), &dtn);
    size_t o = 0;
    auto app = [&](const wchar_t* fmt, ...) {
        if (o >= cap) return;
        va_list ap; va_start(ap, fmt);
        const int k = _vsnwprintf_s(out + o, cap - o, _TRUNCATE, fmt, ap);
        va_end(ap);
        if (k > 0) o += (size_t)k;
    };
    app(L"Swiftcast %hs (%hs) source=%hs lang=%ls\r\n", SWIFTCAST_VERSION, BUILD_KIND, SOURCE_HASH, lang_ini_val(g_langMode));
    app(L"Client: %s (%hs, TimeDateStamp=%08X) Proxy=%hs.dll\r\n",
        en, exe_kind(r.im.timeDateStamp, r.im.sizeOfImage), r.im.timeDateStamp, PROXY_DLL_NAME);
    app(L"AOB: %d/%d resolved (%.1f ms) | DXGI: %s (flip=%d, wantLat=%d)\r\n",
        r.resolved(), (int)aob::T_COUNT, r.scanMs, ds, g_cfg.flip, g_wantLat);
    for (int f = 0; f < F_COUNT; ++f) {
        const TileState ts = tile_state(f);
        const int tgt = kFeat[f].target;
        wchar_t rva[16];
        if (r.ok[tgt]) swprintf_s(rva, L"+%08X", r.rva[tgt]);
        else wcscpy_s(rva, L"UNRESOLVED");
        wchar_t stBuf[128];
        if (ts.tone == T_BAD && g_feat[f].installed) {
            wchar_t mod[64] = {};
            if (feat_overwriter(f, mod, ARRAYSIZE(mod)) && mod[0])
                swprintf_s(stBuf, L"%s [%s]", ts.label, mod);
            else
                wcscpy_s(stBuf, ts.label);
        } else {
            wcscpy_s(stBuf, ts.label);
        }
        app(L"  %-20hs %-10s %s%s%s (%s)\r\n",
            kFeat[f].key, rva, stBuf, *ts.tag ? L" / " : L"", ts.tag, feat_text(f).name);
    }
    return o;
}

// ---------------------------------------------------------------- layout & shared interaction state
static const float kPad = 24.0f;
static const float kWinW = 680.0f, kWinH = 628.0f;   // fixed size for all three tabs (<= 640 DIP tall)
static float g_curW = kWinW, g_curH = kWinH;
struct RectF4 { float l, t, r, b; };
static RectF4 g_tabR[TAB_COUNT], g_masterR, g_tileR[F_COUNT], g_segR[5], g_langR[LANG_COUNT], g_btnR[B_COUNT];
static RectF4 g_grpHdrR[GRP_COUNT];
static RectF4 g_dxCard, g_tabBar, g_langCard, g_actionCard, g_aboutCard, g_bannerR, g_pillR, g_tooltipR;
static bool g_pillClickable;
static int g_warnCount;
static float g_detailHintY = 526.0f;
static int g_tooltipTile = -1;
static int g_flashTile = -1;
static ULONGLONG g_flashUntil;
static UINT g_dpi = 96;
static float g_scale = 1.0f;              // fit-to-work-area scale of the whole content
static int g_hot = -1, g_press = -1, g_focus = -1;   // packed hit ids: kind * 100 + index
static bool g_focusVisible;
static float g_knob[F_COUNT];             // animated toggle knob position 0..1
static float g_masterKnob;                // animated master toggle knob position 0..1

static void tab_size(int, float* w, float* h)
{
    detail_layout_init();
    *w = kWinW;
    *h = kWinH;
}

static void layout()
{
    detail_layout_init();
    tab_size(g_tab, &g_curW, &g_curH);
    const MasterState ms = master_state();
    g_warnCount = ms.warn;
    g_pillClickable = (ms.bad > 0 || ms.warn > 0);

    // header right: batch toggle (shown on TAB_DETAIL) + status pill fallback rect (refined with exact text width in paint())
    g_btnR[B_ALL] = {g_curW - kPad - 104.0f, 19.0f, g_curW - kPad, 49.0f};
    const float pillRight = g_tab == TAB_DETAIL ? (g_btnR[B_ALL].l - 10.0f) : (g_curW - kPad);
    g_pillR = {pillRight - 116.0f, 22.0f, pillRight, 46.0f};

    // tab bar
    g_tabBar = {kPad, 60.0f, g_curW - kPad, 92.0f};
    const float tw = (g_tabBar.r - g_tabBar.l - 6.0f) / (float)TAB_COUNT;
    for (int i = 0; i < TAB_COUNT; ++i)
        g_tabR[i] = {g_tabBar.l + 3.0f + i * tw, g_tabBar.t + 3.0f, g_tabBar.l + 3.0f + (i + 1) * tw, g_tabBar.b - 3.0f};

    // patch-mismatch banner (General: 52 DIP card; Details: 34 DIP compact bar)
    g_bannerR = {};
    g_btnR[B_RELEASE] = {};
    if (g_warnCount > 0) {
        if (g_tab == TAB_BASIC) {
            g_bannerR = {kPad, 106.0f, g_curW - kPad, 158.0f};
            g_btnR[B_RELEASE] = {g_bannerR.r - 14.0f - 120.0f, g_bannerR.t + 11.0f, g_bannerR.r - 14.0f, g_bannerR.t + 41.0f};
        } else if (g_tab == TAB_DETAIL) {
            g_bannerR = {kPad, 102.0f, g_curW - kPad, 136.0f};
            g_btnR[B_RELEASE] = {g_bannerR.r - 10.0f - 116.0f, g_bannerR.t + 4.0f, g_bannerR.r - 10.0f, g_bannerR.t + 30.0f};
        }
    }

    // TAB_BASIC (680x628): optional mismatch banner + master card + latency card
    const float basicTop = (g_tab == TAB_BASIC && g_warnCount > 0) ? 170.0f : 106.0f;
    g_masterR = {kPad, basicTop, g_curW - kPad, basicTop + 92.0f};
    g_dxCard  = {kPad, g_masterR.b + 12.0f, g_curW - kPad, g_masterR.b + 106.0f};
    g_segN = g_wantLat > 3 ? 5 : 4;
    const float sy = g_dxCard.t + 13.0f, sw = g_segN > 4 ? 42.0f : 48.0f, sw0 = g_segN > 4 ? 72.0f : 80.0f;
    const float sx = g_dxCard.r - 16.0f - sw0 - (g_segN - 1) * sw;
    g_segR[0] = {sx, sy, sx + sw0, sy + 30.0f};
    for (int k = 1; k < g_segN; ++k) g_segR[k] = {sx + sw0 + (k - 1) * sw, sy, sx + sw0 + k * sw, sy + 30.0f};

    // TAB_DETAIL (680x628): optional compact banner + 4 group headers across 2 columns + 20 tiles + single hint line
    const float cgap = 12.0f, cw = (g_curW - 2 * kPad - cgap) / 2.0f, th = 32.0f, tgap = 4.0f;
    const float hdrH = 20.0f, hdrGap = 2.0f;
    const bool detWarn = (g_warnCount > 0);
    const float detTop = detWarn ? 144.0f : 106.0f;
    const float grpGap = detWarn ? 10.0f : 12.0f;
    float maxBottom = detTop;
    for (int c = 0; c < 2; ++c) {
        const float cx = kPad + c * (cw + cgap);
        float y = detTop;
        for (int gi = 0; gi < 2; ++gi) {
            const int g = c * 2 + gi;
            if (!g_grpCount[g]) { g_grpHdrR[g] = {}; continue; }
            g_grpHdrR[g] = {cx, y, cx + cw, y + hdrH};
            y += hdrH + hdrGap;
            for (int r = 0; r < g_grpCount[g]; ++r) {
                const int f = g_grpFeat[g][r];
                g_tileR[f] = {cx, y, cx + cw, y + th};
                y += th + tgap;
            }
            const float endY = y - tgap;
            if (endY > maxBottom) maxBottom = endY;
            y = endY + grpGap;
        }
    }
    g_detailHintY = maxBottom + 10.0f;

    // TAB_INFO (680x628): language card + troubleshooting card (3 buttons) + about card (with version & hash)
    g_langCard   = {kPad, 106.0f, g_curW - kPad, 162.0f};
    const float lw = 82.0f, lx0 = g_langCard.r - 16.0f - (float)LANG_COUNT * lw, ly = g_langCard.t + 13.0f;
    for (int i = 0; i < LANG_COUNT; ++i) g_langR[i] = {lx0 + i * lw, ly, lx0 + (i + 1) * lw, ly + 30.0f};
    g_actionCard = {kPad, 174.0f, g_curW - kPad, 292.0f};
    const float abY = g_actionCard.t + 70.0f;
    g_btnR[B_LOG]   = {g_actionCard.l + 16.0f,  abY, g_actionCard.l + 152.0f, abY + 32.0f};
    g_btnR[B_COPY]  = {g_btnR[B_LOG].r + 10.0f, abY, g_btnR[B_LOG].r + 162.0f, abY + 32.0f};
    g_btnR[B_RESET] = {g_btnR[B_COPY].r + 10.0f, abY, g_btnR[B_COPY].r + 150.0f, abY + 32.0f};
    g_aboutCard  = {kPad, 304.0f, g_curW - kPad, 442.0f};
    g_btnR[B_WEB]   = {g_aboutCard.r - 16.0f - 88.0f, g_aboutCard.t + 10.0f, g_aboutCard.r - 16.0f, g_aboutCard.t + 38.0f};
}

// ---------------------------------------------------------------- hit testing / persistence
static int hit(float x, float y)   // DIP
{
    auto in = [&](const RectF4& r) { return r.r > r.l && r.b > r.t && x >= r.l && x < r.r && y >= r.t && y < r.b; };
    if (g_pillClickable && in(g_pillR)) return H_PILL * 100;
    for (int i = 0; i < TAB_COUNT; ++i) if (in(g_tabR[i])) return H_TAB * 100 + i;
    if (g_tab == TAB_DETAIL && in(g_btnR[B_ALL])) return H_BTN * 100 + B_ALL;
    if ((g_tab == TAB_BASIC || g_tab == TAB_DETAIL) && g_warnCount > 0 && in(g_btnR[B_RELEASE]))
        return H_BTN * 100 + B_RELEASE;
    if (g_tab == TAB_BASIC) {
        if (in(g_masterR)) return H_MASTER * 100;
        for (int k = 0; k < g_segN; ++k) if (in(g_segR[k])) return H_SEG * 100 + k;
    } else if (g_tab == TAB_DETAIL) {
        for (int f = 0; f < F_COUNT; ++f) if (in(g_tileR[f])) return H_TILE * 100 + f;
    } else {
        for (int i = 0; i < LANG_COUNT; ++i) if (in(g_langR[i])) return H_LANG * 100 + i;
        if (in(g_btnR[B_LOG])) return H_BTN * 100 + B_LOG;
        if (in(g_btnR[B_COPY])) return H_BTN * 100 + B_COPY;
        if (in(g_btnR[B_RESET])) return H_BTN * 100 + B_RESET;
        if (in(g_btnR[B_WEB])) return H_BTN * 100 + B_WEB;
    }
    return -1;
}
// client pixel position of an item's centre (tests)
static bool hit_point(int kind, int idx, POINT* pt)
{
    const RectF4* r = nullptr;
    if (kind == H_TAB && idx >= 0 && idx < TAB_COUNT) r = &g_tabR[idx];
    else if (kind == H_PILL && idx == 0 && g_pillClickable) r = &g_pillR;
    else if (kind == H_MASTER && g_tab == TAB_BASIC && idx == 0) r = &g_masterR;
    else if (kind == H_SEG && g_tab == TAB_BASIC && idx >= 0 && idx < g_segN) r = &g_segR[idx];
    else if (kind == H_TILE && g_tab == TAB_DETAIL && idx >= 0 && idx < F_COUNT) r = &g_tileR[idx];
    else if (kind == H_LANG && g_tab == TAB_INFO && idx >= 0 && idx < LANG_COUNT) r = &g_langR[idx];
    else if (kind == H_BTN && idx >= 0 && idx < B_COUNT) {
        if ((idx == B_ALL && g_tab == TAB_DETAIL) ||
            (idx == B_RELEASE && (g_tab == TAB_BASIC || g_tab == TAB_DETAIL) && g_warnCount > 0) ||
            ((idx == B_LOG || idx == B_COPY || idx == B_RESET || idx == B_WEB) && g_tab == TAB_INFO))
            r = &g_btnR[idx];
    }
    if (!r || r->r <= r->l || r->b <= r->t) return false;
    const float k = g_scale * g_dpi / 96.0f;
    pt->x = (LONG)((r->l + r->r) / 2 * k); pt->y = (LONG)((r->t + r->b) / 2 * k);
    return true;
}

static bool save_win_pos(HWND h)
{
    if (!h || !g_iniPath[0] || IsIconic(h)) return false;
    RECT wr;
    if (!GetWindowRect(h, &wr)) return false;
    ensure_parent_dir(g_iniPath);
    wchar_t vx[24], vy[24];
    swprintf_s(vx, L"%ld", wr.left);
    swprintf_s(vy, L"%ld", wr.top);
    const bool okX = WritePrivateProfileStringW(L"swiftcast", L"ui_x", vx, g_iniPath) != FALSE;
    const bool okY = WritePrivateProfileStringW(L"swiftcast", L"ui_y", vy, g_iniPath) != FALSE;
    return okX && okY;
}

static bool load_win_pos(int* outX, int* outY)
{
    if (!outX || !outY || !g_iniPath[0]) return false;
    wchar_t sx[24] = {}, sy[24] = {};
    if (!GetPrivateProfileStringW(L"swiftcast", L"ui_x", L"", sx, ARRAYSIZE(sx), g_iniPath) ||
        !GetPrivateProfileStringW(L"swiftcast", L"ui_y", L"", sy, ARRAYSIZE(sy), g_iniPath))
        return false;
    wchar_t* ex = nullptr; wchar_t* ey = nullptr;
    const long x = wcstol(sx, &ex, 10), y = wcstol(sy, &ey, 10);
    if (!ex || *ex != 0 || !ey || *ey != 0) return false;
    const POINT pt = {(LONG)x, (LONG)y};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONULL);
    if (!mon) return false;
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return false;
    if (pt.x < mi.rcWork.left || pt.x >= mi.rcWork.right || pt.y < mi.rcWork.top || pt.y >= mi.rcWork.bottom)
        return false;
    *outX = (int)x;
    *outY = (int)y;
    return true;
}

static bool save_ini()
{
    ensure_parent_dir(g_iniPath);
    wchar_t v[32];
    for (int f = 0; f < F_COUNT; ++f) {
        int val = 0;
        if (g_want[f]) val = g_feat[f].requested ? g_feat[f].requested : kFeat[f].iniOnVal;
        swprintf_s(v, L"%d", val);
        wchar_t key[40]; swprintf_s(key, L"%hs", kFeat[f].key);
        if (!WritePrivateProfileStringW(L"swiftcast", key, v, g_iniPath)) return false;
    }
    const int l = g_wantLat < 0 ? 0 : g_wantLat > 16 ? 16 : g_wantLat;
    swprintf_s(v, L"%d", l);
    if (!WritePrivateProfileStringW(L"swiftcast", L"dxgi_max_latency", v, g_iniPath)) return false;
    if (!WritePrivateProfileStringW(L"swiftcast", L"ui_tray", L"1", g_iniPath)) return false;
    if (!WritePrivateProfileStringW(L"swiftcast", L"ui_lang", lang_ini_val(g_langMode), g_iniPath)) return false;
    if (g_win) save_win_pos(g_win);
    g_saves.fetch_add(1);
    char iniUtf8[MAX_PATH * 4];
    utf8_from_wide(g_iniPath, iniUtf8, sizeof(iniUtf8));
    logf("ui: settings saved to %s", iniUtf8);
    return true;
}

static void load_want_from_ini()
{
    for (int f = 0; f < F_COUNT; ++f) {
        const int def = g_feat[f].installed ? g_feat[f].on.load() : (g_feat[f].requested ? 1 : 0);
        wchar_t key[40]; swprintf_s(key, L"%hs", kFeat[f].key);
        g_want[f] = GetPrivateProfileIntW(L"swiftcast", key, def, g_iniPath) != 0 ? 1 : 0;
    }
    g_wantLat = (int)GetPrivateProfileIntW(L"swiftcast", L"dxgi_max_latency", g_cfg.maxLatency, g_iniPath);
    if (g_wantLat < 0) g_wantLat = 0;
    if (g_wantLat > 16) g_wantLat = 16;
}

static void open_logs()
{
    if (!p_ShellExecuteW || g_test) return;
    if (g_logPath[0] && GetFileAttributesW(g_logPath) != INVALID_FILE_ATTRIBUTES) {
        wchar_t arg[MAX_PATH + 32];
        swprintf_s(arg, L"/select,\"%s\"", g_logPath);
        if ((INT_PTR)p_ShellExecuteW(nullptr, L"open", L"explorer.exe", arg, nullptr, SW_SHOWNORMAL) > 32)
            return;
    }
    ensure_dir_recursive(g_cfg.logDir);
    p_ShellExecuteW(nullptr, L"open", g_cfg.logDir, nullptr, nullptr, SW_SHOWNORMAL);
}

static void set_msg(const wchar_t* s) { wcscpy_s(g_msg, s); g_msgTick = GetTickCount64(); }
// 1 s refresh tick: drop a stale footer message (a failed save stays visible) and disarm Reset Defaults; true = repaint
static bool ui_expire()
{
    const ULONGLONG now = GetTickCount64();
    bool changed = false;
    if (g_msg[0] && !g_dirty && now - g_msgTick >= kMsgMs) { g_msg[0] = 0; changed = true; }
    if (g_resetArmUntil && now >= g_resetArmUntil) { g_resetArmUntil = 0; changed = true; }
    return changed;
}

static void auto_save(const wchar_t* okMsg)
{
    if (save_ini()) {
        g_dirty = false;
        set_msg(okMsg);
    } else {
        g_dirty = true;
        set_msg(S().msgAutoSaveFail);
    }
}

static bool copy_diag()
{
    wchar_t buf[3072];
    const size_t len = format_diag(buf, ARRAYSIZE(buf));
    if (!len) return false;
    const size_t bytes = (len + 1) * sizeof(wchar_t);
    HGLOBAL hg = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hg) return false;
    void* mem = GlobalLock(hg);
    if (!mem) { GlobalFree(hg); return false; }
    memcpy(mem, buf, bytes);
    GlobalUnlock(hg);
    if (!OpenClipboard(g_win)) { GlobalFree(hg); return false; }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, hg)) { CloseClipboard(); GlobalFree(hg); return false; }
    CloseClipboard();
    g_copies.fetch_add(1);
    return true;
}

static void anim_start(HWND h) { if (h) SetTimer(h, TIMER_ANIM, 15, nullptr); }
static bool anim_step()
{
    bool moving = false;
    auto step = [&](float& k, float target) {
        if (k == target) return;
        const float d = target - k;
        k = (d <= 0.2f && d >= -0.2f) ? target : k + (d > 0 ? 0.2f : -0.2f);
        moving = true;
    };
    for (int f = 0; f < F_COUNT; ++f) step(g_knob[f], tile_state(f).on ? 1.0f : 0.0f);
    step(g_masterKnob, master_state().toggleOn ? 1.0f : 0.0f);
    if (g_flashTile >= 0) {
        if (GetTickCount64() < g_flashUntil) moving = true;
        else { g_flashTile = -1; g_flashUntil = 0; }
    }
    return moving;
}

} // namespace ui
