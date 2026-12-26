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
static uint8_t g_fakeCode[F_COUNT][16];             // "patched game bytes" of the simulated features (16B for FF 25 tests)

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
    ui::g_iconAdded = 0; ui::g_iconDeleted = 0; ui::g_balloons = 0; ui::g_saves = 0; ui::g_copies = 0;
    ui::g_threadExit = 0; ui::g_paints = 0; ui::g_paintErrors = 0;
}
// a real click: WM_LBUTTONDOWN / UP at the item's centre (client pixels, as the window maps them back)
static bool click(int kind, int idx)
{
    POINT p;
    if (!ui::hit_point(kind, idx, &p)) return false;
    SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(p.x, p.y));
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
static bool wstr_icontains(const wchar_t* hay, const wchar_t* needle)
{
    if (!hay || !needle || !*needle) return false;
    const size_t nlen = wcslen(needle);
    for (const wchar_t* p = hay; *p; ++p)
        if (_wcsnicmp(p, needle, nlen) == 0) return true;
    return false;
}
static void redraw()
{
    SendMessageW(ui::g_win, WM_TIMER, ui::TIMER_REFRESH, 0);
    SendMessageW(ui::g_win, ui::WM_UI_SYNC_PAINT, 0, 0);
}

// simulated startup state of the features (fresh for each cycle)
static void sim_feature(Feat f, int requested, bool installed, bool runtime)
{
    FeatState& s = g_feat[f];
    s.requested = requested; s.installed = false; s.runtime = false; s.on = 0; s.nslot = 0; s.npatch = 0;
    g_featSeen[f].seen = 0; g_featSeen[f].tracked = 0;
    if (!installed) return;
    g_slot[f] = (void*)&g_detourMark[f];
    memset(g_fakeCode[f], 0x90, sizeof(g_fakeCode[f]));
    memcpy(g_fakeCode[f], "\xE9\x11\x22\x33\x44", 5);
    feat_add_slot(f, &g_slot[f], (void*)&g_detourMark[f], (void*)&g_trampMark[f]);
    feat_add_patch(f, g_fakeCode[f]);
    feat_ready(f, runtime);
    if (f != F_RAYSPHERE) feat_track(f);
}
static void sim_overwrite_ff25(Feat f, const void* target)
{
    static const uint8_t kJmp[6] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
    memcpy(g_fakeCode[f], kJmp, 6);
    const uintptr_t addr = (uintptr_t)target;
    memcpy(g_fakeCode[f] + 6, &addr, 8);
}
static const void* kernel32_code_addr()
{
    HMODULE hk = GetModuleHandleW(L"kernel32.dll");
    return hk ? (const uint8_t*)hk + 0x1000 : nullptr;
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
    // TAB_BASIC: fixed 680x628 + master switch + frame latency segments (auto-saved)
    RECT wr0 = {}, rc0 = {};
    if (ui::g_win) { GetWindowRect(ui::g_win, &wr0); GetClientRect(ui::g_win, &rc0); }
    check(ui::g_tab == ui::TAB_BASIC && size_matches(ui::kWinW, ui::kWinH),
          "cycle %d: starts on TAB_BASIC (fixed %.0fx%.0f scaled)", n, ui::kWinW, ui::kWinH);
    POINT noClosePt = {};
    check(!ui::hit_point(ui::H_BTN, ui::B_COUNT, &noClosePt) && ui::B_COUNT == 6,
          "cycle %d: Close button removed (Esc and title bar X close window)", n);
    check(click(ui::H_MASTER, 0) && g_feat[F_SST].on.load() == 0 && g_feat[F_ICM].on.load() == 0 && g_feat[F_SKINNING].on.load() == 0 && g_feat[F_POSTTICK].on.load() == 1 && ui::g_saves.load() == 1,
          "cycle %d: click master -> OFF + auto-saved", n);
    check(click(ui::H_MASTER, 0) && g_feat[F_SST].on.load() == 1 && g_feat[F_ICM].on.load() == 1 && g_feat[F_SKINNING].on.load() == 1 && ui::g_saves.load() == 2,
          "cycle %d: click master -> ON + auto-saved", n);
    // frame latency segments on TAB_BASIC: 기본(0) / 1 / 2 / 3
    check(click(ui::H_SEG, 3) && ui::g_wantLat == 3, "cycle %d: segment 3 -> dxgi_max_latency wish 3", n);
    check(click(ui::H_SEG, 0) && ui::g_wantLat == 0, "cycle %d: segment '기본' -> 0", n);
    check(click(ui::H_SEG, 2) && ui::g_wantLat == 2, "cycle %d: segment 2 -> 2", n);
    // switch to TAB_DETAIL: fixed 680x628 (no resize or reposition on tab switch) + 4 group headers
    check(click(ui::H_TAB, ui::TAB_DETAIL) && ui::g_tab == ui::TAB_DETAIL && size_matches(ui::kWinW, ui::kWinH),
          "cycle %d: switch to TAB_DETAIL (fixed %.0fx%.0f scaled)", n, ui::kWinW, ui::kWinH);
    RECT wr1 = {}, rc1 = {};
    if (ui::g_win) { GetWindowRect(ui::g_win, &wr1); GetClientRect(ui::g_win, &rc1); }
    check(wr1.left == wr0.left && wr1.top == wr0.top && rc1.right == rc0.right && rc1.bottom == rc0.bottom,
          "cycle %d: TAB_BASIC -> TAB_DETAIL keeps exact window position and size", n);
    bool grpOk = (ui::GRP_COUNT == 5) &&
                 (ui::g_grpCount[0] == 8 && ui::g_grpCount[1] == 4 && ui::g_grpCount[2] == 3 && ui::g_grpCount[3] == 4 && ui::g_grpCount[4] == 6) &&
                 (ui::g_grpHdrR[2].l > ui::g_grpHdrR[0].r) &&
                 (ui::g_detailHintY + 20.0f <= ui::kWinH - 34.0f);
    for (int g = 0; g < ui::GRP_COUNT && grpOk; ++g)
        grpOk = ui::g_grpHdrR[g].r > ui::g_grpHdrR[g].l && ui::g_grpHdrR[g].b > ui::g_grpHdrR[g].t;
    check(grpOk, "cycle %d: TAB_DETAIL has 5 group headers (8/4/3/4/6 features across 2 columns, hintY=%.1f)", n, ui::g_detailHintY);
    {
        const int prevW = ui::g_warnCount;
        ui::g_warnCount = 1;
        ui::layout();
        const bool warnFitOk = (ui::g_detailHintY + 20.0f <= ui::kWinH - 34.0f);
        ui::g_warnCount = prevW;
        ui::layout();
        check(warnFitOk, "cycle %d: TAB_DETAIL fits inside 680x628 with mismatch banner active (no footer overlap)", n);
    }
    // hover tooltip popover on a tile, then clear via WM_MOUSELEAVE (avoid TrackMouseEvent racing physical cursor)
    POINT sstPt = {};
    const bool hasSstPt = ui::hit_point(ui::H_TILE, F_SST, &sstPt);
    const float kHover = ui::g_scale * ui::g_dpi / 96.0f;
    const bool hitMatches = hasSstPt && ui::hit(sstPt.x / kHover, sstPt.y / kHover) == ui::H_TILE * 100 + F_SST;
    if (hitMatches) {
        SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(sstPt.x, sstPt.y));
        SendMessageW(ui::g_win, ui::WM_UI_SYNC_PAINT, 0, 0);
    }
    const int hoverHot = ui::g_hot, hoverTip = ui::g_tooltipTile, hoverVis = ui::g_focusVisible ? 1 : 0;
    const bool tipHoverOk = hitMatches && ui::g_tooltipTile == F_SST &&
                            ui::g_tooltipR.r > ui::g_tooltipR.l && ui::g_tooltipR.b > ui::g_tooltipR.t &&
                            ui::g_tooltipR.l >= 0.0f && ui::g_tooltipR.r <= ui::kWinW &&
                            ui::g_tooltipR.t >= 0.0f && ui::g_tooltipR.b <= ui::kWinH;
    SendMessageW(ui::g_win, WM_MOUSELEAVE, 0, 0);
    SendMessageW(ui::g_win, ui::WM_UI_SYNC_PAINT, 0, 0);
    check(tipHoverOk && ui::g_tooltipTile == -1,
          "cycle %d: tile hover shows clamped tooltip popover and clears on mouse leave (hot=%d tip=%d vis=%d)",
          n, hoverHot, hoverTip, hoverVis);
    // mouse: sst_prefilter (runtime relay)
    check(click(ui::H_TILE, F_SST) && g_slot[F_SST] == (void*)&g_trampMark[F_SST] && g_feat[F_SST].on.load() == 0 && tile_has(F_SST, L"꺼짐 (게임 원본)"),
          "cycle %d: click sst_prefilter -> OFF: relay slot = trampoline, tile '꺼짐 (게임 원본)'", n);
    check(click(ui::H_TILE, F_SST) && g_slot[F_SST] == (void*)&g_detourMark[F_SST] && g_feat[F_SST].on.load() == 1 && tile_has(F_SST, L"켜짐"),
          "cycle %d: click sst_prefilter -> ON: relay slot = detour, tile '켜짐'", n);
    // keyboard: the click focused the tile (no ring for mouse focus); Space switches it; Tab / arrows move the focus
    check(ui::g_focus == ui::H_TILE * 100 + F_SST && !ui::g_focusVisible, "cycle %d: the clicked tile has the focus (no focus ring after a click)", n);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(1, 1));
    key(VK_SPACE);
    redraw();
    check(g_slot[F_SST] == (void*)&g_trampMark[F_SST] && ui::g_focusVisible && ui::g_tooltipTile == F_SST,
          "cycle %d: Space -> sst_prefilter OFF, focus ring + keyboard tooltip shown (hot=%d tip=%d vis=%d)",
          n, ui::g_hot, ui::g_tooltipTile, ui::g_focusVisible ? 1 : 0);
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
    check(click(ui::H_TILE, F_Q40) && ui::g_want[F_Q40] == 1 && !g_feat[F_Q40].installed &&
              tile_has(F_Q40, L"시작 시 꺼짐") && tile_has(F_Q40, L"다음 실행부터 켜짐"),
          "cycle %d: click q40 (ini 0, not installed) -> tile '시작 시 꺼짐 - 다음 실행부터 켜짐'", n);
    // another mod overwrites pcb_wrapper's patch bytes (redirected to kernel32.dll): tile shows it and ignores clicks
    sim_overwrite_ff25(F_PCBWRAP, kernel32_code_addr());
    redraw();
    check(tile_has(F_PCBWRAP, L"다른 모드가 덮어씀") && !strcmp(feat_state(F_PCBWRAP), "OVERWRITTEN"),
          "cycle %d: patch bytes changed under us -> tile '다른 모드가 덮어씀', state OVERWRITTEN", n);
    const void* before = g_slot[F_PCBWRAP];
    check(click(ui::H_TILE, F_PCBWRAP) && g_slot[F_PCBWRAP] == before && g_feat[F_PCBWRAP].on.load() == 1, "cycle %d: overwritten tile ignores clicks", n);
    check(!tile_has(F_Q32, L"버전 불일치"), "cycle %d: q32_batch resolved (no '버전 불일치')", n);
    // switch to TAB_INFO: fixed 680x628 (Status card removed), diagnostic format with overwriter, copy, language switch, auto-saved ini, reset
    check(click(ui::H_TAB, ui::TAB_INFO) && ui::g_tab == ui::TAB_INFO && size_matches(ui::kWinW, ui::kWinH),
          "cycle %d: switch to TAB_INFO (fixed %.0fx%.0f scaled)", n, ui::kWinW, ui::kWinH);
    RECT wr2 = {}, rc2 = {};
    if (ui::g_win) { GetWindowRect(ui::g_win, &wr2); GetClientRect(ui::g_win, &rc2); }
    check(wr2.left == wr0.left && wr2.top == wr0.top && rc2.right == rc0.right && rc2.bottom == rc0.bottom &&
              ui::g_langCard.t == 106.0f && ui::g_actionCard.t > ui::g_langCard.b && ui::g_aboutCard.t > ui::g_actionCard.b,
          "cycle %d: TAB_INFO keeps fixed size/pos and Status card is removed (Language card at top)", n);
    wchar_t diag[3072];
    const size_t dlen = ui::format_diag(diag, ARRAYSIZE(diag));
    check(dlen > 100 && wcsstr(diag, L"sst_prefilter") != nullptr && wcsstr(diag, L"+") != nullptr && wstr_icontains(diag, L"[kernel32.dll]"),
          "cycle %d: format_diag contains feature keys, RVA offsets, and overwriter module (%zu chars)", n, dlen);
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

