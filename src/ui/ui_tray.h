// ui_tray.h - optional tray icon + status / settings window (ui_tray=1). Included by swiftcast.cpp.
//
// * Its own low-priority thread with its own hidden window and message loop; nothing of the game is touched: no
//   Present / ResizeBuffers / WndProc hook, no overlay.
// * The window is drawn with Direct2D + DirectWrite via ID2D1DCRenderTarget into a CPU 32-bit DIBSection blitted with
//   GDI BitBlt (zero DXGI SwapChain / zero D3D11 Present, so overlays such as RTSS never attach to it) in a fixed-size
//   dark Windows 11 settings style with 5 tabs ("기본 / General", "세부 항목 / Details", "추가 가속 / Extra Boost", "DLSS", "정보 / Info"), Korean/English
//   language selection (auto = Korean on Korean Windows, English otherwise), fixed 680 x 628 DIP layout, and immediate
//   auto-save to swiftcast.ini.
// * shell32, ole32, d2d1, dwrite, dwmapi are loaded by that thread with their full system path, never in DllMain; the
//   DLL's own import table stays KERNEL32 / USER32 / GDI32.
// * The thread is created from DllMain but only starts running once the loader lock is released; DllMain never waits
//   for it. It ends by itself (NIM_DELETE, DestroyWindow, WM_QUIT) when the game's main window ("FFXIVGAME") goes
//   away, when "숨기기 / Hide" is chosen, or on ui_stop() (tests).
#pragma once
#include "ui_i18n.h"
#include "ui_state.h"
#include "ui_render.h"

namespace ui {

// window size for 'dpi' on the monitor of 'pt': content scaled down only if it would not fit the work area
static void fit(UINT dpi, POINT pt, int* cw, int* ch)
{
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi);
    const float k = dpi / 96.0f;
    const float availH = (mi.rcWork.bottom - mi.rcWork.top) - 60 * k, availW = (mi.rcWork.right - mi.rcWork.left) - 40 * k;
    float s = 1.0f;
    if (g_curH * k > availH) s = availH / (g_curH * k);
    if (g_curW * k * s > availW) s = availW / (g_curW * k);
    if (s < 0.35f) s = 0.35f;
    g_scale = s;
    *cw = (int)(g_curW * k * s + 0.5f); *ch = (int)(g_curH * k * s + 0.5f);
}

static BOOL adjust_rect(RECT* rc, DWORD style, UINT dpi)
{
    if (p_AdjustWindowRectExForDpi) return p_AdjustWindowRectExForDpi(rc, style, FALSE, 0, dpi);
    return AdjustWindowRectEx(rc, style, FALSE, 0);
}

