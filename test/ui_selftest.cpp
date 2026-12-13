// ui_selftest.cpp - smoke test of the tray UI (src/ui_tray.h) in this process: thread start, tray icon, status window
// (Direct2D software target, fixed dark theme, 3 tabs: 기본 / 세부 항목 / 정보), group & individual runtime switches
// by mouse clicks and keyboard, startup-fixed / not-installed tiles (next start only), overwritten tile, frame-latency
// segments, diagnostic formatting/copy, swiftcast.ini save (temp file), clean exit paths, no handle / GDI / USER
// object growth over repeated lifetimes, and screenshots (basic, detail, info, states).
// Status comes from the resolver on a read-only mapping of the retail exe; the "installed" features are simulated
// (relay slots and patch bytes in this test's memory), so nothing is patched anywhere.
//   ui_selftest.exe [screenshot dir]   (default: out\reports\retail_port next to the exe's out folder)
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

static int g_fail;
static void check(bool ok, const char* fmt, ...)
{
    char b[512];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    printf("  %-110s %s\n", b, ok ? "ok" : "FAIL");
    if (!ok) ++g_fail;
}

static bool wait_for(bool (*cond)(), DWORD ms)
{
    for (DWORD t = 0; t < ms; t += 20) { if (cond()) return true; Sleep(20); }
    return cond();
}

alignas(8) static void* volatile g_slot[F_COUNT];   // stand in for relay destination qwords
static int g_detourMark[F_COUNT], g_trampMark[F_COUNT];
static uint8_t g_fakeCode[F_COUNT][8];              // "patched game bytes" of the simulated features