static bool shot_toast(const wchar_t* dir, const wchar_t* name)
{
    ui::g_langMode = ui::LANG_KO;
    wchar_t body[128];
    swprintf_s(body, ui::S().balloonHkOnFmt, L"Ctrl+Shift+F12");
    HDC mdc = nullptr; HBITMAP dib = nullptr; HGDIOBJ old = nullptr; void* bits = nullptr;
    int W = 0, H = 0;
    if (!ui::render_toast_dib(L"Swiftcast", body, ui::TOAST_ON, 96, &mdc, &dib, &old, &bits, &W, &H)) return false;

    // Composite premultiplied BGRA over #141414 so rounded corners and shadow are visible in PNG
    uint8_t* px = (uint8_t*)bits;
    for (int i = 0; i < W * H; ++i) {
        uint8_t* p = px + i * 4;
        const int a = p[3];
        const int inv = 255 - a;
        const int bg = (20 * inv + 127) / 255;
        p[0] = (uint8_t)((p[0] + bg) > 255 ? 255 : (p[0] + bg));
        p[1] = (uint8_t)((p[1] + bg) > 255 ? 255 : (p[1] + bg));
        p[2] = (uint8_t)((p[2] + bg) > 255 ? 255 : (p[2] + bg));
        p[3] = 255;
    }
    SelectObject(mdc, old);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader); bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    wchar_t bmp[MAX_PATH]; swprintf_s(bmp, L"%s\\%s.bmp", dir, name);
    bool wrote = false;
    BITMAPFILEHEADER fh = {}; fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(BITMAPINFOHEADER);
    fh.bfSize = fh.bfOffBits + (DWORD)W * H * 4;
    HANDLE f = CreateFileW(bmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f != INVALID_HANDLE_VALUE) {
        DWORD n;
        wrote = WriteFile(f, &fh, sizeof(fh), &n, nullptr) && WriteFile(f, &bi.bmiHeader, sizeof(bi.bmiHeader), &n, nullptr) &&
                WriteFile(f, bits, (DWORD)W * H * 4, &n, nullptr);
        CloseHandle(f);
    }
    DeleteObject(dib); DeleteDC(mdc);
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
        bool defOk = (GetFileAttributesW(cfgIni) != INVALID_FILE_ATTRIBUTES) && (g_cfg.maxLatency == 2) && (g_cfg.ui == 1) && (g_cfg.uiToast == 1) && (g_cfg.firstRun == 1) &&
                     (g_cfg.gpuV28 == 0) && (g_cfg.gpuV28Interval == 2) && (g_cfg.gpuCsmFar == 0) &&
                     (g_cfg.gpuRefract == 0) && (g_cfg.cpuCrowdAnim == 0) && (g_cfg.gpuAutoBypass == 1);
        for (int f = 0; f < F_COUNT && defOk; ++f) defOk = (g_cfg.feat[f] == kFeat[f].iniOnVal);
        wchar_t expLog[MAX_PATH]; swprintf_s(expLog, L"%s\\swiftcast_logs", tmpDir);
        wchar_t hkDef[64] = {}; GetPrivateProfileStringW(L"swiftcast", L"ui_hotkey", L"", hkDef, ARRAYSIZE(hkDef), cfgIni);
        defOk = defOk && (_wcsicmp(g_cfg.logDir, expLog) == 0) && (_wcsicmp(hkDef, L"ctrl+shift+f12") == 0);
        check(defOk, "missing ini auto-creates defaults (%d features), firstRun=1, ui_toast=1, ui_hotkey=ctrl+shift+f12, portable log_dir", F_COUNT);

        // existing partial ini must NOT be overwritten, omitted features stay 0, and omitted ui_toast stays ON (1)
        HANDLE hf = CreateFileW(cfgIni, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        const char partial[] = "[swiftcast]\r\nsst_prefilter=2\r\n";
        DWORD nw = 0; if (hf != INVALID_HANDLE_VALUE) { WriteFile(hf, partial, sizeof(partial) - 1, &nw, nullptr); CloseHandle(hf); }
        load_config_from(cfgIni, tmpDir);
        check(g_cfg.sst == 2 && g_cfg.q40 == 0 && g_cfg.maxLatency == 0 && g_cfg.ui == 0 && g_cfg.uiToast == 1 && g_cfg.firstRun == 0,
              "existing partial ini preserves omitted features as OFF, keeps ui_toast=1, sets firstRun=0");

        // explicit ui_toast=0 disables startup/hotkey toast popups
        WritePrivateProfileStringW(L"swiftcast", L"ui_toast", L"0", cfgIni);
        load_config_from(cfgIni, tmpDir);
        check(g_cfg.uiToast == 0, "explicit ui_toast=0 respected");
        g_cfg.uiToast = 1;

        // Q-1: full v1.1.0 INI (all 20 CPU keys present, no cfg_ver, no gpu_* keys) auto-enables GPU 4 features
        // while preserving explicit CPU overrides (occl=0)
        {
            HANDLE hv = CreateFileW(cfgIni, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            char v11[2048];
            int vo = snprintf(v11, sizeof(v11), "[swiftcast]\r\n");
            for (int f = 0; f < F_GPU_COPY; ++f)
                vo += snprintf(v11 + vo, sizeof(v11) - vo, "%s=%u\r\n", kFeat[f].key, f == F_OCCL ? 0u : (unsigned)kFeat[f].iniOnVal);
            DWORD vw = 0;
            if (hv != INVALID_HANDLE_VALUE) { WriteFile(hv, v11, (DWORD)vo, &vw, nullptr); CloseHandle(hv); }
            load_config_from(cfgIni, tmpDir);
            check(g_cfg.occl == 0 && g_cfg.gpuCopy == 1 && g_cfg.gpuShadow == 1 && g_cfg.gpuQuery == 1 && g_cfg.gpuBatch == 1 &&
                  g_cfg.boneSpin == 1 && g_cfg.gpuV28 == 0,
                  "Q-1: full v1.1.0 INI upgrade enables GPU 4 + bone_spinlock while keeping occl=0 and perceptual=0");
        }

        // Q-2: full v1.2.0 INI (cfg_ver=2, all 24 keys present, gpu_copy_dedup=0, omitting bone_spinlock)
        // auto-enables bone_spinlock=1 while preserving explicit overrides and perceptual=0
        {
            HANDLE hv = CreateFileW(cfgIni, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            char v12[2048];
            int vo = snprintf(v12, sizeof(v12), "[swiftcast]\r\ncfg_ver=2\r\n");
            for (int f = 0; f < F_BONESPIN; ++f)
                vo += snprintf(v12 + vo, sizeof(v12) - vo, "%s=%u\r\n", kFeat[f].key, f == F_GPU_COPY ? 0u : (unsigned)kFeat[f].iniOnVal);
            DWORD vw = 0;
            if (hv != INVALID_HANDLE_VALUE) { WriteFile(hv, v12, (DWORD)vo, &vw, nullptr); CloseHandle(hv); }
            load_config_from(cfgIni, tmpDir);
            check(g_cfg.gpuCopy == 0 && g_cfg.boneSpin == 1 && g_cfg.gpuV28 == 0,
                  "Q-2: full v1.2.0 INI upgrade enables bone_spinlock while keeping gpu_copy_dedup=0 and perceptual=0");
        }

        // L-1: save_ini() upgrades ANSI INI to UTF-16LE BOM so mixed Unicode paths round-trip losslessly
        {
            HANDLE ha = CreateFileW(cfgIni, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            const char ansiIni[] = "[swiftcast]\r\ncfg_ver=1\r\n";
            DWORD aw = 0;
            if (ha != INVALID_HANDLE_VALUE) { WriteFile(ha, ansiIni, sizeof(ansiIni) - 1, &aw, nullptr); CloseHandle(ha); }
            load_config_from(cfgIni, tmpDir);
            wcscpy_s(ui::g_iniPath, cfgIni);
            const wchar_t* uniPath = L"C:\\Mods\\한글_テストー_测试_é.dll";
            dlss_bridge::set_custom_dll(uniPath);
            const bool savedUni = ui::save_ini();
            const int savedVer = GetPrivateProfileIntW(L"swiftcast", L"cfg_ver", 0, cfgIni);
            load_config_from(cfgIni, tmpDir);
            check(savedUni && savedVer == 3 && _wcsicmp(g_cfg.dlssCustomDll, uniPath) == 0,
                  "L-1: UTF-16LE BOM INI writes cfg_ver=3 and preserves mixed Unicode custom DLL path");
            dlss_bridge::set_custom_dll(L"");
        }
        DeleteFileW(cfgIni);
    }

    // unified data dir migration, SWIFTCAST_INI override, and open_log() fallback checks (isolated under tmpDir)
    {
        auto clean_tree = [](auto&& self, const wchar_t* dir) -> void {
            wchar_t pat[MAX_PATH];
            if (_snwprintf_s(pat, _countof(pat), _TRUNCATE, L"%s\\*", dir) <= 0) return;
            WIN32_FIND_DATAW fd = {};
            HANDLE hf = FindFirstFileW(pat, &fd);
            if (hf != INVALID_HANDLE_VALUE) {
                do {
                    if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
                    wchar_t child[MAX_PATH];
                    if (_snwprintf_s(child, _countof(child), _TRUNCATE, L"%s\\%s", dir, fd.cFileName) <= 0) continue;
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY)
                        SetFileAttributesW(child, fd.dwFileAttributes & ~FILE_ATTRIBUTE_READONLY);
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) self(self, child);
                    else DeleteFileW(child);
                } while (FindNextFileW(hf, &fd));
                FindClose(hf);
            }
            SetFileAttributesW(dir, FILE_ATTRIBUTE_NORMAL);
            RemoveDirectoryW(dir);
        };

        // 1) one-time legacy migration (including read-only legacy file)
        wchar_t legacyIni[MAX_PATH], dataDir[MAX_PATH], dataIni[MAX_PATH], dataLog[MAX_PATH];
        swprintf_s(legacyIni, L"%s\\swiftcast_legacy_test.ini", tmpDir);
        swprintf_s(dataDir, L"%s\\swiftcast_data_test", tmpDir);
        swprintf_s(dataIni, L"%s\\swiftcast.ini", dataDir);
        swprintf_s(dataLog, L"%s\\swiftcast_logs", dataDir);
        clean_tree(clean_tree, dataDir);
        SetFileAttributesW(legacyIni, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(legacyIni);
        HANDLE hl = CreateFileW(legacyIni, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        const char legContent[] = "[swiftcast]\r\nsst_prefilter=2\r\ndxgi_max_latency=1\r\n";
        DWORD nlw = 0;
        if (hl != INVALID_HANDLE_VALUE) { WriteFile(hl, legContent, sizeof(legContent) - 1, &nlw, nullptr); CloseHandle(hl); }
        SetFileAttributesW(legacyIni, FILE_ATTRIBUTE_READONLY);

        load_config_from(dataIni, dataDir, legacyIni);
        const DWORD dataAttr = GetFileAttributesW(dataIni);
        const bool migRun1 = g_cfg.migratedLegacyIni == 1 && g_cfg.firstRun == 0 &&
                             _wcsicmp(g_cfg.iniPath, dataIni) == 0 && path_is_file(dataIni) &&
                             dataAttr != INVALID_FILE_ATTRIBUTES && (dataAttr & FILE_ATTRIBUTE_READONLY) == 0 &&
                             g_cfg.sst == 2 && g_cfg.maxLatency == 1 && g_cfg.q40 == 0 &&
                             _wcsicmp(g_cfg.logDir, dataLog) == 0;
        check(migRun1, "legacy migration run 1: copies read-only legacy INI, clears read-only, preserves settings");

        WritePrivateProfileStringW(L"swiftcast", L"dxgi_max_latency", L"3", dataIni);
        load_config_from(dataIni, dataDir, legacyIni);
        check(g_cfg.migratedLegacyIni == 0 && g_cfg.firstRun == 0 && g_cfg.maxLatency == 3,
              "legacy migration run 2: existing target INI is never overwritten by legacy file");

        // 2) SWIFTCAST_INI environment override
        wchar_t envDir[MAX_PATH], envIni[MAX_PATH], envLog[MAX_PATH];
        swprintf_s(envDir, L"%s\\swiftcast_env_test", tmpDir);
        swprintf_s(envIni, L"%s\\custom.ini", envDir);
        swprintf_s(envLog, L"%s\\swiftcast_logs", envDir);
        clean_tree(clean_tree, envDir);
        ensure_dir_recursive(envDir);
        HANDLE he = CreateFileW(envIni, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        const char envContent[] = "[swiftcast]\r\ndxgi_max_latency=1\r\n";
        DWORD new_ = 0;
        if (he != INVALID_HANDLE_VALUE) { WriteFile(he, envContent, sizeof(envContent) - 1, &new_, nullptr); CloseHandle(he); }

        wchar_t savedEnv[MAX_PATH] = {};
        const DWORD savedEnvLen = GetEnvironmentVariableW(L"SWIFTCAST_INI", savedEnv, MAX_PATH);
        SetEnvironmentVariableW(L"SWIFTCAST_INI", envIni);
        load_config();
        SetEnvironmentVariableW(L"SWIFTCAST_INI", (savedEnvLen > 0 && savedEnvLen < MAX_PATH) ? savedEnv : nullptr);
        check(_wcsicmp(g_cfg.iniPath, envIni) == 0 && _wcsicmp(g_cfg.logDir, envLog) == 0 &&
              g_cfg.maxLatency == 1 && g_cfg.migratedLegacyIni == 0 && g_cfg.firstRun == 0,
              "SWIFTCAST_INI override: loads custom INI path and resolves relative log_dir beside it");

        // 3) open_log() fallback when custom log_dir is unwritable
        wchar_t blocker[MAX_PATH];
        swprintf_s(blocker, L"%s\\swiftcast_ro_blocker", tmpDir);
        DeleteFileW(blocker);
        HANDLE hb = CreateFileW(blocker, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hb != INVALID_HANDLE_VALUE) CloseHandle(hb);
        const HANDLE savedLog = g_log;
        wchar_t savedLogPath[MAX_PATH] = {};
        wcscpy_s(savedLogPath, g_logPath);
        swprintf_s(g_cfg.logDir, L"%s\\swiftcast_logs", blocker);
        open_log(dataDir);
        const bool logOpened = g_log != INVALID_HANDLE_VALUE &&
                               _wcsicmp(g_cfg.logDir, dataLog) == 0 && path_is_file(g_logPath);
        DWORD logSize = 0;
        if (g_log != INVALID_HANDLE_VALUE) {
            logf("fallback log selftest ok");
            LARGE_INTEGER sz = {};
            if (GetFileSizeEx(g_log, &sz)) logSize = (DWORD)sz.LowPart;
            CloseHandle(g_log);
        }
        g_log = savedLog;
        wcscpy_s(g_logPath, savedLogPath);
        check(logOpened && logSize > 0, "open_log fallback: redirects unwritable logDir to dataDir\\swiftcast_logs (%lu bytes written)", logSize);

        // 4) clean up all temporary test artifacts
        SetFileAttributesW(legacyIni, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(legacyIni);
        DeleteFileW(blocker);
        clean_tree(clean_tree, dataDir);
        clean_tree(clean_tree, envDir);
        g_cfg.migratedLegacyIni = 0;
        g_cfg.firstRun = 0;
        g_cfg.uiToast = 1;
    }

    swprintf_s(g_cfg.iniPath, L"%sswiftcast_ui_selftest.ini", tmp);
    wcscpy_s(g_cfg.logDir, tmp);
    DeleteFileW(g_cfg.iniPath);
    g_cfg.maxLatency = 2;
    g_latBefore = 3; g_latApplied = 2;
    sim_mixed();
    char st[8192]; status_json(st, sizeof(st));
    if (!noGame) {
        char wantRes[32]; snprintf(wantRes, sizeof(wantRes), "\"resolved\": %d", (int)aob::T_COUNT);
        check(strstr(st, "\"exe\": \"Retail\"") && strstr(st, wantRes), "status json: Retail, %d resolved (%zu bytes)", (int)aob::T_COUNT, strlen(st));
    }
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
    // sim_mixed starts with some uninstalled features (want=0), so first B_ALL click turns ALL enabled features ON
    check(click(ui::H_BTN, ui::B_ALL)
              && g_feat[F_SST].on.load() == 1 && ui::g_want[F_SST] == 1
              && g_feat[F_POSTTICK].on.load() == 1 && ui::g_want[F_POSTTICK] == 1
              && !g_feat[F_Q40].installed && ui::g_want[F_Q40] == 1
              && !g_feat[F_GPU_COPY].installed && ui::g_want[F_GPU_COPY] == 1
              && g_feat[F_PCBWRAP].on.load() == 1 && g_slot[F_PCBWRAP] == owSlot,
          "batch ON (inclusive): live + fixed + off-at-startup wishes -> ON, overwritten untouched");
    redraw();
    // second click now sees wantOn == enTot, so it turns ALL enabled features OFF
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
              && g_feat[F_POSTTICK].on.load() == 1 && ui::g_want[F_POSTTICK] == 0
              && !g_feat[F_Q40].installed && ui::g_want[F_Q40] == 0
              && g_feat[F_PCBWRAP].on.load() == 1 && g_slot[F_PCBWRAP] == owSlot,
          "batch OFF (inclusive): live -> OFF, fixed/uninstalled wishes -> 0, overwritten untouched");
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
              && ui::g_want[F_POSTTICK] == 1 && ui::g_want[F_Q40] == 1
              && g_feat[F_PCBWRAP].on.load() == 1 && g_slot[F_PCBWRAP] == owSlot
              && ui::g_paintErrors.load() == 0,
          "batch ON restore: live+intact restored ON (detour), wishes=1, 0 paint errors");
    SendMessageW(ui::g_win, WM_KEYDOWN, 'T', 0);   // without Ctrl: must NOT toggle
    check(g_feat[F_SST].on.load() == 1, "bare 'T' key does not trigger batch toggle");
    ui_stop(5000);

    printf("\n[sections & overview]\n");
    {
        // (a) Per-section H_GRP toggles on TAB_DETAIL (incl. off-at-startup GRP_GPU & overwritten F_PCBWRAP in GRP_TERRAIN)
        sim_mixed();
        g_fakeCode[F_PCBWRAP][1] ^= 0x5A;
        ui::g_langMode = ui::LANG_KO;
        reset_ui_counters();
        ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
        PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
        wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
        click(ui::H_TAB, ui::TAB_DETAIL);
        const bool gpuOn = click(ui::H_GRP, ui::GRP_GPU)
                           && ui::g_want[F_GPU_COPY] == 1 && ui::g_want[F_GPU_SHADOW] == 1
                           && ui::g_want[F_GPU_QUERY] == 1 && ui::g_want[F_GPU_BATCH] == 1;
        const bool gpuOff = click(ui::H_GRP, ui::GRP_GPU)
                            && ui::g_want[F_GPU_COPY] == 0 && ui::g_want[F_GPU_SHADOW] == 0
                            && ui::g_want[F_GPU_QUERY] == 0 && ui::g_want[F_GPU_BATCH] == 0;
        const void* owSlot2 = g_slot[F_PCBWRAP];
        // GRP_TERRAIN starts partial (some uninstalled) -> first click turns all enabled ON, second turns OFF
        const bool terOn = click(ui::H_GRP, ui::GRP_TERRAIN)
                           && g_feat[F_SST].on.load() == 1 && ui::g_want[F_RAYSPHERE] == 1
                           && ui::g_want[F_PCBDEC] == 1 && g_slot[F_PCBWRAP] == owSlot2;
        const bool terOff = click(ui::H_GRP, ui::GRP_TERRAIN)
                            && g_feat[F_SST].on.load() == 0 && ui::g_want[F_RAYSPHERE] == 0
                            && ui::g_want[F_PCBDEC] == 0 && g_slot[F_PCBWRAP] == owSlot2;
        check(gpuOn && gpuOff && terOn && terOff,
              "H_GRP toggles GRP_GPU (off-at-startup) and GRP_TERRAIN (leaves overwritten F_PCBWRAP untouched)");

        // (c) TAB_BASIC overview controls: H_BASIC_GRP, H_BASIC_GO(0/1), H_BASIC_DLSS
        click(ui::H_TAB, ui::TAB_BASIC);
        const bool basicGrpOk = click(ui::H_BASIC_GRP, ui::GRP_GPU)
                                && ui::g_want[F_GPU_COPY] == 1 && ui::g_want[F_GPU_BATCH] == 1;
        const bool goDetailOk = click(ui::H_BASIC_GO, 0) && ui::g_tab == ui::TAB_DETAIL;
        click(ui::H_TAB, ui::TAB_BASIC);
        dlss_bridge::g_dlss.resolved.store(true);
        dlss_bridge::g_dlss.conflictOptiScaler.store(false);
        dlss_bridge::g_dlss.overrideOn.store(0);
        const bool basicDlssTogOk = click(ui::H_BASIC_DLSS, 0) && dlss_bridge::g_dlss.overrideOn.load() == 1
                                    && GetPrivateProfileIntW(L"swiftcast", L"dlss_override", -1, ui::g_iniPath) == 1;
        dlss_bridge::g_dlss.overrideOn.store(0);
        const bool goDlssOk = click(ui::H_BASIC_GO, 1) && ui::g_tab == ui::TAB_DLSS;
        check(basicGrpOk && goDetailOk && basicDlssTogOk && goDlssOk,
              "TAB_BASIC overview controls: H_BASIC_GRP, H_BASIC_GO(0->Details, 1->DLSS), H_BASIC_DLSS auto-save");
        ui_stop(5000);

        // (b) All-off-at-startup recovery: H_GRP, B_ALL, and H_MASTER
        for (int f = 0; f < F_COUNT; ++f) sim_feature((Feat)f, 0, false, false);
        reset_ui_counters();
        ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
        PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
        wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
        const ui::MasterState ms0 = ui::master_state();
        const bool mOn = click(ui::H_MASTER, 0) && ui::g_want[F_SST] == 1 && ui::g_want[F_GPU_COPY] == 1 && ui::g_want[F_Q40] == 1;
        const bool mOff = click(ui::H_MASTER, 0) && ui::g_want[F_SST] == 0 && ui::g_want[F_GPU_COPY] == 0 && ui::g_want[F_Q40] == 0;
        click(ui::H_TAB, ui::TAB_DETAIL);
        const bool grpRec = click(ui::H_GRP, ui::GRP_ANIM) && ui::g_want[F_Q40] == 1 && ui::g_want[F_SKINNING] == 1;
        const bool allOn = click(ui::H_BTN, ui::B_ALL) && ui::g_want[F_SST] == 1 && ui::g_want[F_GPU_COPY] == 1;
        const bool allOff = click(ui::H_BTN, ui::B_ALL) && ui::g_want[F_SST] == 0 && ui::g_want[F_GPU_COPY] == 0;
        check(ms0.enabledCount == 0 && ms0.wishEnabled == F_COUNT && mOn && mOff && grpRec && allOn && allOff,
              "all-off-at-startup recovery: H_MASTER, H_GRP, and B_ALL toggle next-launch wishes cleanly");
        ui_stop(5000);
    }

    printf("\n[overhaul features]\n");
    // 1) Activity tracking (feat_seen / feat_track / feat_activity / ui::activity_poll)
    {
        sim_all_on();
        const int untrk = feat_activity(F_RAYSPHERE);
        const int idle0 = feat_activity(F_SST);
        feat_seen(F_SST);
        const int seen1 = feat_activity(F_SST);
        const int idle1 = feat_activity(F_SST);
        feat_seen(F_ICM);
        ui::activity_poll();
        const int8_t pollSeen = ui::g_act[F_ICM];
        const int8_t pollUntrk = ui::g_act[F_RAYSPHERE];
        ui::activity_poll();
        const int8_t pollIdle = ui::g_act[F_ICM];
        check(untrk == -1 && idle0 == 0 && seen1 == 1 && idle1 == 0 &&
                  pollSeen == 1 && pollIdle == 0 && pollUntrk == -1,
              "activity tracking: untracked=-1, idle=0, feat_seen->1->0, ui::activity_poll updates g_act");
    }
    // 2) feat_overwriter: FF 25 -> kernel32.dll, E9 rel32 -> hop -> kernel32.dll, heap target -> false, unmapped -> false
    {
        sim_mixed();
        const void* k32Addr = kernel32_code_addr();
        sim_overwrite_ff25(F_PCBWRAP, k32Addr);
        wchar_t mod[64] = {};
        const bool okFF25 = feat_overwriter(F_PCBWRAP, mod, ARRAYSIZE(mod)) && _wcsicmp(mod, L"kernel32.dll") == 0;

        // Heap/non-module buffer: test direct heap target (no crash, false) and E9 rel32 -> FF 25 hop -> kernel32.dll
        uint8_t* mem = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        bool okHeap = false, okUnmap = false, okE9Hop = false;
        if (mem) {
            memset(mem, 0x90, 4096);
            sim_overwrite_ff25(F_PCBWRAP, mem + 64);
            mod[0] = L'X';
            okHeap = !feat_overwriter(F_PCBWRAP, mod, ARRAYSIZE(mod)) && mod[0] == 0;

            sim_overwrite_ff25(F_PCBWRAP, (const void*)(uintptr_t)0x1234u);
            mod[0] = L'X';
            okUnmap = !feat_overwriter(F_PCBWRAP, mod, ARRAYSIZE(mod)) && mod[0] == 0;

            // Patch at mem+0 -> E9 rel32 to mem+0x80 -> FF 25 [rip+0] -> kernel32.dll
            memcpy(mem, "\x90\x90\x90\x90\x90", 5);
            g_feat[F_PCBWRAP].patchAt[0] = mem;
            memcpy(g_feat[F_PCBWRAP].patchBytes[0], mem, 5);
            g_feat[F_PCBWRAP].patchLen[0] = 5;
            mem[0] = 0xE9;
            const int32_t rel = 0x80 - 5;
            memcpy(mem + 1, &rel, 4);
            static const uint8_t kJmp[6] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
            memcpy(mem + 0x80, kJmp, 6);
            const uintptr_t ka = (uintptr_t)k32Addr;
            memcpy(mem + 0x86, &ka, 8);
            mod[0] = 0;
            okE9Hop = feat_overwriter(F_PCBWRAP, mod, ARRAYSIZE(mod)) && _wcsicmp(mod, L"kernel32.dll") == 0;
            VirtualFree(mem, 0, MEM_RELEASE);
        }
        check(okFF25 && okE9Hop && okHeap && okUnmap,
              "feat_overwriter: FF 25 & E9+hop resolve kernel32.dll; heap and unmapped targets return false safely");
    }
    // 3) Hotkey parsing: ctrl+shift+f12, none, alt+a, invalid specs
    {
        ui::Hotkey hk1 = {}, hkNone = {}, hkAlt = {}, hkBad = {};
        const bool pDef = ui::parse_hotkey(L"ctrl+shift+f12", &hk1) && hk1.valid && !hk1.disabled &&
                          hk1.mods == (MOD_CONTROL | MOD_SHIFT) && hk1.vk == VK_F12 && wcscmp(hk1.label, L"Ctrl+Shift+F12") == 0;
        const bool pNone = ui::parse_hotkey(L"none", &hkNone) && hkNone.disabled && !hkNone.valid;
        const bool pAlt = ui::parse_hotkey(L"alt+a", &hkAlt) && hkAlt.valid && hkAlt.mods == MOD_ALT && hkAlt.vk == 'A' &&
                          wcscmp(hkAlt.label, L"Alt+A") == 0;
        const bool pInv = !ui::parse_hotkey(L"a", &hkBad) && !ui::parse_hotkey(L"ctrl+bogus", &hkBad) &&
                          !ui::parse_hotkey(L"", &hkBad) && !ui::parse_hotkey(L"ctrl+ctrl+f1", &hkBad);
        check(pDef && pNone && pAlt && pInv,
              "hotkey parsing: ctrl+shift+f12, none, alt+a valid; bare letter/invalid specs rejected");
    }
    // 4) firstRun balloon suppression, hotkey trigger, tray menu status text, header pill jump, mismatch banner, ui_x/ui_y + WM_CLOSE
    {
        sim_mixed();
        sim_overwrite_ff25(F_PCBWRAP, kernel32_code_addr());
        g_cfg.firstRun = 1;
        ui::g_langMode = ui::LANG_KO;
        reset_ui_counters();
        ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
        check(ui::g_balloons.load() == 0 && !ui::g_hkRegistered,
              "g_test suppresses firstRun balloon and RegisterHotKey");
        PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
        wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);

        // tray menu status line (KO & EN)
        wchar_t msKo[128] = {}, msEn[128] = {};
        ui::menu_status_text(msKo, ARRAYSIZE(msKo));
        ui::g_langMode = ui::LANG_EN;
        ui::menu_status_text(msEn, ARRAYSIZE(msEn));
        ui::g_langMode = ui::LANG_KO;
        check(wcsstr(msKo, L"Swiftcast") != nullptr && wcsstr(msKo, L"/") != nullptr &&
                  wcsstr(msEn, L"Swiftcast") != nullptr && wcsstr(msEn, L"/") != nullptr,
              "tray menu status text formatted in KO and EN");

        // hotkey action toggles master OFF then ON + auto-saves (no balloon in g_test)
        const int s0 = ui::g_saves.load();
        const bool hkOff = ui::trigger_hotkey() && g_feat[F_SST].on.load() == 0 && g_feat[F_ICM].on.load() == 0 &&
                           ui::g_saves.load() == s0 + 1 && ui::g_balloons.load() == 0;
        const bool hkOn = ui::trigger_hotkey() && g_feat[F_SST].on.load() == 1 && g_feat[F_ICM].on.load() == 1 &&
                          ui::g_saves.load() == s0 + 2 && ui::g_balloons.load() == 0;
        check(hkOff && hkOn, "hotkey action toggles master OFF/ON + auto-saves with balloon suppressed in g_test");

        // header pill click -> jumps to Details and focuses + flashes first problem tile (F_PCBWRAP)
        redraw();
        const bool pillClickOk = ui::g_pillClickable && click(ui::H_PILL, 0) &&
                                 ui::g_tab == ui::TAB_DETAIL && ui::g_focus == ui::H_TILE * 100 + F_PCBWRAP &&
                                 ui::g_focusVisible && ui::g_flashTile == F_PCBWRAP && ui::g_flashUntil != 0;
        redraw();
        check(pillClickOk && ui::g_tooltipTile == F_PCBWRAP,
              "header pill click -> switches to Details, focuses/flashes first problem tile with tooltip");

        // mismatch banner when a tile is T_WARN (simulated by clearing g_res.ok[T_Q32C])
        const bool savedQ32Ok = g_res.ok[aob::T_Q32C];
        g_res.ok[aob::T_Q32C] = false;
        click(ui::H_TAB, ui::TAB_BASIC);
        redraw();
        POINT relPt = {};
        const bool banBasic = ui::g_warnCount >= 1 && ui::g_bannerR.b > ui::g_bannerR.t &&
                              ui::hit_point(ui::H_BTN, ui::B_RELEASE, &relPt) && click(ui::H_BTN, ui::B_RELEASE);
        click(ui::H_TAB, ui::TAB_DETAIL);
        redraw();
        const bool banDetail = ui::g_warnCount >= 1 && ui::g_bannerR.b > ui::g_bannerR.t &&
                               ui::hit_point(ui::H_BTN, ui::B_RELEASE, &relPt);
        g_res.ok[aob::T_Q32C] = savedQ32Ok;
        redraw();
        check(banBasic && banDetail && ui::g_warnCount == 0,
              "patch-mismatch banner + Releases button shown on General and Details for T_WARN, cleared on restore");

        // window position save + restore + off-screen rejection + WM_CLOSE on status window
        RECT curWr = {}; GetWindowRect(ui::g_win, &curWr);
        int lx = 0, ly = 0;
        const bool savedPos = ui::save_win_pos(ui::g_win) && ui::load_win_pos(&lx, &ly) && lx == curWr.left && ly == curWr.top;
        WritePrivateProfileStringW(L"swiftcast", L"ui_x", L"-99999", ui::g_iniPath);
        WritePrivateProfileStringW(L"swiftcast", L"ui_y", L"-99999", ui::g_iniPath);
        const bool rejectedOff = !ui::load_win_pos(&lx, &ly);

        POINT origin = {0, 0};
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY), &mi);
        const int wantX = (int)mi.rcWork.left + 40, wantY = (int)mi.rcWork.top + 40;
        wchar_t sx[24], sy[24]; swprintf_s(sx, L"%d", wantX); swprintf_s(sy, L"%d", wantY);
        SendMessageW(ui::g_win, WM_CLOSE, 0, 0);
        const bool wmCloseOk = wait_for([] { return ui::g_win == nullptr; }, 3000) &&
                               ui::g_hidden.load() != nullptr && ui::g_iconDeleted.load() == 0;
        WritePrivateProfileStringW(L"swiftcast", L"ui_x", sx, ui::g_iniPath);
        WritePrivateProfileStringW(L"swiftcast", L"ui_y", sy, ui::g_iniPath);
        PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
        const bool reopened = wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
        RECT restWr = {};
        if (ui::g_win) GetWindowRect(ui::g_win, &restWr);
        check(savedPos && rejectedOff && wmCloseOk && reopened && restWr.left == wantX && restWr.top == wantY,
              "ui_x/ui_y save, off-screen rejection, WM_CLOSE (keeps tray), and restore (%ld,%ld == %d,%d)",
              restWr.left, restWr.top, wantX, wantY);

        ui_stop(5000);
        g_cfg.firstRun = 0;
        WritePrivateProfileStringW(L"swiftcast", L"ui_x", nullptr, g_cfg.iniPath);
        WritePrivateProfileStringW(L"swiftcast", L"ui_y", nullptr, g_cfg.iniPath);
    }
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
    // the game window goes away (non-test mode: watch for the FFXIVGAME window of this process, + deferred startup toast)
    WNDCLASSW wc = {}; wc.lpfnWndProc = fake_proc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"FFXIVGAME";
    RegisterClassW(&wc);
    g_fakeGame = CreateWindowExW(WS_EX_TOOLWINDOW, L"FFXIVGAME", L"fake game window", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, wc.hInstance, nullptr);
    reset_ui_counters();
    g_cfg.uiToast = 1; g_cfg.firstRun = 0;
    ui_start(false); WaitForSingleObject(ui::g_ready, 5000);
    const bool foundFakeGame = wait_for([] { return ui::g_gameWnd == g_fakeGame; }, 3000);
    check(foundFakeGame, "watch: found this process's FFXIVGAME window");
    const bool hiddenSuppressed = ui::g_balloons.load() == 0;
    ShowWindow(g_fakeGame, SW_SHOWNOACTIVATE);
    const bool deferredToastOk = !hasTray || wait_for([] {
        return ui::g_balloons.load() == 1 && ui::g_toast != nullptr && IsWindowVisible(ui::g_toast) != FALSE;
    }, 3000);
    check(hiddenSuppressed && deferredToastOk && (!hasTray || !ui::g_startupToastPending),
          "startup toast deferred until FFXIVGAME is visible (+1s delay), then shown");
    DestroyWindow(g_fakeGame);
    check(WaitForSingleObject(ui::g_thread, 3000) == WAIT_OBJECT_0 && ui::g_toast == nullptr &&
              ui::g_iconDeleted.load() == ui::g_iconAdded.load() && (!hasTray || ui::g_iconDeleted.load() == 1),
          "game window destroyed -> icon removed, thread ended");
    ui_stop(1000);
    ui::g_gameWnd = nullptr;
    UnregisterClassW(L"FFXIVGAME", wc.hInstance);
    DWORD h4, g4, u4; counts(&h4, &g4, &u4);
    printf("\n[resources] handles / GDI / USER: before %lu/%lu/%lu, after cycle 1 %lu/%lu/%lu, after cycle 3 %lu/%lu/%lu, at the end %lu/%lu/%lu\n", h0, g0, u0,
           h1, g1, u1, h3, g3, u3, h4, g4, u4);
    check(h3 <= h1 + 4 && g3 <= g1 && u3 <= u1, "no growth over cycles 2-3 (handles %ld, GDI %ld, USER %ld)", (long)h3 - (long)h1, (long)g3 - (long)g1,
          (long)u3 - (long)u1);
    // the first UI lifetime leaves per-process caches of the system (shell32, DirectWrite font cache); later ones nothing (allow small transient OS threadpool jitter)
    check(h4 <= h1 + 4 && g4 <= g1 && u4 <= u1, "no growth over the 6 later UI lifetimes (handles %ld, GDI %ld, USER %ld vs after cycle 1)",
          (long)h4 - (long)h1, (long)g4 - (long)g1, (long)u4 - (long)u1);

    // native click-through Direct2D toast popup (instant update, no focus steal, clean destroy on stop)
    {
        sim_mixed();
        ui::g_langMode = ui::LANG_KO;
        reset_ui_counters();
        ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
        wcscpy_s(ui::g_toastBody, L"성능 최적화 켜짐 (Ctrl+Shift+F12)");
        SendMessageW(ui::g_hidden.load(), ui::WM_UI_TOAST_TEST, ui::TOAST_ON, 2000);
        const LONG_PTR ex = ui::g_toast ? GetWindowLongPtrW(ui::g_toast, GWL_EXSTYLE) : 0;
        const LONG_PTR wantEx = WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED;
        const bool firstOk = ui::g_toast != nullptr && IsWindowVisible(ui::g_toast) && ((ex & wantEx) == wantEx) && ui::g_balloons.load() == 1;
        wcscpy_s(ui::g_toastBody, L"성능 최적화 꺼짐 (Ctrl+Shift+F12)");
        SendMessageW(ui::g_hidden.load(), ui::WM_UI_TOAST_TEST, ui::TOAST_OFF, 2000);
        const bool repeatOk = ui::g_toast != nullptr && IsWindowVisible(ui::g_toast) && ui::g_balloons.load() == 2;
        ui_stop(5000);
        check(firstOk && repeatOk && ui::g_toast == nullptr,
              "native Direct2D toast: topmost+click-through+no-activate, instant repeat updates, clean destroy");
    }

    // startup status toast formatting across all 4 states (firstRun, active, all-off, attention)
    {
        wchar_t t[64] = {}, b[256] = {}, verW[32] = {};
        swprintf_s(verW, L"v%hs", SWIFTCAST_VERSION);
        ui::ToastTone tone = ui::TOAST_INFO;
        ULONGLONG hold = 0;
        const int prevFirst = g_cfg.firstRun;
        ui::g_langMode = ui::LANG_KO;

        // 1) firstRun
        sim_all_on();
        g_cfg.firstRun = 1;
        ui::format_startup_toast(t, ARRAYSIZE(t), b, ARRAYSIZE(b), &tone, &hold);
        const bool sFirst = wcsstr(t, verW) != nullptr && tone == ui::TOAST_INFO && hold == ui::kToastFirstRunMs && wcsstr(b, L"트레이") != nullptr;

        // 2) subsequent launch: active (no issues)
        g_cfg.firstRun = 0;
        ui::format_startup_toast(t, ARRAYSIZE(t), b, ARRAYSIZE(b), &tone, &hold);
        wchar_t wantActive[16] = {};
        swprintf_s(wantActive, L"%d/%d", (int)F_COUNT, (int)F_COUNT);
        const bool sActive = tone == ui::TOAST_ON && hold == ui::kToastStartupMs && wcsstr(b, wantActive) != nullptr;

        // 3) subsequent launch: all off (no issues)
        for (int f = 0; f < F_COUNT; ++f) g_feat[f].on.store(0);
        ui::format_startup_toast(t, ARRAYSIZE(t), b, ARRAYSIZE(b), &tone, &hold);
        const bool sOff = tone == ui::TOAST_OFF && hold == ui::kToastStartupMs && wcsstr(b, L"꺼짐") != nullptr;

        // 4) subsequent launch: mismatch / overwritten -> TOAST_WARN
        sim_mixed();
        sim_overwrite_ff25(F_PCBWRAP, kernel32_code_addr());
        ui::format_startup_toast(t, ARRAYSIZE(t), b, ARRAYSIZE(b), &tone, &hold);
        const bool sWarn = tone == ui::TOAST_WARN && hold == ui::kToastFirstRunMs && wcsstr(b, L"확인 필요") != nullptr;

        g_cfg.firstRun = prevFirst;
        check(sFirst && sActive && sOff && sWarn,
              "startup status toast formatting: firstRun, active, all-off, and attention/warn states");
    }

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
    feat_seen(F_POSTTICK); feat_seen(F_PTSKIP); feat_seen(F_STAGING); feat_seen(F_FRUSTUM);
    feat_seen(F_ALLOC); feat_seen(F_POSE); feat_seen(F_SKINNING); feat_seen(F_SST); feat_seen(F_ICM);
    ui::g_langMode = ui::LANG_KO;
    reset_ui_counters();
    ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
    PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
    wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_basic") && ui::g_paintErrors.load() == 0, "TAB_BASIC (KO) rendered and captured");
    click(ui::H_TAB, ui::TAB_DETAIL);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(1, 1));
    feat_seen(F_POSTTICK); feat_seen(F_PTSKIP); feat_seen(F_STAGING); feat_seen(F_FRUSTUM);
    feat_seen(F_ALLOC); feat_seen(F_POSE); feat_seen(F_SKINNING); feat_seen(F_SST); feat_seen(F_ICM);
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_detail") && ui::g_paintErrors.load() == 0, "TAB_DETAIL (KO) rendered and captured");
    // tooltip popover screenshot on TAB_DETAIL (KO)
    {
        feat_seen(F_SST);
        SendMessageW(ui::g_win, WM_TIMER, ui::TIMER_REFRESH, 0);
        POINT sstPt = {};
        if (ui::hit_point(ui::H_TILE, F_SST, &sstPt))
            SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(sstPt.x, sstPt.y));
        SendMessageW(ui::g_win, ui::WM_UI_SYNC_PAINT, 0, 0);
        check(ui::g_win && ui::g_tooltipTile == F_SST && shot(dir, L"ui_tooltip") && ui::g_paintErrors.load() == 0,
              "TAB_DETAIL tooltip popover (KO) rendered and captured");
        SendMessageW(ui::g_win, WM_MOUSELEAVE, 0, 0);
    }
    click(ui::H_TAB, ui::TAB_INFO);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(1, 1));
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_info") && ui::g_paintErrors.load() == 0, "TAB_INFO (KO) rendered and captured");
    // Extra Boost tab (KO): simulate real live in-game installed standby hooks so pills/dots reflect runtime behavior,
    // then test all 4 opt-in cards, vertical fit (with & without banner), interval selection, INI round-trip,
    // master isolation, format_diag telemetry, and Reset Defaults
    {
        static uint8_t fakeBoostJmp[16] = {0xE9, 0, 0, 0, 0, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC};
        static void* volatile fakeV28Slot = (void*)&fakeBoostJmp;
        static void* volatile fakeCsmSlot = (void*)&fakeBoostJmp;
        static void* volatile fakeRtSlot  = (void*)&fakeBoostJmp;
        static void* volatile fakeExSlot  = (void*)&fakeBoostJmp;

        const bool svExecInst = g_gpuExecHooksInstalled;
        uint8_t* svRtPatch = g_gpuRtPatchAt;
        uint8_t* svExPatch = g_gpuExecPatchAt;
        void* volatile* svRtSlot = g_gpuRtRelaySlot;
        void* volatile* svExSlot = g_gpuExecRelaySlot;
        const bool svSkinOn = g_skinLoopOn;
        struct BoostSave {
            bool v28Res, v28Inst, csmRes, csmInst, refRes, refInst, crdRes, crdInst;
            void* volatile* v28Slot; void* v28Det; void* v28Tramp; uint8_t* v28At; uint8_t v28Len;
            void* volatile* csmSlot; void* csmDet; void* csmTramp; uint8_t* csmAt; uint8_t csmLen;
            uint8_t v28Bytes[16], csmBytes[16];
        } svP = {
            gpu_perceptual::g_p.v28Resolved, gpu_perceptual::g_p.v28Installed,
            gpu_perceptual::g_p.csmResolved, gpu_perceptual::g_p.csmInstalled,
            gpu_perceptual::g_p.refractResolved, gpu_perceptual::g_p.refractInstalled,
            gpu_perceptual::g_p.crowdResolved, gpu_perceptual::g_p.crowdInstalled,
            gpu_perceptual::g_p.v28Slot, gpu_perceptual::g_p.v28Detour, gpu_perceptual::g_p.v28Tramp,
            gpu_perceptual::g_p.v28PatchAt, gpu_perceptual::g_p.v28PatchLen,
            gpu_perceptual::g_p.csmSlot, gpu_perceptual::g_p.csmDetour, gpu_perceptual::g_p.csmTramp,
            gpu_perceptual::g_p.csmPatchAt, gpu_perceptual::g_p.csmPatchLen,
            {}, {}
        };
        memcpy(svP.v28Bytes, gpu_perceptual::g_p.v28PatchBytes, 16);
        memcpy(svP.csmBytes, gpu_perceptual::g_p.csmPatchBytes, 16);

        g_gpuExecHooksInstalled = true;
        g_gpuRtPatchAt = fakeBoostJmp;
        g_gpuExecPatchAt = fakeBoostJmp;
        g_gpuRtRelaySlot = &fakeRtSlot;
        g_gpuExecRelaySlot = &fakeExSlot;
        g_skinLoopOn = true;

        gpu_perceptual::g_p.v28Resolved = true;     gpu_perceptual::g_p.v28Installed = true;
        gpu_perceptual::g_p.v28Slot = &fakeV28Slot; gpu_perceptual::g_p.v28Detour = (void*)&fakeBoostJmp; gpu_perceptual::g_p.v28Tramp = (void*)&fakeBoostJmp;
        gpu_perceptual::g_p.v28PatchAt = fakeBoostJmp; gpu_perceptual::g_p.v28PatchLen = 5;
        memcpy(gpu_perceptual::g_p.v28PatchBytes, fakeBoostJmp, 5);

        gpu_perceptual::g_p.csmResolved = true;     gpu_perceptual::g_p.csmInstalled = true;
        gpu_perceptual::g_p.csmSlot = &fakeCsmSlot; gpu_perceptual::g_p.csmDetour = (void*)&fakeBoostJmp; gpu_perceptual::g_p.csmTramp = (void*)&fakeBoostJmp;
        gpu_perceptual::g_p.csmPatchAt = fakeBoostJmp; gpu_perceptual::g_p.csmPatchLen = 5;
        memcpy(gpu_perceptual::g_p.csmPatchBytes, fakeBoostJmp, 5);

        gpu_perceptual::g_p.refractResolved = true; gpu_perceptual::g_p.refractInstalled = true;
        gpu_perceptual::g_p.crowdResolved = true;   gpu_perceptual::g_p.crowdInstalled = true;
        gpu_perceptual::g_p.activeBypassMask.store(0);
        ui::g_wantV28 = 0; ui::g_wantV28Iv = 2;
        ui::g_wantCsm = 0; ui::g_wantRefract = 0; ui::g_wantCrowd = 0;
        click(ui::H_TAB, ui::TAB_BOOST);
        SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(1, 1));

        // Vertical fit check: bottom card stays above footer (kWinH - 34) with and without warning banner
        const int prevW = ui::g_warnCount;
        ui::g_warnCount = 0; ui::layout();
        const bool fitNoWarn = (ui::g_boostCard[4].b <= ui::kWinH - 34.0f);
        ui::g_warnCount = 1; ui::layout();
        const bool fitWithWarn = (ui::g_boostCard[4].b <= ui::kWinH - 34.0f);
        ui::g_warnCount = prevW; ui::layout();
        check(fitNoWarn && fitWithWarn,
              "TAB_BOOST: all 5 cards fit above footer (bottom=%.1f no-warn, warn ok)", ui::g_boostCard[4].b);

        // Toggle all 4 cards + V28 interval=3 + verify INI round-trip
        const bool v28OnOk = click(ui::H_BOOST_V28, 0) && ui::g_wantV28 == 1;
        const bool iv3Ok = click(ui::H_BOOST_V28_IV, 1) && ui::g_wantV28Iv == 3;
        const bool csmOnOk = click(ui::H_BOOST_CSM, 0) && ui::g_wantCsm == 1;
        const bool refractOnOk = click(ui::H_BOOST_REFRACT, 0) && ui::g_wantRefract == 1;
        const bool crowdOnOk = click(ui::H_BOOST_CROWD, 0) && ui::g_wantCrowd == 1;
        const bool iniSaved = GetPrivateProfileIntW(L"swiftcast", L"gpu_v28_shadow_throttle", -1, ui::g_iniPath) == 1 &&
                              GetPrivateProfileIntW(L"swiftcast", L"gpu_v28_moving_interval", -1, ui::g_iniPath) == 3 &&
                              GetPrivateProfileIntW(L"swiftcast", L"gpu_csm_far_throttle", -1, ui::g_iniPath) == 1 &&
                              GetPrivateProfileIntW(L"swiftcast", L"gpu_refract_coalesce", -1, ui::g_iniPath) == 1 &&
                              GetPrivateProfileIntW(L"swiftcast", L"cpu_crowd_anim_throttle", -1, ui::g_iniPath) == 1;

        // Verify lossless master toggle / B_ALL do NOT flip perceptual opt-ins
        ui::toggle_master("test isolation");
        const bool isoOk = (ui::g_wantV28 == 1 && ui::g_wantCsm == 1 && ui::g_wantRefract == 1 && ui::g_wantCrowd == 1);
        ui::toggle_master("test isolation restore");

        // Verify format_diag() includes all 4 boost telemetry lines and ZERO U+00B7
        wchar_t diagB[4096] = {};
        ui::format_diag(diagB, ARRAYSIZE(diagB));
        const bool diagBoostOk = wcsstr(diagB, L"v28=") != nullptr &&
                                 wcsstr(diagB, L"csm=") != nullptr &&
                                 wcsstr(diagB, L"refract=") != nullptr &&
                                 wcsstr(diagB, L"crowd=") != nullptr &&
                                 wcschr(diagB, (wchar_t)0x00B7) == nullptr;
        check(diagBoostOk, "TAB_BOOST: format_diag includes v28/csm/refract/crowd telemetry and 0 U+00B7");

        // Switch interval back to 2 (recommended) so footer shows msgBoostSaved and light up green activity dots
        const bool iv2Ok = click(ui::H_BOOST_V28_IV, 0) && ui::g_wantV28Iv == 2;
        gpu_perceptual::g_p.v28Skips.store(1420);
        gpu_perceptual::g_p.bypassFrames.store(42);
        gpu_perceptual::g_p.v28Seen = 1;
        gpu_perceptual::g_p.csmSeen = 1;
        gpu_perceptual::g_p.refractSeen = 1;
        gpu_perceptual::g_p.crowdSeen = 1;
        Sleep(250); redraw(); Sleep(150);
        check(v28OnOk && iv3Ok && iv2Ok && csmOnOk && refractOnOk && crowdOnOk && iniSaved && isoOk &&
                  shot(dir, L"ui_boost") && ui::g_paintErrors.load() == 0,
              "TAB_BOOST (KO): 4 toggles, interval=3->2, INI save, master isolation, screenshot ok");

        // Verify two-step Reset Defaults clears all 4 perceptual opt-ins back to 0 (and interval=2)
        click(ui::H_TAB, ui::TAB_INFO);
        click(ui::H_BTN, ui::B_RESET);
        const bool rstOk = click(ui::H_BTN, ui::B_RESET) &&
                           ui::g_wantV28 == 0 && ui::g_wantV28Iv == 2 &&
                           ui::g_wantCsm == 0 && ui::g_wantRefract == 0 && ui::g_wantCrowd == 0 &&
                           GetPrivateProfileIntW(L"swiftcast", L"gpu_v28_shadow_throttle", -1, ui::g_iniPath) == 0 &&
                           GetPrivateProfileIntW(L"swiftcast", L"gpu_csm_far_throttle", -1, ui::g_iniPath) == 0 &&
                           GetPrivateProfileIntW(L"swiftcast", L"gpu_refract_coalesce", -1, ui::g_iniPath) == 0 &&
                           GetPrivateProfileIntW(L"swiftcast", L"cpu_crowd_anim_throttle", -1, ui::g_iniPath) == 0;
        check(rstOk, "TAB_BOOST: Reset Defaults resets all 4 perceptual opt-ins to 0 (interval=2)");

        // Restore simulated globals
        g_gpuExecHooksInstalled = svExecInst;
        g_gpuRtPatchAt = svRtPatch;
        g_gpuExecPatchAt = svExPatch;
        g_gpuRtRelaySlot = svRtSlot;
        g_gpuExecRelaySlot = svExSlot;
        g_skinLoopOn = svSkinOn;
        gpu_perceptual::g_p.v28Resolved = svP.v28Res; gpu_perceptual::g_p.v28Installed = svP.v28Inst;
        gpu_perceptual::g_p.v28Slot = svP.v28Slot; gpu_perceptual::g_p.v28Detour = svP.v28Det; gpu_perceptual::g_p.v28Tramp = svP.v28Tramp;
        gpu_perceptual::g_p.v28PatchAt = svP.v28At; gpu_perceptual::g_p.v28PatchLen = svP.v28Len;
        gpu_perceptual::g_p.csmResolved = svP.csmRes; gpu_perceptual::g_p.csmInstalled = svP.csmInst;
        gpu_perceptual::g_p.csmSlot = svP.csmSlot; gpu_perceptual::g_p.csmDetour = svP.csmDet; gpu_perceptual::g_p.csmTramp = svP.csmTramp;
        gpu_perceptual::g_p.csmPatchAt = svP.csmAt; gpu_perceptual::g_p.csmPatchLen = svP.csmLen;
        gpu_perceptual::g_p.refractResolved = svP.refRes; gpu_perceptual::g_p.refractInstalled = svP.refInst;
        gpu_perceptual::g_p.crowdResolved = svP.crdRes; gpu_perceptual::g_p.crowdInstalled = svP.crdInst;
        memcpy(gpu_perceptual::g_p.v28PatchBytes, svP.v28Bytes, 16);
        memcpy(gpu_perceptual::g_p.csmPatchBytes, svP.csmBytes, 16);
        gpu_perceptual::g_p.v28On.store(0, std::memory_order_release);
        gpu_perceptual::g_p.csmOn.store(0, std::memory_order_release);
        gpu_perceptual::g_p.refractOn.store(0, std::memory_order_release);
        gpu_perceptual::g_p.crowdOn.store(0, std::memory_order_release);
    }
    // DLSS tab (KO): enabled with active 310.9.16 status + Custom mode + RCAS ON
    dlss_bridge::g_dlss.resolved.store(true);
    dlss_bridge::g_dlss.conflictOptiScaler.store(false);
    dlss_bridge::g_dlss.loadedVer[0] = 310; dlss_bridge::g_dlss.loadedVer[1] = 9; dlss_bridge::g_dlss.loadedVer[2] = 16;
    dlss_bridge::g_dlss.loadedSourceKind.store(1);
    dlss_bridge::g_dlss.renderW.store(1920); dlss_bridge::g_dlss.renderH.store(1080);
    dlss_bridge::g_dlss.outW.store(2560); dlss_bridge::g_dlss.outH.store(1440);
    dlss_bridge::g_dlss.activePreset.store(11);
    dlss_bridge::g_dlss.overrideOn.store(1);
    dlss_bridge::g_dlss.mode.store(dlss_bridge::MODE_CUSTOM);
    dlss_bridge::g_dlss.rcasOn.store(1);
    click(ui::H_TAB, ui::TAB_DLSS);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(1, 1));
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_dlss") && ui::g_paintErrors.load() == 0, "TAB_DLSS (KO) rendered and captured");
    // OptiScaler conflict state screenshot
    dlss_bridge::g_dlss.conflictOptiScaler.store(true);
    wcscpy_s(dlss_bridge::g_dlss.conflictReason, L"OptiScaler.ini + winmm.dll");
    redraw();
    check(ui::g_win && shot(dir, L"ui_dlss_conflict") && ui::g_paintErrors.load() == 0, "TAB_DLSS conflict (KO) rendered and captured");
    dlss_bridge::g_dlss.conflictOptiScaler.store(false);
    dlss_bridge::g_dlss.conflictReason[0] = 0;
    redraw();
    check(click(ui::H_DLSS_SCALE, 3) && dlss_bridge::g_dlss.customScale.load() == 80, "TAB_DLSS Custom scale +5 -> 80%%");
    check(click(ui::H_DLSS_PRESET, 6) && dlss_bridge::g_dlss.preset.load() == 13, "TAB_DLSS Preset M selected");
    check(GetPrivateProfileIntW(L"swiftcast", L"dlss_custom_scale", -1, ui::g_iniPath) == 80 &&
          GetPrivateProfileIntW(L"swiftcast", L"dlss_preset", -1, ui::g_iniPath) == 13 &&
          GetPrivateProfileIntW(L"swiftcast", L"dlss_rcas", -1, ui::g_iniPath) == 1,
          "TAB_DLSS settings auto-saved to INI");
    ui_stop(5000);

    // English screenshots
    sim_all_on();
    feat_seen(F_POSTTICK); feat_seen(F_STAGING); feat_seen(F_ALLOC); feat_seen(F_POSE); feat_seen(F_SST);
    ui::g_langMode = ui::LANG_EN;
    reset_ui_counters();
    ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
    PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
    wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_basic_en") && ui::g_paintErrors.load() == 0, "TAB_BASIC (EN) rendered and captured");
    click(ui::H_TAB, ui::TAB_DETAIL);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(1, 1));
    feat_seen(F_POSTTICK); feat_seen(F_STAGING); feat_seen(F_ALLOC); feat_seen(F_POSE); feat_seen(F_SST);
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_detail_en") && ui::g_paintErrors.load() == 0, "TAB_DETAIL (EN) rendered and captured");
    click(ui::H_TAB, ui::TAB_BOOST);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(1, 1));
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_boost_en") && ui::g_paintErrors.load() == 0, "TAB_BOOST (EN) rendered and captured");
    click(ui::H_TAB, ui::TAB_DLSS);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(1, 1));
    Sleep(200); redraw(); Sleep(150);
    check(ui::g_win && shot(dir, L"ui_dlss_en") && ui::g_paintErrors.load() == 0, "TAB_DLSS (EN) rendered and captured");
    // L-2 regression: 180-char custom DLL filename must truncate cleanly instead of terminating via swprintf_s
    {
        wchar_t longPath[MAX_PATH] = L"C:\\";
        for (int i = 0; i < 180; ++i) longPath[3 + i] = L'a';
        wcscpy_s(longPath + 183, _countof(longPath) - 183, L".dll");
        dlss_bridge::set_custom_dll(longPath);
        dlss_bridge::g_dlss.dllSource.store(dlss_bridge::SRC_CUSTOM);
        uint16_t zver[4] = {};
        AcquireSRWLockExclusive(&dlss_bridge::g_dlss.statusLock);
        memcpy(dlss_bridge::g_dlss.loadedVer, zver, sizeof(zver));
        ReleaseSRWLockExclusive(&dlss_bridge::g_dlss.statusLock);
        redraw();
        click(ui::H_TAB, ui::TAB_BASIC);
        redraw();
        check(ui::g_win && ui::g_paintErrors.load() == 0, "L-2: 180-char DLL filename truncates safely on TAB_DLSS & TAB_BASIC (EN)");
        dlss_bridge::set_custom_dll(L"");
        dlss_bridge::g_dlss.dllSource.store(dlss_bridge::SRC_OTA);
    }
    click(ui::H_TAB, ui::TAB_INFO);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(1, 1));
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
    sim_overwrite_ff25(F_PCBWRAP, kernel32_code_addr());
    feat_seen(F_ICM); feat_seen(F_ALLOC); feat_seen(F_STAGING); feat_seen(F_SKINNING);
    SendMessageW(ui::g_win, WM_MOUSEMOVE, ui::kTestMouseTag, MAKELPARAM(1, 1));
    Sleep(400);
    redraw();
    Sleep(200);
    check(ui::g_win && shot(dir, L"ui_states") && ui::g_paintErrors.load() == 0, "mixed states rendered and captured");
    ui_stop(5000);

    // patch-mismatch banner screenshot on TAB_BASIC (KO)
    {
        const bool savedQ32Ok = g_res.ok[aob::T_Q32C];
        sim_mixed();
        g_res.ok[aob::T_Q32C] = false;
        ui::g_langMode = ui::LANG_KO;
        reset_ui_counters();
        ui_start(true); WaitForSingleObject(ui::g_ready, 5000);
        PostMessageW(ui::g_hidden.load(), ui::WM_UI_OPEN, 0, 0);
        wait_for([] { return ui::g_win != nullptr && ui::g_paints.load() > 0; }, 5000);
        Sleep(200); redraw(); Sleep(150);
        check(ui::g_win && ui::g_warnCount >= 1 && shot(dir, L"ui_banner") && ui::g_paintErrors.load() == 0,
              "patch-mismatch banner (KO) rendered and captured");
        check(shot_toast(dir, L"ui_toast"), "native Direct2D toast popup (KO) rendered and captured");
        ui_stop(5000);
        g_res.ok[aob::T_Q32C] = savedQ32Ok;
    }
    DeleteFileW(g_cfg.iniPath);
    printf("\nui self-test: %s (%d failed checks)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