static bool browse_custom_dlss(HWND owner)
{
    if (g_test) return false;
    wchar_t sysDir[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (!n || n > MAX_PATH - 16) return false;
    wcscat_s(sysDir, L"\\comdlg32.dll");
    HMODULE cd = LoadLibraryW(sysDir);
    if (!cd) return false;
    struct OpenFileNameW {
        DWORD lStructSize; HWND hwndOwner; HINSTANCE hInstance;
        LPCWSTR lpstrFilter; LPWSTR lpstrCustomFilter; DWORD nMaxCustFilter; DWORD nFilterIndex;
        LPWSTR lpstrFile; DWORD nMaxFile; LPWSTR lpstrFileTitle; DWORD nMaxFileTitle;
        LPCWSTR lpstrInitialDir; LPCWSTR lpstrTitle; DWORD Flags;
        WORD nFileOffset; WORD nFileExtension; LPCWSTR lpstrDefExt;
        LPARAM lCustData; void* lpfnHook; LPCWSTR lpTemplateName;
        void* pvReserved; DWORD dwReserved; DWORD FlagsEx;
    };
    typedef BOOL(WINAPI* PFN_GetOpenFileNameW)(OpenFileNameW*);
    auto pOpen = (PFN_GetOpenFileNameW)GetProcAddress(cd, "GetOpenFileNameW");
    wchar_t fileBuf[MAX_PATH] = {};
    bool picked = false;
    if (pOpen) {
        OpenFileNameW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = owner;
        ofn.lpstrFilter = L"DLSS DLL (nvngx_dlss.dll)\0*.dll\0All Files\0*.*\0";
        ofn.lpstrFile = fileBuf;
        ofn.nMaxFile = _countof(fileBuf);
        ofn.Flags = 0x00001000 | 0x00000800 | 0x00000008; // FILEMUSTEXIST | PATHMUSTEXIST | NOCHANGEDIR
        picked = pOpen(&ofn) != FALSE && fileBuf[0] != 0;
    }
    FreeLibrary(cd);
    if (!picked) return false;
    uint16_t ver[4] = {};
    if (!dlss_bridge::is_valid_x64_pe_file(fileBuf) || !dlss_bridge::read_pe_version(fileBuf, ver)) {
        set_msg(S().msgDlssBadDll);
        return false;
    }
    dlss_bridge::set_custom_dll(fileBuf);
    dlss_bridge::g_dlss.fallbackAutoPreset.store(false, std::memory_order_release);
    const wchar_t* bn = wcsrchr(fileBuf, L'\\');
    bn = bn ? bn + 1 : fileBuf;
    wchar_t msg[160];
    _snwprintf_s(msg, _countof(msg), _TRUNCATE, S().msgDlssCustomFmt, bn);
    auto_save(dlss_bridge::needs_dll_restart() ? S().msgDlssRestart : msg);
    return true;
}

static void switch_tab(HWND h, int t)
{
    if (t < 0 || t >= TAB_COUNT || g_tab == t) return;
    g_tab = t;
    layout();
    g_hot = -1;
    g_press = -1;
    const int k = g_focus >= 0 ? g_focus / 100 : -1;
    if (k == H_MASTER || k == H_SEG || k == H_TILE || k == H_LANG ||
        k == H_GRP || k == H_BASIC_GRP || k == H_BASIC_DLSS || k == H_BASIC_GO ||
        (k >= H_BOOST_V28 && k <= H_BOOST_CROWD) ||
        (k >= H_DLSS_MASTER && k <= H_DLSS_MOTION) ||
        (k == H_BTN && (g_focus % 100 == B_ALL || g_focus % 100 == B_LOG || g_focus % 100 == B_COPY || g_focus % 100 == B_RESET ||
                        g_focus % 100 == B_WEB || g_focus % 100 == B_RELEASE)))
        g_focus = H_TAB * 100 + t;
    g_resetArmUntil = 0;
    if (h) InvalidateRect(h, nullptr, FALSE);
}

// Shared master toggle used by General card, tray menu item, and global hotkey.
static bool toggle_master(const char* src, bool* newOn = nullptr)
{
    const MasterState ms = master_state();
    if (ms.enabledCount > 0) {
        const bool target = !ms.toggleOn;
        int changed = 0;
        for (int f = 0; f < F_COUNT; ++f) {
            if (g_feat[f].installed && g_feat[f].runtime && feat_intact(f)) {
                g_want[f] = target ? 1 : 0;
                feature_set(f, target);
                ++changed;
            }
        }
        if (g_win) anim_start(g_win);
        logf("ui: %s -> %s (%d features)", src, target ? "ON" : "OFF", changed);
        auto_save(target ? S().msgMasterOn : S().msgMasterOff);
        icon_tip_update();
        if (g_win) InvalidateRect(g_win, nullptr, FALSE);
        if (newOn) *newOn = target;
        return true;
    }
    if (ms.wishEnabled > 0) {
        const bool target = !ms.toggleOn;
        int changed = 0;
        for (int f = 0; f < F_COUNT; ++f) {
            if (!tile_state(f).enabled) continue;
            g_want[f] = target ? 1 : 0;
            ++changed;
        }
        if (g_win) anim_start(g_win);
        logf("ui: %s (next-launch) -> %s (%d features)", src, target ? "ON" : "OFF", changed);
        auto_save(target ? S().msgAllNextOn : S().msgAllNextOff);
        icon_tip_update();
        if (g_win) InvalidateRect(g_win, nullptr, FALSE);
        if (newOn) *newOn = target;
        return true;
    }
    return false;
}

static bool toggle_group(HWND h, int g)
{
    const GroupStats gs = group_stats(g);
    if (gs.enabled == 0) return false;
    const bool target = (gs.wantOn < gs.enabled);
    bool anyLive = false;
    int changed = 0;
    for (int r = 0; r < g_grpCount[g]; ++r) {
        const int f = g_grpFeat[g][r];
        if (!tile_state(f).enabled) continue;
        g_want[f] = target ? 1 : 0;
        if (g_feat[f].installed && g_feat[f].runtime && feat_intact(f)) {
            feature_set(f, target);
            anyLive = true;
        }
        ++changed;
    }
    wchar_t mbuf[160];
    _snwprintf_s(mbuf, _countof(mbuf), _TRUNCATE,
                 anyLive ? (target ? S().msgGrpOnFmt : S().msgGrpOffFmt)
                         : (target ? S().msgGrpNextOnFmt : S().msgGrpNextOffFmt),
                 grp_name(g));
    anim_start(h);
    logf("ui: group %d -> %s (%d features, live=%d)", g, target ? "ON" : "OFF", changed, anyLive ? 1 : 0);
    auto_save(mbuf);
    icon_tip_update();
    if (h) InvalidateRect(h, nullptr, FALSE);
    return true;
}

static void toast_show(const wchar_t* title, const wchar_t* body, ToastTone tn, ULONGLONG holdMs, bool forceInTest = false);

static bool trigger_hotkey()
{
    bool on = false;
    if (!toggle_master("hotkey", &on)) return false;
    wchar_t body[128];
    const wchar_t* hkLbl = g_hk.label[0] ? g_hk.label : L"Ctrl+Shift+F12";
    _snwprintf_s(body, _countof(body), _TRUNCATE, on ? S().balloonHkOnFmt : S().balloonHkOffFmt, hkLbl);
    toast_show(L"Swiftcast", body, on ? TOAST_ON : TOAST_OFF, kToastHotkeyMs);   // suppressed in g_test
    return true;
}

static void activate(HWND h, int id)
{
    if (id < 0) return;
    const int kind = id / 100, idx = id % 100;
    if (!(kind == H_BTN && idx == B_RESET)) g_resetArmUntil = 0;   // any other action disarms Reset Defaults
    if (kind == H_TAB) {
        switch_tab(h, idx);
    } else if (kind == H_PILL) {
        if (!g_pillClickable) return;
        const int prob = first_problem_tile();
        if (g_tab != TAB_DETAIL) switch_tab(h, TAB_DETAIL);
        if (prob >= 0) {
            g_focus = H_TILE * 100 + prob;
            g_focusVisible = true;
            g_flashTile = prob;
            g_flashUntil = GetTickCount64() + kFlashMs;
            anim_start(h);
        }
    } else if (kind == H_MASTER) {
        toggle_master("master toggle");
        return;
    } else if (kind == H_GRP || kind == H_BASIC_GRP) {
        toggle_group(h, idx);
        return;
    } else if (kind == H_BASIC_GO) {
        switch_tab(h, idx == 0 ? TAB_DETAIL : TAB_DLSS);
        return;
    } else if (kind == H_BOOST_V28) {
        const bool ctrl = gpu_perceptual::g_p.v28Resolved &&
                          (!gpu_perceptual::g_p.v28Installed || gpu_perceptual::v28_intact());
        if (!ctrl) {
            set_msg(S().msgBoostUnavailable);
        } else {
            g_wantV28 = g_wantV28 ? 0 : 1;
            if (gpu_perceptual::g_p.v28Installed) gpu_perceptual_set_v28(g_wantV28 != 0);
            anim_start(h);
            auto_save(S().msgBoostSaved);
        }
    } else if (kind == H_BOOST_V28_IV) {
        const bool ctrl = gpu_perceptual::g_p.v28Resolved &&
                          (!gpu_perceptual::g_p.v28Installed || gpu_perceptual::v28_intact());
        if (ctrl && g_wantV28 != 0 && idx >= 0 && idx < 3) {
            g_wantV28Iv = idx + 2;
            gpu_perceptual::set_moving_interval(g_wantV28Iv);
            auto_save(S().msgBoostSaved);
        }
    } else if (kind == H_BOOST_CSM) {
        const bool ctrl = gpu_perceptual::g_p.csmResolved &&
                          (!gpu_perceptual::g_p.csmInstalled ||
                           (gpu_perceptual::csm_intact() && gpu_exec_perceptual_intact()));
        if (!ctrl) {
            set_msg(S().msgBoostUnavailable);
        } else {
            g_wantCsm = g_wantCsm ? 0 : 1;
            if (gpu_perceptual::g_p.csmInstalled) gpu_perceptual_set_csm(g_wantCsm != 0);
            anim_start(h);
            auto_save(S().msgBoostSaved);
        }
    } else if (kind == H_BOOST_REFRACT) {
        const bool ctrl = gpu_perceptual::g_p.refractResolved &&
                          (!gpu_perceptual::g_p.refractInstalled || gpu_exec_perceptual_intact());
        if (!ctrl) {
            set_msg(S().msgBoostUnavailable);
        } else {
            g_wantRefract = g_wantRefract ? 0 : 1;
            if (gpu_perceptual::g_p.refractInstalled) gpu_perceptual_set_refract(g_wantRefract != 0);
            anim_start(h);
            auto_save(S().msgBoostSaved);
        }
    } else if (kind == H_BOOST_CROWD) {
        const bool ctrl = gpu_perceptual::g_p.crowdResolved &&
                          (!gpu_perceptual::g_p.crowdInstalled || crowd_anim_host_ready());
        if (!ctrl) {
            set_msg(S().msgBoostUnavailable);
        } else {
            g_wantCrowd = g_wantCrowd ? 0 : 1;
            if (gpu_perceptual::g_p.crowdInstalled) gpu_perceptual_set_crowd(g_wantCrowd != 0);
            anim_start(h);
            auto_save(S().msgBoostSaved);
        }
    } else if (kind == H_BASIC_DLSS || kind == H_DLSS_MASTER) {
        if (!dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load()) {
            const int nv = dlss_bridge::g_dlss.overrideOn.load() ? 0 : 1;
            dlss_bridge::g_dlss.overrideOn.store(nv);
            dlss_bridge::g_dlss.fallbackAutoPreset.store(false, std::memory_order_release);
            anim_start(h);
            auto_save(dlss_bridge::needs_dll_restart() ? S().msgDlssRestart : S().msgDlssSaved);
        }
    } else if (kind == H_TILE) {
        const int f = idx;
        if (!tile_state(f).enabled) return;
        g_want[f] = g_want[f] ? 0 : 1;
        const FeatState& s = g_feat[f];
        if (s.installed && s.runtime) {
            feature_set(f, g_want[f] != 0);
            auto_save(g_want[f] ? S().msgTileOn : S().msgTileOff);
        } else {
            auto_save(S().msgNextLaunch);
        }
        anim_start(h);
    } else if (kind == H_SEG) {
        const int val = idx < 4 ? kSegVal[idx] : g_wantLat;
        if (val != g_wantLat) {
            g_wantLat = val;
            layout();
            auto_save(S().msgLatencySaved);
        }
    } else if (kind == H_DLSS_SRC) {
        if (!dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load() &&
            dlss_bridge::g_dlss.overrideOn.load() && idx >= 0 && idx < 3) {
            dlss_bridge::g_dlss.dllSource.store(idx);
            dlss_bridge::g_dlss.fallbackAutoPreset.store(false, std::memory_order_release);
            auto_save(dlss_bridge::needs_dll_restart() ? S().msgDlssRestart : S().msgDlssSaved);
        }
    } else if (kind == H_DLSS_BROWSE) {
        if (!dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load() &&
            dlss_bridge::g_dlss.overrideOn.load() && dlss_bridge::g_dlss.dllSource.load() == dlss_bridge::SRC_CUSTOM) {
            browse_custom_dlss(h);
        }
    } else if (kind == H_DLSS_DRS) {
        if (!dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load() &&
            dlss_bridge::g_dlss.overrideOn.load() && (idx == 0 || idx == 1)) {
            dlss_bridge::g_dlss.drsLock.store(idx == 0 ? 1 : 0);
            auto_save(S().msgDlssSaved);
        }
    } else if (kind == H_DLSS_MODE) {
        if (!dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load() &&
            dlss_bridge::g_dlss.overrideOn.load() && idx >= 0 && idx < 8) {
            dlss_bridge::g_dlss.mode.store(idx);
            auto_save(S().msgDlssSaved);
        }
    } else if (kind == H_DLSS_SCALE) {
        if (!dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load() &&
            dlss_bridge::g_dlss.overrideOn.load() && dlss_bridge::g_dlss.mode.load() == dlss_bridge::MODE_CUSTOM) {
            static const int kDelta[4] = {-5, -1, 1, 5};
            int v = dlss_bridge::g_dlss.customScale.load() + kDelta[idx & 3];
            if (v < 33) v = 33; if (v > 100) v = 100;
            dlss_bridge::g_dlss.customScale.store(v);
            auto_save(S().msgDlssSaved);
        }
    } else if (kind == H_DLSS_PRESET) {
        if (!dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load() &&
            dlss_bridge::g_dlss.overrideOn.load() && idx >= 0 && idx < 7) {
            dlss_bridge::g_dlss.preset.store(dlss_bridge::kPresetVals[idx]);
            dlss_bridge::g_dlss.fallbackAutoPreset.store(false, std::memory_order_release);
            auto_save(S().msgDlssSaved);
        }
    } else if (kind == H_DLSS_RCAS) {
        if (!dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load() &&
            dlss_bridge::g_dlss.overrideOn.load()) {
            dlss_bridge::g_dlss.rcasOn.store(dlss_bridge::g_dlss.rcasOn.load() ? 0 : 1);
            anim_start(h);
            auto_save(S().msgDlssSaved);
        }
    } else if (kind == H_DLSS_SHARP) {
        if (!dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load() &&
            dlss_bridge::g_dlss.overrideOn.load() && dlss_bridge::g_dlss.rcasOn.load()) {
            int v = dlss_bridge::g_dlss.rcasSharpPct.load() + (idx == 0 ? -5 : 5);
            if (v < 0) v = 0; if (v > 100) v = 100;
            dlss_bridge::g_dlss.rcasSharpPct.store(v);
            auto_save(S().msgDlssSaved);
        }
    } else if (kind == H_DLSS_MOTION) {
        if (!dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load() &&
            dlss_bridge::g_dlss.overrideOn.load() && dlss_bridge::g_dlss.rcasOn.load()) {
            int v = dlss_bridge::g_dlss.rcasMotionPct.load() + (idx == 0 ? -5 : 5);
            if (v < 0) v = 0; if (v > 100) v = 100;
            dlss_bridge::g_dlss.rcasMotionPct.store(v);
            auto_save(S().msgDlssSaved);
        }
    } else if (kind == H_LANG) {
        if (idx >= 0 && idx < LANG_COUNT && g_langMode != idx) {
            g_langMode = idx;
            auto_save(S().msgLangSaved);
        }
    } else if (kind == H_BTN) {
        if (idx == B_LOG) {
            open_logs();
        } else if (idx == B_COPY) {
            if (copy_diag()) set_msg(S().msgCopied);
            else set_msg(S().msgCopyFail);
        } else if (idx == B_RESET) {
            // two-step: the first click only arms the button (no modal over the game), a second one within 3 s resets
            if (!g_resetArmUntil || GetTickCount64() >= g_resetArmUntil) {
                g_resetArmUntil = GetTickCount64() + kResetArmMs;
                set_msg(S().msgResetArm);
                InvalidateRect(h, nullptr, FALSE);
                return;
            }
            g_resetArmUntil = 0;
            for (int f = 0; f < F_COUNT; ++f) {
                if (!tile_state(f).enabled) continue;
                g_want[f] = 1;
                if (g_feat[f].installed && g_feat[f].runtime && feat_intact(f))
                    feature_set(f, true);
            }
            g_wantLat = 2;
            dlss_bridge::g_dlss.overrideOn.store(0);
            dlss_bridge::g_dlss.dllSource.store(dlss_bridge::SRC_OTA);
            dlss_bridge::g_dlss.mode.store(dlss_bridge::MODE_GAME);
            dlss_bridge::g_dlss.customScale.store(75);
            dlss_bridge::g_dlss.preset.store(11);
            dlss_bridge::g_dlss.drsLock.store(1);
            dlss_bridge::g_dlss.rcasOn.store(0);
            dlss_bridge::g_dlss.rcasSharpPct.store(20);
            dlss_bridge::g_dlss.rcasMotionPct.store(0);
            dlss_bridge::g_dlss.fallbackAutoPreset.store(false, std::memory_order_release);
            g_wantV28 = 0;
            g_wantV28Iv = 2;
            g_wantCsm = 0;
            g_wantRefract = 0;
            g_wantCrowd = 0;
            gpu_perceptual::set_moving_interval(2);
            gpu_perceptual::g_p.autoBypass.store(1, std::memory_order_relaxed);
            if (gpu_perceptual::g_p.v28Installed) gpu_perceptual_set_v28(false);
            if (gpu_perceptual::g_p.csmInstalled) gpu_perceptual_set_csm(false);
            if (gpu_perceptual::g_p.refractInstalled) gpu_perceptual_set_refract(false);
            if (gpu_perceptual::g_p.crowdInstalled) gpu_perceptual_set_crowd(false);
            layout();
            anim_start(h);
            logf("ui: reset to defaults");
            auto_save(S().msgReset);
        } else if (idx == B_WEB) {
            if (p_ShellExecuteW && !g_test) p_ShellExecuteW(nullptr, L"open", kProjectUrl, nullptr, nullptr, SW_SHOWNORMAL);
        } else if (idx == B_RELEASE) {
            if (p_ShellExecuteW && !g_test) p_ShellExecuteW(nullptr, L"open", kReleasesUrl, nullptr, nullptr, SW_SHOWNORMAL);
        } else if (idx == B_ALL) {
            int enTot = 0, wantOn = 0; batch_counts(&enTot, &wantOn);
            if (enTot == 0) return;
            const bool target = (wantOn < enTot);
            bool anyLive = false;
            int changed = 0;
            for (int f = 0; f < F_COUNT; ++f) {
                if (!tile_state(f).enabled) continue;
                g_want[f] = target ? 1 : 0;
                if (g_feat[f].installed && g_feat[f].runtime && feat_intact(f)) {
                    feature_set(f, target);
                    anyLive = true;
                }
                ++changed;
            }
            anim_start(h);
            logf("ui: batch toggle -> %s (%d features, live=%d)", target ? "ON" : "OFF", changed, anyLive ? 1 : 0);
            auto_save(anyLive ? (target ? S().msgAllOn : S().msgAllOff)
                              : (target ? S().msgAllNextOn : S().msgAllNextOff));
        }
    }
    icon_tip_update();
    InvalidateRect(h, nullptr, FALSE);
}

// focus order for the active tab
static int focus_list(int* out)
{
    detail_layout_init();
    int n = 0;
    if (g_pillClickable) out[n++] = H_PILL * 100;
    if (g_tab == TAB_DETAIL) out[n++] = H_BTN * 100 + B_ALL;
    for (int i = 0; i < TAB_COUNT; ++i) out[n++] = H_TAB * 100 + i;
    if ((g_tab == TAB_BASIC || g_tab == TAB_DETAIL) && g_warnCount > 0)
        out[n++] = H_BTN * 100 + B_RELEASE;
    if (g_tab == TAB_BASIC) {
        out[n++] = H_MASTER * 100;
        for (int k = 0; k < g_segN; ++k) out[n++] = H_SEG * 100 + k;
        out[n++] = H_BASIC_GO * 100 + 0;
        for (int g = 0; g < GRP_COUNT; ++g) if (g_grpCount[g]) out[n++] = H_BASIC_GRP * 100 + g;
        out[n++] = H_BASIC_GO * 100 + 1;
        out[n++] = H_BASIC_DLSS * 100;
    } else if (g_tab == TAB_DETAIL) {
        for (int c = 0; c < 2; ++c) {
            for (int g = kColGroupStart[c]; g < kColGroupEnd[c]; ++g) {
                if (!g_grpCount[g]) continue;
                out[n++] = H_GRP * 100 + g;
                for (int r = 0; r < g_grpCount[g]; ++r) out[n++] = H_TILE * 100 + g_grpFeat[g][r];
            }
        }
    } else if (g_tab == TAB_BOOST) {
        const bool v28Ctrl = gpu_perceptual::g_p.v28Resolved &&
                             (!gpu_perceptual::g_p.v28Installed || gpu_perceptual::v28_intact());
        if (v28Ctrl) {
            out[n++] = H_BOOST_V28 * 100;
            if (g_wantV28 != 0)
                for (int i = 0; i < 3; ++i) out[n++] = H_BOOST_V28_IV * 100 + i;
        }
        const bool csmCtrl = gpu_perceptual::g_p.csmResolved &&
                             (!gpu_perceptual::g_p.csmInstalled ||
                              (gpu_perceptual::csm_intact() && gpu_exec_perceptual_intact()));
        if (csmCtrl) out[n++] = H_BOOST_CSM * 100;
        const bool refractCtrl = gpu_perceptual::g_p.refractResolved &&
                                 (!gpu_perceptual::g_p.refractInstalled || gpu_exec_perceptual_intact());
        if (refractCtrl) out[n++] = H_BOOST_REFRACT * 100;
        const bool crowdCtrl = gpu_perceptual::g_p.crowdResolved &&
                               (!gpu_perceptual::g_p.crowdInstalled || crowd_anim_host_ready());
        if (crowdCtrl) out[n++] = H_BOOST_CROWD * 100;
    } else if (g_tab == TAB_DLSS) {
        const bool ctrlOn = !dlss_bridge::g_dlss.conflictOptiScaler.load() && dlss_bridge::g_dlss.resolved.load();
        if (ctrlOn) {
            out[n++] = H_DLSS_MASTER * 100;
            if (dlss_bridge::g_dlss.overrideOn.load()) {
                for (int i = 0; i < 3; ++i) out[n++] = H_DLSS_SRC * 100 + i;
                if (dlss_bridge::g_dlss.dllSource.load() == dlss_bridge::SRC_CUSTOM) out[n++] = H_DLSS_BROWSE * 100;
                for (int i = 0; i < 2; ++i) out[n++] = H_DLSS_DRS * 100 + i;
                for (int i = 0; i < 8; ++i) out[n++] = H_DLSS_MODE * 100 + i;
                if (dlss_bridge::g_dlss.mode.load() == dlss_bridge::MODE_CUSTOM)
                    for (int i = 0; i < 4; ++i) out[n++] = H_DLSS_SCALE * 100 + i;
                for (int i = 0; i < 7; ++i) out[n++] = H_DLSS_PRESET * 100 + i;
                out[n++] = H_DLSS_RCAS * 100;
                if (dlss_bridge::g_dlss.rcasOn.load()) {
                    out[n++] = H_DLSS_SHARP * 100 + 0; out[n++] = H_DLSS_SHARP * 100 + 1;
                    out[n++] = H_DLSS_MOTION * 100 + 0; out[n++] = H_DLSS_MOTION * 100 + 1;
                }
            }
        }
    } else {
        for (int i = 0; i < LANG_COUNT; ++i) out[n++] = H_LANG * 100 + i;
        out[n++] = H_BTN * 100 + B_LOG;
        out[n++] = H_BTN * 100 + B_COPY;
        out[n++] = H_BTN * 100 + B_RESET;
        out[n++] = H_BTN * 100 + B_WEB;
    }
    return n;
}
static void focus_move(HWND h, int d)
{
    int L[F_COUNT + 48]; const int n = focus_list(L);
    if (!n) return;
    int i = 0; while (i < n && L[i] != g_focus) ++i;
    i = i >= n ? (d > 0 ? 0 : n - 1) : (i + d + n) % n;
    g_focus = L[i]; g_focusVisible = true;
    InvalidateRect(h, nullptr, FALSE);
}

// ---------------------------------------------------------------- window
static void apply_dwm(HWND h)
{
    if (!p_DwmSetWindowAttribute) return;
    const BOOL dark = TRUE;
    p_DwmSetWindowAttribute(h, 20, &dark, sizeof(dark));                 // DWMWA_USE_IMMERSIVE_DARK_MODE
    const COLORREF cap = cref(g_th.bg), txt = cref(g_th.text);
    p_DwmSetWindowAttribute(h, 35, &cap, sizeof(cap));                   // DWMWA_CAPTION_COLOR (Windows 11)
    p_DwmSetWindowAttribute(h, 36, &txt, sizeof(txt));                   // DWMWA_TEXT_COLOR
}
static UINT window_dpi(HWND h)
{
    UINT d = p_GetDpiForWindow && h ? p_GetDpiForWindow(h) : 0;
    if (!d) { HDC dc = GetDC(nullptr); d = dc ? (UINT)GetDeviceCaps(dc, LOGPIXELSY) : 96; if (dc) ReleaseDC(nullptr, dc); }
    return d < 96 ? 96 : d;
}

static LRESULT CALLBACK toast_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_TIMER:
        if (w == TIMER_TOAST) {
            const ULONGLONG now = GetTickCount64();
            if (now < g_toastHideAt) return 0;
            const ULONGLONG elapsed = now - g_toastHideAt;
            if (elapsed >= kToastFadeMs) {
                KillTimer(h, TIMER_TOAST);
                ShowWindow(h, SW_HIDE);
                return 0;
            }
            const BYTE alpha = (BYTE)(255 - (255 * elapsed) / kToastFadeMs);
            BLENDFUNCTION bf = {AC_SRC_OVER, 0, alpha, AC_SRC_ALPHA};
            UpdateLayeredWindow(h, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &bf, ULW_ALPHA);
            return 0;
        }
        break;
    case WM_DESTROY:
        KillTimer(h, TIMER_TOAST);
        g_toast = nullptr;
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void format_startup_toast(wchar_t* title, size_t tn, wchar_t* body, size_t bn, ToastTone* tone, ULONGLONG* holdMs)
{
    _snwprintf_s(title, tn, _TRUNCATE, L"Swiftcast v%hs", SWIFTCAST_VERSION);
    if (g_cfg.firstRun) {
        if (g_hk.valid && g_hk.label[0]) _snwprintf_s(body, bn, _TRUNCATE, S().balloonFirstRunHkFmt, g_hk.label);
        else wcsncpy_s(body, bn, S().balloonFirstRunNoHk, _TRUNCATE);
        *tone = TOAST_INFO;
        *holdMs = kToastFirstRunMs;
        return;
    }
    const MasterState ms = master_state();
    const int issues = ms.bad + ms.warn;
    if (issues > 0) {
        _snwprintf_s(body, bn, _TRUNCATE, S().balloonStartupAttentionFmt, ms.instOn, ms.total, issues);
        *tone = TOAST_WARN;
        *holdMs = kToastFirstRunMs;
    } else if (ms.instOn > 0) {
        _snwprintf_s(body, bn, _TRUNCATE, S().balloonStartupActiveFmt, ms.instOn, ms.instTotal);
        *tone = TOAST_ON;
        *holdMs = kToastStartupMs;
    } else {
        wcsncpy_s(body, bn, S().balloonStartupOff, _TRUNCATE);
        *tone = TOAST_OFF;
        *holdMs = kToastStartupMs;
    }
}

static void toast_show(const wchar_t* title, const wchar_t* body, ToastTone tn, ULONGLONG holdMs, bool forceInTest)
{
    if (((g_test || !g_cfg.uiToast) && !forceInTest) || !title || !body) return;
    g_startupToastPending = false;
    wcsncpy_s(g_toastTitle, title, _TRUNCATE);
    wcsncpy_s(g_toastBody, body, _TRUNCATE);
    g_toastTone = tn;
    g_toastHideAt = GetTickCount64() + holdMs;

    POINT refPt = {};
    HMONITOR mon = nullptr;
    UINT dpi = 0;
    if (g_gameWnd && IsWindow(g_gameWnd)) {
        mon = MonitorFromWindow(g_gameWnd, MONITOR_DEFAULTTONEAREST);
        dpi = window_dpi(g_gameWnd);
    } else {
        GetCursorPos(&refPt);
        mon = MonitorFromPoint(refPt, MONITOR_DEFAULTTONEAREST);
        dpi = window_dpi(g_toast);
    }
    MONITORINFO mi = {sizeof(mi)};
    if (!mon || !GetMonitorInfoW(mon, &mi)) SystemParametersInfoW(SPI_GETWORKAREA, 0, &mi.rcWork, 0);

    HDC mdc = nullptr; HBITMAP dib = nullptr; HGDIOBJ old = nullptr; void* bits = nullptr;
    int pxW = 0, pxH = 0;
    if (!render_toast_dib(g_toastTitle, g_toastBody, tn, dpi, &mdc, &dib, &old, &bits, &pxW, &pxH)) {
        logf("ui: toast render failed");
        return;
    }

    if (!g_toast) {
        g_toast = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
            L"SwiftcastToast", L"", WS_POPUP,
            0, 0, pxW, pxH, nullptr, nullptr, (HINSTANCE)g_self, nullptr);
    }
    if (g_toast) {
        const int marginPx = (int)(16.0f * dpi / 96.0f + 0.5f);
        POINT dstPt = {mi.rcWork.right - pxW - marginPx, mi.rcWork.bottom - pxH - marginPx};
        if (dstPt.x < mi.rcWork.left) dstPt.x = mi.rcWork.left;
        if (dstPt.y < mi.rcWork.top) dstPt.y = mi.rcWork.top;
        SIZE sz = {pxW, pxH};
        POINT srcPt = {0, 0};
        BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        if (UpdateLayeredWindow(g_toast, nullptr, &dstPt, &sz, mdc, &srcPt, 0, &bf, ULW_ALPHA)) {
            SetWindowPos(g_toast, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
            SetTimer(g_toast, TIMER_TOAST, 16, nullptr);
            g_balloons.fetch_add(1);
        } else {
            logf("ui: toast UpdateLayeredWindow failed (%lu)", GetLastError());
        }
    }
    SelectObject(mdc, old);
    DeleteObject(dib);
    DeleteDC(mdc);
}

static LRESULT CALLBACK win_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps; BeginPaint(h, &ps);
        if (gfx_target(h)) paint(h, ps.hdc); else g_paintErrors.fetch_add(1);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_SIZE:
        gfx_buf_free();
        return 0;
    case WM_EXITSIZEMOVE:
        save_win_pos(h);
        return 0;
    case WM_DPICHANGED: {
        g_dpi = HIWORD(w);
        const RECT* s = (const RECT*)l;
        POINT pt = {(s->left + s->right) / 2, (s->top + s->bottom) / 2};
        int cw, ch; fit(g_dpi, pt, &cw, &ch);
        RECT rc = {0, 0, cw, ch};
        adjust_rect(&rc, (DWORD)GetWindowLongPtrW(h, GWL_STYLE), g_dpi);
        if (g_gx.rt) g_gx.rt->SetDpi((float)g_dpi, (float)g_dpi);
        gfx_buf_free();
        SetWindowPos(h, nullptr, s->left, s->top, rc.right - rc.left, rc.bottom - rc.top, SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (g_test && w != kTestMouseTag) return 0;
        const float k = g_scale * g_dpi / 96.0f;
        const int id = hit((short)LOWORD(l) / k, (short)HIWORD(l) / k);
        if (id != g_hot) {
            g_hot = id;
            InvalidateRect(h, nullptr, FALSE);
            if (!g_test) {
                TRACKMOUSEEVENT t = {sizeof(t), TME_LEAVE, h, 0};
                TrackMouseEvent(&t);
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE: g_hot = -1; g_press = -1; InvalidateRect(h, nullptr, FALSE); return 0;
    case WM_LBUTTONDOWN: {
        const float k = g_scale * g_dpi / 96.0f;
        g_press = hit((short)LOWORD(l) / k, (short)HIWORD(l) / k);
        g_hot = g_press;
        g_focusVisible = false;
        if (g_press >= 0) g_focus = g_press;
        if (!g_test) SetCapture(h);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (!g_test) ReleaseCapture();
        const float k = g_scale * g_dpi / 96.0f;
        const int id = hit((short)LOWORD(l) / k, (short)HIWORD(l) / k);
        const int p = g_press;
        g_press = -1;
        if (id >= 0 && id == p) activate(h, id); else InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN: {
        const bool shiftDown = !g_test && (GetKeyState(VK_SHIFT) < 0);
        const bool ctrlDown = !g_test && (GetKeyState(VK_CONTROL) < 0);
        if (w == VK_TAB) { focus_move(h, shiftDown ? -1 : 1); return 0; }
        if (w == VK_DOWN || w == VK_RIGHT) { focus_move(h, 1); return 0; }
        if (w == VK_UP || w == VK_LEFT) { focus_move(h, -1); return 0; }
        if (w == VK_SPACE || w == VK_RETURN) { g_focusVisible = true; activate(h, g_focus); return 0; }
        if (w == VK_ESCAPE) { DestroyWindow(h); return 0; }
        if (w == 'S' && ctrlDown) {
            auto_save(S().msgSaved);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (w == 'T' && ctrlDown) { activate(h, H_BTN * 100 + B_ALL); return 0; }
        if (w >= '1' && w < (WPARAM)('1' + TAB_COUNT) && ctrlDown) {
            activate(h, H_TAB * 100 + (int)(w - '1'));
            return 0;
        }
        break;
    }
    case WM_GETDLGCODE: return DLGC_WANTALLKEYS;
    case WM_TIMER:
        if (w == TIMER_REFRESH) {
            activity_poll();
            if (warn_count() != g_warnCount) layout();
            icon_tip_update();
            ui_expire();
            if (anim_step()) anim_start(h);
            InvalidateRect(h, nullptr, FALSE);
            return 0;
        }
        if (w == TIMER_ANIM) { if (!anim_step()) KillTimer(h, TIMER_ANIM); InvalidateRect(h, nullptr, FALSE); return 0; }
        break;
    case WM_UI_SYNC_PAINT:
        InvalidateRect(h, nullptr, FALSE);
        UpdateWindow(h);
        return 0;
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
        save_win_pos(h);
        KillTimer(h, TIMER_REFRESH); KillTimer(h, TIMER_ANIM);
        gfx_target_free();
        g_win = nullptr; g_hot = g_press = g_focus = -1;
        g_flashTile = -1; g_flashUntil = 0; g_tooltipTile = -1; g_tooltipR = {};
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static void open_window()
{
    if (g_win) { ShowWindow(g_win, g_test ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL); if (!g_test) SetForegroundWindow(g_win); return; }
    g_d2dOk = gfx_init();
    if (!g_d2dOk) { logf("ui: Direct2D / DirectWrite not available - status window not opened"); return; }
    theme_load();
    if (!g_test) {
        dlss_bridge::ensure_ota_scanned();
        load_lang();
        load_hotkey();
        load_want_from_ini();
    } else {
        for (int f = 0; f < F_COUNT; ++f) g_want[f] = g_feat[f].installed ? g_feat[f].on.load() : (g_feat[f].requested ? 1 : 0);
        g_wantLat = g_cfg.maxLatency;
        g_wantV28 = gpu_perceptual::g_p.v28On.load() != 0 ? 1 : 0;
        g_wantV28Iv = gpu_perceptual::g_p.movingInterval.load();
        if (g_wantV28Iv < 2 || g_wantV28Iv > 4) g_wantV28Iv = 2;
        g_wantCsm = gpu_perceptual::g_p.csmOn.load() != 0 ? 1 : 0;
        g_wantRefract = gpu_perceptual::g_p.refractOn.load() != 0 ? 1 : 0;
        g_wantCrowd = gpu_perceptual::g_p.crowdOn.load() != 0 ? 1 : 0;
    }
    g_dirty = false; g_msg[0] = 0; g_resetArmUntil = 0; g_tab = TAB_BASIC;
    g_flashTile = -1; g_flashUntil = 0; g_tooltipTile = -1; g_tooltipR = {};
    for (int f = 0; f < F_COUNT; ++f) g_act[f] = -1;
    activity_poll();
    layout();
    for (int f = 0; f < F_COUNT; ++f) g_knob[f] = tile_state(f).on ? 1.0f : 0.0f;
    for (int g = 0; g < GRP_COUNT; ++g) {
        const GroupStats gs = group_stats(g);
        g_grpKnob[g] = (gs.enabled > 0 && gs.wantOn == gs.enabled) ? 1.0f : 0.0f;
    }
    g_masterKnob = master_state().toggleOn ? 1.0f : 0.0f;
    g_dlssKnob = dlss_bridge::g_dlss.overrideOn.load() != 0 ? 1.0f : 0.0f;
    g_rcasKnob = dlss_bridge::g_dlss.rcasOn.load() != 0 ? 1.0f : 0.0f;
    g_boostV28Knob = g_wantV28 != 0 ? 1.0f : 0.0f;
    g_boostCsmKnob = g_wantCsm != 0 ? 1.0f : 0.0f;
    g_boostRefractKnob = g_wantRefract != 0 ? 1.0f : 0.0f;
    g_boostCrowdKnob = g_wantCrowd != 0 ? 1.0f : 0.0f;

    int posX = CW_USEDEFAULT, posY = CW_USEDEFAULT;
    const bool hasPos = load_win_pos(&posX, &posY);
    POINT refPt;
    if (hasPos) { refPt.x = posX; refPt.y = posY; }
    else GetCursorPos(&refPt);
    g_dpi = window_dpi(nullptr);
    int cw, ch; fit(g_dpi, refPt, &cw, &ch);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = {0, 0, cw, ch};
    adjust_rect(&rc, style, g_dpi);
    int winW = rc.right - rc.left, winH = rc.bottom - rc.top;
    if (hasPos) {
        HMONITOR mon = MonitorFromPoint(refPt, MONITOR_DEFAULTTONULL);
        MONITORINFO mi = {sizeof(mi)};
        if (mon && GetMonitorInfoW(mon, &mi)) {
            if (posX + winW > mi.rcWork.right) posX = mi.rcWork.right - winW;
            if (posY + winH > mi.rcWork.bottom) posY = mi.rcWork.bottom - winH;
            if (posX < mi.rcWork.left) posX = mi.rcWork.left;
            if (posY < mi.rcWork.top) posY = mi.rcWork.top;
        }
    }
    g_win = CreateWindowExW(0, L"SwiftcastStatus", L"Swiftcast", style, posX, posY, winW, winH,
                            nullptr, nullptr, (HINSTANCE)g_self, nullptr);
    if (!g_win) return;
    const UINT d = window_dpi(g_win);
    if (d != g_dpi) {
        g_dpi = d;
        RECT wr; GetWindowRect(g_win, &wr);
        POINT c = {(wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2};
        fit(g_dpi, c, &cw, &ch);
        rc = {0, 0, cw, ch}; adjust_rect(&rc, style, g_dpi);
        SetWindowPos(g_win, nullptr, 0, 0, rc.right - rc.left, rc.bottom - rc.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (g_iconBig) SendMessageW(g_win, WM_SETICON, ICON_BIG, (LPARAM)g_iconBig);
    if (g_iconSmall) SendMessageW(g_win, WM_SETICON, ICON_SMALL, (LPARAM)g_iconSmall);
    apply_dwm(g_win);
    SetTimer(g_win, TIMER_REFRESH, 1000, nullptr);
    ShowWindow(g_win, g_test ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
    UpdateWindow(g_win);
    if (!g_test) SetForegroundWindow(g_win);
}

// ---------------------------------------------------------------- hidden window: tray callbacks, menu, game-window watch
static BOOL CALLBACK find_game(HWND h, LPARAM)
{
    DWORD pid = 0; GetWindowThreadProcessId(h, &pid);
    wchar_t cls[32];
    if (pid == GetCurrentProcessId() && GetClassNameW(h, cls, ARRAYSIZE(cls)) && wcscmp(cls, L"FFXIVGAME") == 0) {
        g_gameWnd = h;
        gpu_perceptual::set_shared_game_hwnd(h);
        return FALSE;
    }
    return TRUE;
}

static void shutdown(HWND h)
{
    g_startupToastPending = false;
    g_gameVisibleAt = 0;
    icon_delete();
    if (g_toast) { DestroyWindow(g_toast); g_toast = nullptr; }
    if (g_win) DestroyWindow(g_win);
    DestroyWindow(h);
}

static void menu(HWND h)
{
    HMENU m = CreatePopupMenu();
    if (!m) return;
    wchar_t st[128]; menu_status_text(st, ARRAYSIZE(st));
    AppendMenuW(m, MF_STRING | MF_GRAYED | MF_DISABLED, IDM_STATUS, st);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    const MasterState ms = master_state();
    UINT mFlags = MF_STRING | (ms.toggleOn ? MF_CHECKED : MF_UNCHECKED);
    if (ms.enabledCount == 0 && ms.wishEnabled == 0) mFlags |= MF_GRAYED | MF_DISABLED;
    AppendMenuW(m, mFlags, IDM_MASTER, S().masterTitle);
    AppendMenuW(m, MF_STRING, IDM_OPEN, S().menuOpen);
    AppendMenuW(m, MF_STRING, IDM_LOGDIR, S().menuLogs);
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    HMENU sub = CreatePopupMenu();
    if (sub) {
        AppendMenuW(sub, MF_STRING, IDM_HIDE, S().menuHideConfirm);
        AppendMenuW(m, MF_POPUP, (UINT_PTR)sub, S().menuHideSub);
    }
    SetMenuDefaultItem(m, IDM_OPEN, FALSE);
    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(h);
    const UINT cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, pt.x, pt.y, 0, h, nullptr);
    PostMessageW(h, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd == IDM_MASTER) toggle_master("tray menu");
    else if (cmd == IDM_OPEN) open_window();
    else if (cmd == IDM_LOGDIR) open_logs();
    else if (cmd == IDM_HIDE) { logf("ui: hidden by the user (optimizations stay as they are)"); shutdown(h); }
}

static LRESULT CALLBACK hidden_proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == g_msgTaskbarCreated && g_msgTaskbarCreated) { icon_add(h); return 0; }
    switch (m) {
    case WM_TRAY:
        switch (LOWORD(l)) {
        case NIN_SELECT: case NIN_KEYSELECT: case WM_LBUTTONUP: open_window(); return 0;
        case WM_CONTEXTMENU: case WM_RBUTTONUP: menu(h); return 0;
        }
        return 0;
    case WM_HOTKEY:
        if (w == HOTKEY_MASTER) { trigger_hotkey(); return 0; }
        return 0;
    case WM_UI_OPEN: open_window(); return 0;
    case WM_UI_TOAST_TEST:
        toast_show(L"Swiftcast", g_toastBody[0] ? g_toastBody : S().masterTitle, (ToastTone)w, (ULONGLONG)l, true);
        return 0;
    case WM_UI_QUIT: case WM_CLOSE: shutdown(h); return 0;
    case WM_TIMER:
        if (w == TIMER_WATCH) {
            if (!g_gameWnd) EnumWindows(find_game, 0);
            else if (!IsWindow(g_gameWnd)) {
                g_gameWnd = nullptr;
                gpu_perceptual::set_shared_game_hwnd(nullptr);
                EnumWindows(find_game, 0);
                if (!g_gameWnd) { logf("ui: game window closed - tray icon removed"); shutdown(h); return 0; }
            }
            if (g_startupToastPending) {
                if (g_gameWnd && IsWindow(g_gameWnd) && IsWindowVisible(g_gameWnd)) {
                    const ULONGLONG now = GetTickCount64();
                    if (!g_gameVisibleAt) g_gameVisibleAt = now;
                    else if (now - g_gameVisibleAt >= kStartupToastDelayMs) {
                        g_startupToastPending = false;
                        wchar_t title[64], body[256];
                        ToastTone tone = TOAST_INFO;
                        ULONGLONG holdMs = kToastStartupMs;
                        format_startup_toast(title, ARRAYSIZE(title), body, ARRAYSIZE(body), &tone, &holdMs);
                        toast_show(title, body, tone, holdMs);
                        if (g_toast) logf("ui: startup toast shown after %.1fs", g_startTick ? (now - g_startTick) / 1000.0 : 0.0);
                    }
                } else {
                    g_gameVisibleAt = 0;
                }
            }
            return 0;
        }
        if (w == TIMER_TEST_TIMEOUT) { shutdown(h); return 0; }
        break;
    case WM_DESTROY:
        if (g_hkRegistered) { UnregisterHotKey(h, HOTKEY_MASTER); g_hkRegistered = false; }
        KillTimer(h, TIMER_WATCH); KillTimer(h, TIMER_TEST_TIMEOUT);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static DWORD WINAPI thread_main(void*)
{
#ifndef SWIFTCAST_SELFTEST
    HMODULE selfRef = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, (LPCWSTR)(void*)&thread_main, &selfRef);
#endif
    g_startupToastPending = false;
    g_gameVisibleAt = 0;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        auto setCtx = (PFN_SetThreadDpiAwarenessContext)GetProcAddress(u32, "SetThreadDpiAwarenessContext");
        if (setCtx && !setCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) setCtx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
        p_GetDpiForWindow = (PFN_GetDpiForWindow)GetProcAddress(u32, "GetDpiForWindow");
        p_AdjustWindowRectExForDpi = (PFN_AdjustWindowRectExForDpi)GetProcAddress(u32, "AdjustWindowRectExForDpi");
    }
    wchar_t p[MAX_PATH];
    const UINT n = GetSystemDirectoryW(p, MAX_PATH);
    bool comInit = false;
    HMODULE dwm = nullptr;
    if (n && n < MAX_PATH - 16) {
        p[n] = 0; wcscat_s(p, L"\\ole32.dll");
        g_ole32 = LoadLibraryW(p);
        auto coInit = g_ole32 ? (PFN_CoInitializeEx)GetProcAddress(g_ole32, "CoInitializeEx") : nullptr;
        comInit = coInit && SUCCEEDED(coInit(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
        p[n] = 0; wcscat_s(p, L"\\shell32.dll");
        g_shell32 = LoadLibraryW(p);
        if (g_shell32) {
            p_Shell_NotifyIconW = (PFN_ShellNotifyIconW)GetProcAddress(g_shell32, "Shell_NotifyIconW");
            p_ShellExecuteW = (PFN_ShellExecuteW)GetProcAddress(g_shell32, "ShellExecuteW");
        }
        p[n] = 0; wcscat_s(p, L"\\dwmapi.dll");
        dwm = LoadLibraryW(p);
        p_DwmSetWindowAttribute = dwm ? (PFN_DwmSetWindowAttribute)GetProcAddress(dwm, "DwmSetWindowAttribute") : nullptr;
    }
    if (!g_test) {
        dlss_bridge::ensure_ota_scanned();
        load_lang();
        load_hotkey();
        load_want_from_ini();
    } else {
        for (int f = 0; f < F_COUNT; ++f) g_want[f] = g_feat[f].installed ? g_feat[f].on.load() : (g_feat[f].requested ? 1 : 0);
        g_wantLat = g_cfg.maxLatency;
        if (!g_hk.valid && !g_hk.disabled) parse_hotkey(L"ctrl+shift+f12", &g_hk);
    }
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    auto load_app_icon = [](int px) -> HICON {
        HMODULE mod = g_self ? (HMODULE)g_self : GetModuleHandleW(nullptr);
        HICON ic = (HICON)LoadImageW(mod, MAKEINTRESOURCEW(1), IMAGE_ICON, px, px, LR_DEFAULTCOLOR);
        return ic ? ic : make_icon(px);
    };
    const int smPx = GetSystemMetrics(SM_CXSMICON) * 2 > 64 ? 64 : GetSystemMetrics(SM_CXSMICON) * 2;
    const int bgPx = GetSystemMetrics(SM_CXICON) * 2 > 128 ? 128 : GetSystemMetrics(SM_CXICON) * 2;
    g_iconSmall = load_app_icon(smPx);
    g_iconBig = load_app_icon(bgPx);

    WNDCLASSEXW wc = {}; wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = hidden_proc; wc.hInstance = (HINSTANCE)g_self; wc.lpszClassName = L"SwiftcastTray";
    RegisterClassExW(&wc);
    WNDCLASSEXW wc2 = {}; wc2.cbSize = sizeof(wc2);
    wc2.lpfnWndProc = win_proc; wc2.hInstance = (HINSTANCE)g_self; wc2.lpszClassName = L"SwiftcastStatus";
    wc2.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512)); wc2.hbrBackground = nullptr;
    wc2.hIcon = g_iconBig; wc2.hIconSm = g_iconSmall;
    RegisterClassExW(&wc2);
    WNDCLASSEXW wc3 = {}; wc3.cbSize = sizeof(wc3);
    wc3.lpfnWndProc = toast_proc; wc3.hInstance = (HINSTANCE)g_self; wc3.lpszClassName = L"SwiftcastToast";
    RegisterClassExW(&wc3);

    HWND h = CreateWindowExW(WS_EX_TOOLWINDOW, L"SwiftcastTray", L"Swiftcast", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, (HINSTANCE)g_self, nullptr);
    g_hidden.store(h);
    if (h) {
        if (!g_test && g_hk.valid && g_hk.vk) {
            g_hkRegistered = RegisterHotKey(h, HOTKEY_MASTER, g_hk.mods | MOD_NOREPEAT, g_hk.vk) != FALSE;
            if (g_hkRegistered) logf("ui: hotkey %ls registered", g_hk.label);
            else logf("ui: hotkey %ls could not be registered (%lu)", g_hk.label, GetLastError());
        }
        if (icon_add(h)) {
            g_startupToastPending = (g_cfg.uiToast != 0 && !g_test);
            g_gameVisibleAt = 0;
        } else logf("ui: tray icon could not be added (shell32 %p)", (void*)g_shell32);
        SetTimer(h, TIMER_WATCH, 250, nullptr);
        if (g_test) SetTimer(h, TIMER_TEST_TIMEOUT, g_testTimeoutMs, nullptr);
        logf("ui: tray thread %lu running", GetCurrentThreadId());
    } else logf("ui: hidden window could not be created (%lu)", GetLastError());
    SetEvent(g_ready);
    MSG msg;
    while (h && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_hidden.store(nullptr);
    gfx_free();
    UnregisterClassW(L"SwiftcastToast", (HINSTANCE)g_self);
    UnregisterClassW(L"SwiftcastStatus", (HINSTANCE)g_self);
    UnregisterClassW(L"SwiftcastTray", (HINSTANCE)g_self);
    if (g_iconSmall) { DestroyIcon(g_iconSmall); g_iconSmall = nullptr; }
    if (g_iconBig) { DestroyIcon(g_iconBig); g_iconBig = nullptr; }
    p_Shell_NotifyIconW = nullptr; p_ShellExecuteW = nullptr; p_DwmSetWindowAttribute = nullptr;
    if (dwm) FreeLibrary(dwm);
    if (g_shell32) { FreeLibrary(g_shell32); g_shell32 = nullptr; }
    if (g_ole32) {
        auto coUninit = comInit ? (PFN_CoUninitialize)GetProcAddress(g_ole32, "CoUninitialize") : nullptr;
        if (coUninit) coUninit();
        FreeLibrary(g_ole32); g_ole32 = nullptr;
    }
    g_threadExit.fetch_add(1);
    logf("ui: tray thread ended");
#ifndef SWIFTCAST_SELFTEST
    if (selfRef) FreeLibraryAndExitThread(selfRef, 0);
#endif
    return 0;
}

} // namespace ui

static bool ui_start(bool test)
{
    if (ui::g_thread) return false;
    ui::g_test = test;
    wcscpy_s(ui::g_iniPath, g_cfg.iniPath);
    ui::g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ui::g_thread = CreateThread(nullptr, 0, ui::thread_main, nullptr, 0, nullptr);
    if (!ui::g_thread) {
        logf("ui: thread could not be created (%lu)", GetLastError());
        if (ui::g_ready) { CloseHandle(ui::g_ready); ui::g_ready = nullptr; }
        return false;
    }
    return true;
}

static bool ui_stop(DWORD timeoutMs)
{
    if (!ui::g_thread) return true;
    if (ui::g_ready) WaitForSingleObject(ui::g_ready, timeoutMs);
    HWND h = ui::g_hidden.load();
    if (h) PostMessageW(h, ui::WM_UI_QUIT, 0, 0);
    const bool ended = WaitForSingleObject(ui::g_thread, timeoutMs) == WAIT_OBJECT_0;
    if (ended) {
        CloseHandle(ui::g_thread); ui::g_thread = nullptr;
        if (ui::g_ready) { CloseHandle(ui::g_ready); ui::g_ready = nullptr; }
    }
    return ended;
}

static void ui_detach(bool terminating)
{
    if (!ui::g_thread || terminating) return;
    HWND h = ui::g_hidden.load();
    if (h) PostMessageW(h, ui::WM_UI_QUIT, 0, 0);
}