static void counts(DWORD* h, DWORD* gdi, DWORD* usr)
{
    GetProcessHandleCount(GetCurrentProcess(), h);
    *gdi = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    *usr = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
}
static const char* u8(const wchar_t* w)
{
    static char b[2048];
    WideCharToMultiByte(CP_UTF8, 0, w, -1, b, sizeof(b), nullptr, nullptr);
    return b;
}
static void reset_ui_counters()
{
    ui::g_iconAdded = 0; ui::g_iconDeleted = 0; ui::g_saves = 0; ui::g_copies = 0; ui::g_threadExit = 0; ui::g_paints = 0; ui::g_paintErrors = 0;
}
// a real click: WM_LBUTTONDOWN / UP at the item's centre (client pixels, as the window maps them back)
static bool click(int kind, int idx)
{
    POINT p;
    if (!ui::hit_point(kind, idx, &p)) return false;
    SendMessageW(ui::g_win, WM_MOUSEMOVE, 0, MAKELPARAM(p.x, p.y));
    SendMessageW(ui::g_win, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(p.x, p.y));
    SendMessageW(ui::g_win, WM_LBUTTONUP, 0, MAKELPARAM(p.x, p.y));
    return true;
}
static void key(WPARAM vk) { SendMessageW(ui::g_win, WM_KEYDOWN, vk, 0); }
static bool tile_has(int f, const wchar_t* s)
{
    wchar_t d[256]; ui::describe_tile(f, d, ARRAYSIZE(d));
    return wcsstr(d, s) != nullptr;
}
static void redraw()
{
    SendMessageW(ui::g_win, WM_TIMER, ui::TIMER_REFRESH, 0);
    RedrawWindow(ui::g_win, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
}

// simulated startup state of the features (fresh for each cycle)
static void sim_feature(Feat f, int requested, bool installed, bool runtime)
{
    FeatState& s = g_feat[f];
    s.requested = requested; s.installed = false; s.runtime = false; s.on = 0; s.nslot = 0; s.npatch = 0;
    if (!installed) return;
    g_slot[f] = (void*)&g_detourMark[f];
    memcpy(g_fakeCode[f], "\xE9\x11\x22\x33\x44", 5);
    feat_add_slot(f, &g_slot[f], (void*)&g_detourMark[f], (void*)&g_trampMark[f]);
    feat_add_patch(f, g_fakeCode[f]);
    feat_ready(f, runtime);
}
static void sim_mixed()
{
    for (int f = 0; f < F_COUNT; ++f) sim_feature((Feat)f, 0, false, false);
    sim_feature(F_SST, 2, true, true);          // runtime (relay)
    sim_feature(F_ICM, 1, true, true);
    sim_feature(F_OCCL, 1, true, true);
    sim_feature(F_OCCLSNAP, 1, true, true);     // flag feature
    g_feat[F_OCCLSNAP].nslot = 0;
    sim_feature(F_POSTTICK, 1, true, false);    // installed but startup-fixed (like pcb_decode without a TLS slot)
    sim_feature(F_PCBWRAP, 1, true, true);      // its bytes get overwritten by "another mod" during the cycle
    sim_feature(F_CMDSORT, 1, true, true);
    sim_feature(F_RAYTRI, 1, true, true);
    sim_feature(F_ALLOC, 1, true, true);
    sim_feature(F_PTSKIP, 1, true, true);
    g_feat[F_PTSKIP].nslot = 0;
    sim_feature(F_CHAINWAKE, 1, true, true);
    sim_feature(F_STAGING, 1, true, true);
    sim_feature(F_FRUSTUM, 1, true, true);
    sim_feature(F_CULLOPT, 1, true, true);
    sim_feature(F_SKINNING, 1, true, true);
    // q40: requested 0 (not installed) -> a wish for the next start
}
static void sim_all_on()
{
    for (int f = 0; f < F_COUNT; ++f) sim_feature((Feat)f, f == F_SST ? 2 : 1, true, true);
    g_feat[F_OCCLSNAP].nslot = 0;
    g_feat[F_PTSKIP].nslot = 0;
}

// one full cycle: start, icon, window, clicks, keys, segments, auto-save, language, reset, stop
static void cycle(int n, bool verbose)
{
    sim_mixed();
    ui::g_langMode = ui::LANG_KO;
    reset_ui_counters();
    check(ui_start(true), "cycle %d: ui_start (test mode)", n);
    check(WaitForSingleObject(ui::g_ready, 5000) == WAIT_OBJECT_0 && ui::g_hidden.load() != nullptr, "cycle %d: tray thread ready, hidden window", n);
    const bool hasTray = FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr;
    check((!hasTray || ui::g_iconAdded.load() == 1) && ui::g_iconSmall != nullptr && ui::g_iconBig != nullptr
              && FindResourceW(nullptr, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(14) /* RT_GROUP_ICON */) != nullptr,
          "cycle %d: Shell_NotifyIconW(NIM_ADD) %s (embedded icon small=%p big=%p)", n,
          hasTray ? "ok" : "skipped (no Shell_TrayWnd on this desktop)", (void*)ui::g_iconSmall, (void*)ui::g_iconBig);
    PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
    const bool opened = wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
    check(opened && ui::g_d2dOk && ui::g_paintErrors.load() == 0, "cycle %d: status window open, Direct2D DC (DIBSection, no swapchain) painted %d frame(s), 0 errors", n,
          ui::g_paints.load());
    auto size_matches = [](float dipW, float dipH) {
        if (!ui::g_win) return false;
        RECT rc; GetClientRect(ui::g_win, &rc);
        const float k = ui::g_scale * ui::g_dpi / 96.0f;
        const int ew = (int)(dipW * k + 0.5f), eh = (int)(dipH * k + 0.5f);
        return abs((int)rc.right - ew) <= 2 && abs((int)rc.bottom - eh) <= 2;
    };
    if (verbose && ui::g_win) {
        RECT rc; GetClientRect(ui::g_win, &rc);
        const ui::MasterState ms = ui::master_state();
        printf("    | window %ldx%ld px, dpi %u, content scale %.2f, fixed dark, tab %d, master %d/%d on\n",
               rc.right, rc.bottom, ui::g_dpi, ui::g_scale, ui::g_tab, ms.onCount, ms.total);
    }
    // TAB_BASIC: compact 560x348 + master switch + frame latency segments (auto-saved)
    check(ui::g_tab == ui::TAB_BASIC && size_matches(560.0f, 348.0f), "cycle %d: starts on TAB_BASIC (560x348 scaled)", n);
    check(click(ui::H_MASTER, 0) && g_feat[F_SST].on.load() == 0 && g_feat[F_ICM].on.load() == 0 && g_feat[F_SKINNING].on.load() == 0 && g_feat[F_POSTTICK].on.load() == 1 && ui::g_saves.load() == 1,
          "cycle %d: click master -> OFF + auto-saved", n);
    check(click(ui::H_MASTER, 0) && g_feat[F_SST].on.load() == 1 && g_feat[F_ICM].on.load() == 1 && g_feat[F_SKINNING].on.load() == 1 && ui::g_saves.load() == 2,
          "cycle %d: click master -> ON + auto-saved", n);
    // frame latency segments on TAB_BASIC: 기본(0) / 1 / 2 / 3
    check(click(ui::H_SEG, 3) && ui::g_wantLat == 3, "cycle %d: segment 3 -> dxgi_max_latency wish 3", n);
    check(click(ui::H_SEG, 0) && ui::g_wantLat == 0, "cycle %d: segment '기본' -> 0", n);
    check(click(ui::H_SEG, 2) && ui::g_wantLat == 2, "cycle %d: segment 2 -> 2", n);
    // switch to TAB_DETAIL: resizes to 680x598 scaled (group headers + 2-line description area)
    check(click(ui::H_TAB, ui::TAB_DETAIL) && ui::g_tab == ui::TAB_DETAIL && size_matches(680.0f, 598.0f),
          "cycle %d: switch to TAB_DETAIL (680x598 scaled)", n);
    // mouse: sst_prefilter (runtime relay)
    check(click(ui::H_TILE, F_SST) && g_slot[F_SST] == (void*)&g_trampMark[F_SST] && g_feat[F_SST].on.load() == 0 && tile_has(F_SST, L"꺼짐 (원본 코드)"),
          "cycle %d: click sst_prefilter -> OFF: relay slot = trampoline, tile '꺼짐 (원본 코드)'", n);
    check(click(ui::H_TILE, F_SST) && g_slot[F_SST] == (void*)&g_detourMark[F_SST] && g_feat[F_SST].on.load() == 1 && tile_has(F_SST, L"켜짐"),
          "cycle %d: click sst_prefilter -> ON: relay slot = detour, tile '켜짐'", n);
    // keyboard: the click focused the tile (no ring for mouse focus); Space switches it; Tab / arrows move the focus
    check(ui::g_focus == ui::H_TILE * 100 + F_SST && !ui::g_focusVisible, "cycle %d: the clicked tile has the focus (no focus ring after a click)", n);
    key(VK_SPACE);
    check(g_slot[F_SST] == (void*)&g_trampMark[F_SST] && ui::g_focusVisible, "cycle %d: Space -> sst_prefilter OFF, focus ring shown", n);
    key(VK_SPACE);
    check(g_slot[F_SST] == (void*)&g_detourMark[F_SST], "cycle %d: Space -> sst_prefilter ON", n);
    key(VK_TAB);
    check(ui::g_focus == ui::H_TILE * 100 + F_ICM, "cycle %d: Tab -> next tile (icm_batch)", n);
    key(VK_RETURN);
    check(g_slot[F_ICM] == (void*)&g_trampMark[F_ICM], "cycle %d: Enter -> icm_batch OFF", n);
    key(VK_RETURN);
    key(VK_UP);
    check(g_slot[F_ICM] == (void*)&g_detourMark[F_ICM] && ui::g_focus == ui::H_TILE * 100 + F_SST, "cycle %d: Enter -> icm_batch ON, Up -> back to sst_prefilter", n);
    // flag feature: occl_snapshot
    check(click(ui::H_TILE, F_OCCLSNAP) && g_feat[F_OCCLSNAP].on.load() == 0 && g_occlCur.p.load() == nullptr,
          "cycle %d: click occl_snapshot -> OFF (flag cleared, snapshot withdrawn)", n);
    // installed but startup-fixed: only the wish changes
    check(click(ui::H_TILE, F_POSTTICK) && g_feat[F_POSTTICK].on.load() == 1 && ui::g_want[F_POSTTICK] == 0 && tile_has(F_POSTTICK, L"다음 실행부터 꺼짐"),
          "cycle %d: click a startup-fixed feature -> state kept, tile '다음 실행부터 꺼짐'", n);
    // not installed at startup (q40 requested 0): a wish for the next start
    check(click(ui::H_TILE, F_Q40) && ui::g_want[F_Q40] == 1 && !g_feat[F_Q40].installed && tile_has(F_Q40, L"다음 실행부터 켜짐"),
          "cycle %d: click q40 (ini 0, not installed) -> tile '비활성 상태 - 다음 실행부터 켜짐'", n);
    // another mod overwrites pcb_wrapper's patch bytes: the tile shows it and can no longer be switched
    g_fakeCode[F_PCBWRAP][1] ^= 0x5A;
    redraw();
    check(tile_has(F_PCBWRAP, L"다른 모드가 덮어씀") && !strcmp(feat_state(F_PCBWRAP), "OVERWRITTEN"),
          "cycle %d: patch bytes changed under us -> tile '다른 모드가 덮어씀', state OVERWRITTEN", n);
    const void* before = g_slot[F_PCBWRAP];
    check(click(ui::H_TILE, F_PCBWRAP) && g_slot[F_PCBWRAP] == before && g_feat[F_PCBWRAP].on.load() == 1, "cycle %d: overwritten tile ignores clicks", n);
    check(!tile_has(F_Q32, L"패턴 불일치"), "cycle %d: q32_batch resolved (no '패턴 불일치')", n);
    // switch to TAB_INFO: resizes to 560x600 scaled, diagnostic format, copy, language switch, auto-saved ini, reset
    check(click(ui::H_TAB, ui::TAB_INFO) && ui::g_tab == ui::TAB_INFO && size_matches(560.0f, 600.0f),
          "cycle %d: switch to TAB_INFO (560x600 scaled)", n);
    wchar_t diag[2048];
    const size_t dlen = ui::format_diag(diag, ARRAYSIZE(diag));
    check(dlen > 100 && wcsstr(diag, L"sst_prefilter") != nullptr && wcsstr(diag, L"+") != nullptr,
          "cycle %d: format_diag contains feature keys and RVA offsets (%zu chars)", n, dlen);
    const int copiesBefore = ui::g_copies.load();
    const bool copyClicked = click(ui::H_BTN, ui::B_COPY);
    const bool copyOk = (ui::g_copies.load() == copiesBefore + 1) || (wcscmp(ui::g_msg, ui::S().msgCopyFail) == 0);
    check(copyClicked && copyOk, "cycle %d: click '진단 정보 복사' incremented copies (%d -> %d)", n, copiesBefore, ui::g_copies.load());
    // language switching on TAB_INFO (instant + auto-saved)
    wchar_t langBuf[16] = {};
    check(click(ui::H_LANG, ui::LANG_EN) && !ui::is_ko(), "cycle %d: switch language -> English", n);
    GetPrivateProfileStringW(L"swiftcast", L"ui_lang", L"", langBuf, ARRAYSIZE(langBuf), ui::g_iniPath);
    check(wcscmp(langBuf, L"en") == 0, "cycle %d: auto-saved ui_lang=en", n);
    check(click(ui::H_LANG, ui::LANG_KO) && ui::is_ko(), "cycle %d: switch language -> Korean", n);
    GetPrivateProfileStringW(L"swiftcast", L"ui_lang", L"", langBuf, ARRAYSIZE(langBuf), ui::g_iniPath);
    check(wcscmp(langBuf, L"ko") == 0, "cycle %d: auto-saved ui_lang=ko", n);
    redraw();
    check(ui::g_paintErrors.load() == 0 && ui::g_paints.load() > 3, "cycle %d: %d frames painted after the changes, 0 errors", n, ui::g_paints.load());
    check(ui::g_saves.load() >= 10 && !ui::g_dirty, "cycle %d: settings auto-saved (%d saves)", n, ui::g_saves.load());
    const int sst = GetPrivateProfileIntW(L"swiftcast", L"sst_prefilter", -1, ui::g_iniPath);
    const int pt = GetPrivateProfileIntW(L"swiftcast", L"posttick_prefetch", -1, ui::g_iniPath);
    const int sn = GetPrivateProfileIntW(L"swiftcast", L"occl_snapshot", -1, ui::g_iniPath);
    const int q40 = GetPrivateProfileIntW(L"swiftcast", L"q40", -1, ui::g_iniPath);
    const int cs = GetPrivateProfileIntW(L"swiftcast", L"cmd_sort", -1, ui::g_iniPath);
    const int rt = GetPrivateProfileIntW(L"swiftcast", L"raytri_batch", -1, ui::g_iniPath);
    const int al = GetPrivateProfileIntW(L"swiftcast", L"alloc_lock", -1, ui::g_iniPath);
    const int ps = GetPrivateProfileIntW(L"swiftcast", L"posttick_skip_idle", -1, ui::g_iniPath);
    const int cw = GetPrivateProfileIntW(L"swiftcast", L"worker_chain_wake", -1, ui::g_iniPath);
    const int sp = GetPrivateProfileIntW(L"swiftcast", L"staging_pool", -1, ui::g_iniPath);
    const int lat = GetPrivateProfileIntW(L"swiftcast", L"dxgi_max_latency", -1, ui::g_iniPath);
    const int tray = GetPrivateProfileIntW(L"swiftcast", L"ui_tray", -1, ui::g_iniPath);
    check(sst == 2 && pt == 0 && sn == 0 && q40 == 1 && cs == 1 && rt == 1 && al == 1 && ps == 1 && cw == 1 && sp == 1 && lat == 2 && tray == 1,
          "cycle %d: auto-saved ini values sst_prefilter=%d posttick_prefetch=%d occl_snapshot=%d q40=%d cmd_sort=%d raytri_batch=%d alloc_lock=%d pt_skip=%d chain_wake=%d staging=%d lat=%d tray=%d",
          n, sst, pt, sn, q40, cs, rt, al, ps, cw, sp, lat, tray);
    // Reset Defaults is two-step: the first click only arms it, the second (within 3 s) restores enabled features ON +
    // latency 2 (from 3) while keeping language; any other action in between disarms it
    click(ui::H_TAB, ui::TAB_BASIC); click(ui::H_SEG, 3); click(ui::H_TAB, ui::TAB_INFO);
    check(click(ui::H_BTN, ui::B_RESET) && ui::g_resetArmUntil != 0 && ui::g_wantLat == 3 && g_feat[F_OCCLSNAP].on.load() == 0,
          "cycle %d: Reset Defaults first click only arms (nothing changed)", n);
    click(ui::H_LANG, ui::LANG_KO);
    check(ui::g_resetArmUntil == 0, "cycle %d: another action disarms Reset Defaults", n);
    click(ui::H_BTN, ui::B_RESET);
    check(click(ui::H_BTN, ui::B_RESET) && ui::g_resetArmUntil == 0 && g_feat[F_OCCLSNAP].on.load() == 1 && ui::g_want[F_POSTTICK] == 1 && ui::g_wantLat == 2 && ui::g_langMode == ui::LANG_KO,
          "cycle %d: Reset Defaults second click restores features & latency=2, preserves language", n);
    check(GetPrivateProfileIntW(L"swiftcast", L"posttick_prefetch", -1, ui::g_iniPath) == 1 && GetPrivateProfileIntW(L"swiftcast", L"occl_snapshot", -1, ui::g_iniPath) == 1 &&
          GetPrivateProfileIntW(L"swiftcast", L"dxgi_max_latency", -1, ui::g_iniPath) == 2,
          "cycle %d: Reset Defaults auto-saved to ini", n);
    const int expectDel = ui::g_iconAdded.load();
    const bool stopped = ui_stop(5000);
    check(stopped && ui::g_iconDeleted.load() == expectDel && ui::g_threadExit.load() == 1 && ui::g_hidden.load() == nullptr && ui::g_win == nullptr,
          "cycle %d: ui_stop -> NIM_DELETE (%d/%d), windows destroyed, WM_QUIT, thread ended", n, ui::g_iconDeleted.load(), expectDel);
}

// client area -> PNG (through a BMP and python's PIL when available; the BMP stays otherwise)
static bool shot(const wchar_t* dir, const wchar_t* name)
{
    HWND w = ui::g_win;
    RECT rc; GetClientRect(w, &rc);
    const int W = rc.right, H = rc.bottom;
    HDC wdc = GetDC(w), mdc = CreateCompatibleDC(wdc);
    BITMAPINFO bi = {}; bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bm = CreateDIBSection(wdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mdc, bm);
    const BOOL ok = PrintWindow(w, mdc, PW_CLIENTONLY | PW_RENDERFULLCONTENT);
    SelectObject(mdc, old);
    wchar_t bmp[MAX_PATH]; swprintf_s(bmp, L"%s\\%s.bmp", dir, name);
    bool wrote = false;
    if (ok && bits) {
        BITMAPFILEHEADER fh = {}; fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(BITMAPINFOHEADER);
        fh.bfSize = fh.bfOffBits + (DWORD)W * H * 4;
        HANDLE f = CreateFileW(bmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            DWORD n;
            wrote = WriteFile(f, &fh, sizeof(fh), &n, nullptr) && WriteFile(f, &bi.bmiHeader, sizeof(bi.bmiHeader), &n, nullptr) &&
                    WriteFile(f, bits, (DWORD)W * H * 4, &n, nullptr);
            CloseHandle(f);
        }
    }
    DeleteObject(bm); DeleteDC(mdc); ReleaseDC(w, wdc);
    if (!wrote) return false;
    wchar_t cmd[3 * MAX_PATH];
    swprintf_s(cmd, L"python -c \"import sys,os;from PIL import Image;Image.open(sys.argv[1]).convert('RGB').save(sys.argv[2]);os.remove(sys.argv[1])\" \"%s\" \"%s\\%s.png\"",
               bmp, dir, name);
    STARTUPINFOW si = {sizeof(si)}; PROCESS_INFORMATION pi;
    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 20000);
        DWORD ec = 1; GetExitCodeProcess(pi.hProcess, &ec);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        if (ec != 0 && GetFileAttributesW(bmp) == INVALID_FILE_ATTRIBUTES) return false;
    }
    printf("    screenshot %ls\\%ls.png (%dx%d)\n", dir, name, W, H);
    return true;
}

static HWND g_fakeGame;
static LRESULT CALLBACK fake_proc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    bool noGame = false;
    const wchar_t* shotDirArg = nullptr;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--no-game") == 0) noGame = true;
        else shotDirArg = argv[i];
    }
    // status from the resolver on a read-only mapping of the retail exe unless --no-game is passed
    if (!noGame) {
        uint8_t* base = test_map_and_resolve(swiftcast_retail_exe(), false, nullptr, 0);
        if (!base) return 2;
    }
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    wchar_t tmpDir[MAX_PATH]; wcscpy_s(tmpDir, tmp);
    size_t tmpLen = wcslen(tmpDir);
    if (tmpLen > 0 && tmpDir[tmpLen - 1] == L'\\') tmpDir[tmpLen - 1] = 0;

    // config auto-creation check: missing ini -> write defaults & resolve relative log_dir; existing partial ini -> preserve & keep omitted OFF
    {
        wchar_t cfgIni[MAX_PATH];
        swprintf_s(cfgIni, L"%s\\swiftcast_cfg_test.ini", tmpDir);
        DeleteFileW(cfgIni);
        load_config_from(cfgIni, tmpDir);
        bool defOk = (GetFileAttributesW(cfgIni) != INVALID_FILE_ATTRIBUTES) && (g_cfg.maxLatency == 2) && (g_cfg.ui == 1);
        for (int f = 0; f < F_COUNT && defOk; ++f) defOk = (g_cfg.feat[f] == kFeat[f].iniOnVal);
        wchar_t expLog[MAX_PATH]; swprintf_s(expLog, L"%s\\swiftcast_logs", tmpDir);
        defOk = defOk && (_wcsicmp(g_cfg.logDir, expLog) == 0);
        check(defOk, "missing ini auto-creates defaults (%d features) and portable log_dir", F_COUNT);

        // existing partial ini must NOT be overwritten, and omitted keys stay 0
        HANDLE hf = CreateFileW(cfgIni, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        const char partial[] = "[swiftcast]\r\nsst_prefilter=2\r\n";
        DWORD nw = 0; if (hf != INVALID_HANDLE_VALUE) { WriteFile(hf, partial, sizeof(partial) - 1, &nw, nullptr); CloseHandle(hf); }
        load_config_from(cfgIni, tmpDir);
        check(g_cfg.sst == 2 && g_cfg.q40 == 0 && g_cfg.maxLatency == 0 && g_cfg.ui == 0,
              "existing partial ini preserves omitted features as OFF");
        DeleteFileW(cfgIni);
    }

    swprintf_s(g_cfg.iniPath, L"%sswiftcast_ui_selftest.ini", tmp);
    wcscpy_s(g_cfg.logDir, tmp);
    DeleteFileW(g_cfg.iniPath);
    g_cfg.maxLatency = 2;
    g_latBefore = 3; g_latApplied = 2;
    sim_mixed();
    char st[8192]; status_json(st, sizeof(st));
    if (!noGame)
        check(strstr(st, "\"exe\": \"Retail\"") && strstr(st, "\"resolved\": 21"), "status json: Retail, 21 resolved (%zu bytes)", strlen(st));
    else {
        check(strstr(st, "\"resolved\": 0") != nullptr, "status json (--no-game): 0 resolved (%zu bytes)", strlen(st));
        for (int t = 0; t < aob::T_COUNT; ++t) {
            g_res.ok[t] = true;
            g_res.rva[t] = 0x10000u + (uint32_t)t * 0x100u;
        }
    }

    // language auto-detection check: Korean Windows -> Korean, non-Korean Windows -> English
    ui::g_langMode = ui::LANG_AUTO;
    const bool expectWinKo = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_KOREAN;
    check(ui::is_ko() == expectWinKo, "auto language matches Windows UI language (Korean=%s)", expectWinKo ? "yes" : "no");

    DWORD h0, g0, u0; counts(&h0, &g0, &u0);
    printf("\n[cycle 1]\n");
    cycle(1, true);
    DWORD h1, g1, u1; counts(&h1, &g1, &u1);
    printf("\n[cycle 2]\n");
    cycle(2, false);
    printf("\n[cycle 3]\n");
    cycle(3, false);
    DWORD h3, g3, u3; counts(&h3, &g3, &u3);
    printf("\n[batch toggle]\n");
    sim_mixed();
    g_fakeCode[F_PCBWRAP][1] ^= 0x5A;   // overwritten before opening: intact check excludes F_PCBWRAP from batch toggle
    reset_ui_counters();
    ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
    PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
    wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
    click(ui::H_TAB, ui::TAB_DETAIL);
    const void* owSlot = g_slot[F_PCBWRAP];
    check(click(ui::H_BTN, ui::B_ALL)
              && g_feat[F_SST].on.load() == 0 && g_slot[F_SST] == (void*)&g_trampMark[F_SST]
              && g_feat[F_ICM].on.load() == 0 && g_slot[F_ICM] == (void*)&g_trampMark[F_ICM]
              && g_feat[F_OCCL].on.load() == 0 && g_slot[F_OCCL] == (void*)&g_trampMark[F_OCCL]
              && g_feat[F_OCCLSNAP].on.load() == 0 && g_occlCur.p.load() == nullptr
              && g_feat[F_CMDSORT].on.load() == 0 && g_slot[F_CMDSORT] == (void*)&g_trampMark[F_CMDSORT]
              && g_feat[F_RAYTRI].on.load() == 0 && g_slot[F_RAYTRI] == (void*)&g_trampMark[F_RAYTRI]
              && g_feat[F_ALLOC].on.load() == 0 && g_slot[F_ALLOC] == (void*)&g_trampMark[F_ALLOC]
              && g_feat[F_PTSKIP].on.load() == 0
              && g_feat[F_CHAINWAKE].on.load() == 0 && g_slot[F_CHAINWAKE] == (void*)&g_trampMark[F_CHAINWAKE]
              && g_feat[F_STAGING].on.load() == 0 && g_slot[F_STAGING] == (void*)&g_trampMark[F_STAGING]
              && g_feat[F_FRUSTUM].on.load() == 0 && g_slot[F_FRUSTUM] == (void*)&g_trampMark[F_FRUSTUM]
              && g_feat[F_CULLOPT].on.load() == 0 && g_slot[F_CULLOPT] == (void*)&g_trampMark[F_CULLOPT]
              && g_feat[F_SKINNING].on.load() == 0 && g_slot[F_SKINNING] == (void*)&g_trampMark[F_SKINNING]
              && g_feat[F_POSTTICK].on.load() == 1
              && g_feat[F_PCBWRAP].on.load() == 1 && g_slot[F_PCBWRAP] == owSlot
              && !g_feat[F_Q40].installed,
          "batch OFF: live+intact -> OFF (trampoline), fixed/overwritten/uninstalled untouched");
    redraw();
    check(click(ui::H_BTN, ui::B_ALL)
              && g_feat[F_SST].on.load() == 1 && g_slot[F_SST] == (void*)&g_detourMark[F_SST]
              && g_feat[F_ICM].on.load() == 1 && g_slot[F_ICM] == (void*)&g_detourMark[F_ICM]
              && g_feat[F_OCCL].on.load() == 1 && g_slot[F_OCCL] == (void*)&g_detourMark[F_OCCL]
              && g_feat[F_OCCLSNAP].on.load() == 1
              && g_feat[F_CMDSORT].on.load() == 1 && g_slot[F_CMDSORT] == (void*)&g_detourMark[F_CMDSORT]
              && g_feat[F_RAYTRI].on.load() == 1 && g_slot[F_RAYTRI] == (void*)&g_detourMark[F_RAYTRI]
              && g_feat[F_ALLOC].on.load() == 1 && g_slot[F_ALLOC] == (void*)&g_detourMark[F_ALLOC]
              && g_feat[F_PTSKIP].on.load() == 1
              && g_feat[F_CHAINWAKE].on.load() == 1 && g_slot[F_CHAINWAKE] == (void*)&g_detourMark[F_CHAINWAKE]
              && g_feat[F_STAGING].on.load() == 1 && g_slot[F_STAGING] == (void*)&g_detourMark[F_STAGING]
              && g_feat[F_FRUSTUM].on.load() == 1 && g_slot[F_FRUSTUM] == (void*)&g_detourMark[F_FRUSTUM]
              && g_feat[F_CULLOPT].on.load() == 1 && g_slot[F_CULLOPT] == (void*)&g_detourMark[F_CULLOPT]
              && g_feat[F_SKINNING].on.load() == 1 && g_slot[F_SKINNING] == (void*)&g_detourMark[F_SKINNING]
              && g_feat[F_PCBWRAP].on.load() == 1 && g_slot[F_PCBWRAP] == owSlot
              && ui::g_paintErrors.load() == 0,
          "batch ON: live+intact restored ON (detour), 0 paint errors");
    SendMessageW(ui::g_win, WM_KEYDOWN, 'T', 0);   // without Ctrl: must NOT toggle
    check(g_feat[F_SST].on.load() == 1, "bare 'T' key does not trigger batch toggle");
    ui_stop(5000);
    printf("\n[clean exit paths]\n");
    const bool hasTray = FindWindowW(L"Shell_TrayWnd", nullptr) != nullptr;
    // WM_CLOSE to the hidden window
    reset_ui_counters();
    ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
    PostMessageW(ui::g_hidden.load(), WM_CLOSE, 0, 0);
    check(WaitForSingleObject(ui::g_thread, 5000) == WAIT_OBJECT_0 && ui::g_iconDeleted.load() == ui::g_iconAdded.load() && (!hasTray || ui::g_iconDeleted.load() == 1),
          "WM_CLOSE -> NIM_DELETE + thread end");
    ui_stop(1000);
    // test-mode timeout (the window is open)
    reset_ui_counters();
    ui::g_testTimeoutMs = 1500;
    ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
    PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
    check(WaitForSingleObject(ui::g_thread, 8000) == WAIT_OBJECT_0 && ui::g_iconDeleted.load() == ui::g_iconAdded.load() && (!hasTray || ui::g_iconDeleted.load() == 1) && ui::g_win == nullptr,
          "auto timeout (1.5 s) -> WM_CLOSE path, window destroyed, icon deleted");
    ui_stop(1000);
    ui::g_testTimeoutMs = 20000;
    // Esc closes the status window only (the tray icon stays)
    reset_ui_counters();
    ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
    PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
    wait_for([] { return ui::g_win != nullptr; }, 5000);
    key(VK_ESCAPE);
    check(ui::g_win == nullptr && ui::g_hidden.load() != nullptr && ui::g_iconDeleted.load() == 0, "Esc -> status window closed, tray icon kept");
    ui_stop(5000);
    // Pending next-launch INI preservation check via ui::load_want_from_ini()
    {
        sim_mixed();
        ui::g_want[F_Q40] = 0; ui::g_wantLat = 1;
        WritePrivateProfileStringW(L"swiftcast", L"q40", L"0", g_cfg.iniPath);
        WritePrivateProfileStringW(L"swiftcast", L"dxgi_max_latency", L"3", g_cfg.iniPath);
        ui::g_want[F_Q40] = 1; ui::g_wantLat = 2;
        ui::load_want_from_ini();
        check(ui::g_want[F_Q40] == 0 && ui::g_wantLat == 3,
              "ui::load_want_from_ini() preserves pending next-launch edits from swiftcast.ini");
    }
    // the game window goes away (non-test mode: watch for the FFXIVGAME window of this process)
    WNDCLASSW wc = {}; wc.lpfnWndProc = fake_proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"FFXIVGAME";
    RegisterClassW(&wc);
    g_fakeGame = CreateWindowExW(WS_EX_TOOLWINDOW, L"FFXIVGAME", L"fake game window", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, wc.hInstance, nullptr);
    reset_ui_counters();
    ui_start(false); WaitForSingleObject(ui::g_ready, 5000);
    check(wait_for([] { return ui::g_gameWnd == g_fakeGame; }, 3000), "watch: found this process's FFXIVGAME window");
    DestroyWindow(g_fakeGame);
    check(WaitForSingleObject(ui::g_thread, 3000) == WAIT_OBJECT_0 && ui::g_iconDeleted.load() == ui::g_iconAdded.load() && (!hasTray || ui::g_iconDeleted.load() == 1),
          "game window destroyed -> icon removed, thread ended");
    ui_stop(1000);
    ui::g_gameWnd = nullptr;
    UnregisterClassW(L"FFXIVGAME", wc.hInstance);
    DWORD h4, g4, u4; counts(&h4, &g4, &u4);
    printf("\n[resources] handles / GDI / USER: before %lu/%lu/%lu, after cycle 1 %lu/%lu/%lu, after cycle 3 %lu/%lu/%lu, at the end %lu/%lu/%lu\n", h0, g0, u0,
           h1, g1, u1, h3, g3, u3, h4, g4, u4);
    check(h3 <= h1 && g3 <= g1 && u3 <= u1, "no growth over cycles 2-3 (handles %ld, GDI %ld, USER %ld)", (long)h3 - (long)h1, (long)g3 - (long)g1,
          (long)u3 - (long)u1);
    // the first UI lifetime leaves per-process caches of the system (shell32, DirectWrite font cache); later ones nothing
    check(h4 <= h1 && g4 <= g1 && u4 <= u1, "no growth over the 6 later UI lifetimes (handles %ld, GDI %ld, USER %ld vs after cycle 1)",
          (long)h4 - (long)h1, (long)g4 - (long)g1, (long)u4 - (long)u1);

    // screenshots: fixed dark theme — Korean 3 tabs + mixed states + English 3 tabs
    wchar_t dir[MAX_PATH];
    if (shotDirArg) {
        wcscpy_s(dir, shotDirArg);
        CreateDirectoryW(dir, nullptr);
    } else {
        GetModuleFileNameW(nullptr, dir, MAX_PATH);
        wchar_t* s = wcsrchr(dir, L'\\'); if (s) *s = 0;
        wcscat_s(dir, L"\\reports");
        CreateDirectoryW(dir, nullptr);
        wcscat_s(dir, L"\\retail_port");
        CreateDirectoryW(dir, nullptr);
    }
    printf("\n[screenshots]\n");
    sim_all_on();
    ui::g_langMode = ui::LANG_KO;
    reset_ui_counters();
    ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
    PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
    wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_basic") && ui::g_paintErrors.load() == 0, "TAB_BASIC (KO) rendered and captured");
    click(ui::H_TAB, ui::TAB_DETAIL);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, 0, MAKELPARAM(100, 125));
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_detail") && ui::g_paintErrors.load() == 0, "TAB_DETAIL (KO) rendered and captured");
    click(ui::H_TAB, ui::TAB_INFO);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, 0, MAKELPARAM(1, 1));
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_info") && ui::g_paintErrors.load() == 0, "TAB_INFO (KO) rendered and captured");
    ui_stop(5000);

    // English screenshots
    ui::g_langMode = ui::LANG_EN;
    reset_ui_counters();
    ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
    PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
    wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_basic_en") && ui::g_paintErrors.load() == 0, "TAB_BASIC (EN) rendered and captured");
    click(ui::H_TAB, ui::TAB_DETAIL);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, 0, MAKELPARAM(100, 125));
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_detail_en") && ui::g_paintErrors.load() == 0, "TAB_DETAIL (EN) rendered and captured");
    click(ui::H_TAB, ui::TAB_INFO);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, 0, MAKELPARAM(1, 1));
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_info_en") && ui::g_paintErrors.load() == 0, "TAB_INFO (EN) rendered and captured");
    ui_stop(5000);

    // mixed states on TAB_DETAIL (KO): switched off, next-start wishes, overwritten patch, not installed
    sim_mixed();
    ui::g_langMode = ui::LANG_KO;
    reset_ui_counters();
    ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
    PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
    wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
    click(ui::H_TAB, ui::TAB_DETAIL);
    click(ui::H_TILE, F_SST); click(ui::H_TILE, F_POSTTICK); click(ui::H_TILE, F_Q40);
    g_fakeCode[F_PCBWRAP][1] ^= 0x5A;
    SendMessageW(ui::g_win, WM_MOUSEMOVE, 0, MAKELPARAM(1, 1));
    Sleep(400);
    redraw();
    Sleep(200);
    check(ui::g_win && shot(dir, L"ui_states") && ui::g_paintErrors.load() == 0, "mixed states rendered and captured");
    ui_stop(5000);
    DeleteFileW(g_cfg.iniPath);
    printf("\nui self-test: %s (%d failed checks)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
