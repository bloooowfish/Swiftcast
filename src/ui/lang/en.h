#pragma once

namespace ui {

static constexpr LangStrings kLangEn = {
    // Tray menu, tooltip & balloons
    .trayTipFmt             = L"Swiftcast %hs - %d/%d active",
    .menuStatusFmt          = L"Swiftcast %hs - %d/%d active",
    .menuOpen               = L"Open Settings",
    .menuLogs               = L"Open Logs",
    .menuHideSub            = L"Hide Tray Icon",
    .menuHideConfirm        = L"Hide (reappears on next launch)",
    .balloonFirstRunHkFmt   = L"Optimizations are running. Click the tray icon for settings, or press %s to toggle.",
    .balloonFirstRunNoHk    = L"Optimizations are running. Click the tray icon for settings.",
    .balloonHkOnFmt         = L"CPU Optimization on (%s)",
    .balloonHkOffFmt        = L"CPU Optimization off (%s)",
    .balloonStartupActiveFmt    = L"Active (%d/%d on)",
    .balloonStartupOff          = L"Loaded (CPU Optimization off)",
    .balloonStartupAttentionFmt = L"Needs attention (%d/%d on, %d skipped)",

    // Tile labels & tags
    .tilePatternMismatch    = L"Pattern mismatch (skipped)",
    .tileInstallFailed      = L"Install failed (see log)",
    .tileOverwritten        = L"Overwritten by another mod",
    .tileOverwrittenByFmt   = L"Overwritten by %s",
    .tileDisabled           = L"Off at startup",
    .tileNextLaunchOn       = L"Enabled on next launch",
    .tileOn                 = L"On",
    .tileOff                = L"Off (original code)",
    .tileNextLaunchOff      = L"Disabled on next launch",
    .actSeen                = L"Ran in the last second",
    .actIdle                = L"Idle in the last second",

    // DXGI status
    .dxgiActiveFmt          = L"Active (%d → %d)",
    .dxgiPending            = L"Pending",
    .dxgiDefault            = L"Default",

    // Header
    .btnTurnAllOff          = L"Turn all off",
    .btnTurnAllOn           = L"Turn all on",
    .pillAttentionFmt       = L"Attention %d",
    .pillMismatchFmt        = L"Mismatch %d",
    .pillActiveFmt          = L"Active (%d/%d)",
    .pillAllOff             = L"All off",

    // Tabs
    .tabGeneral             = L"General",
    .tabDetails             = L"Details",
    .tabInfo                = L"Info",

    // Patch-mismatch banner
    .bannerMismatchFmt      = L"%d feature(s) unavailable after a game update. Check for a new version.",
    .btnCheckReleases       = L"Check Releases",

    // General tab
    .masterPillAttentionFmt = L"Attention %d",
    .masterPillMismatchFmt  = L"Mismatch %d",
    .masterPillRestart      = L"Restart needed",
    .masterPillPartialFmt   = L"Partial %d/%d",
    .masterTitle            = L"CPU Optimization",
    .masterDesc             = L"Reduces CPU bottlenecks to improve frame rate and smoothness.",
    .masterHotkeyFmt        = L"Global hotkey: %s",

    .latTitle               = L"Input Latency",
    .latDefault             = L"Game",
    .latDesc                = L"Reduces queued frames to lower input-to-display latency.",
    .latHintPending         = L"Saved automatically. Takes effect after restarting the game. (Rec: 2)",
    .latHintRec             = L"'2' is recommended. Changes take effect on next launch.",

    // Details tab
    .badgeOverwritten       = L"Overwritten",
    .badgeFailed            = L"Failed",
    .badgeMismatch          = L"Mismatch",
    .badgeRestart           = L"Restart",
    .badgeDisabled          = L"Off at startup",
    .detailHoverHint        = L"Hover or focus an item for details. Switches apply immediately.",
    .grpRender              = L"Rendering",
    .grpMem                 = L"Memory & Threads",
    .grpAnim                = L"Character Animation",
    .grpTerrain             = L"Terrain & Collision",
    .grpCountFmt            = L"%d/%d on",

    // Info tab
    .verVerifyFmt           = L"%hs (Verify)",
    .lblVersion             = L"Version",
    .lblLanguage            = L"Language",
    .langAuto               = L"Auto",
    .troubleTitle           = L"Troubleshooting",
    .troubleDesc            = L"Open logs, copy diagnostics, or restore default settings.",
    .btnOpenLogs            = L"Open Logs",
    .btnCopyDiag            = L"Copy Diagnostics",
    .btnResetDefaults       = L"Reset Defaults",
    .btnResetConfirm        = L"Confirm Reset",
    .infoTrayHint           = L"Optimizations keep running even if you hide the tray icon.",
    .aboutTitle             = L"About",
    .aboutDisclaimer        = L"Unofficial fan-made tool, not affiliated with SQUARE ENIX CO., LTD.",
    .aboutTrademark         = L"FINAL FANTASY is a registered trademark of Square Enix Holdings Co., Ltd.",
    .aboutCopyright         = L"FINAL FANTASY XIV © SQUARE ENIX CO., LTD. All Rights Reserved.",
    .btnGitHub              = L"GitHub",

    // Footer status messages
    .msgAutoSaveFail        = L"Auto-save failed - check folder permissions",
    .msgMasterOn            = L"CPU Optimization on (saved)",
    .msgMasterOff           = L"CPU Optimization off (saved)",
    .msgTileOn              = L"Enabled (applied and saved)",
    .msgTileOff             = L"Disabled (original code, saved)",
    .msgNextLaunch          = L"Saved (applies on next launch)",
    .msgLatencySaved        = L"Saved (latency applies on next launch)",
    .msgLangSaved           = L"Language updated and saved",
    .msgCopied              = L"Diagnostics copied to clipboard",
    .msgCopyFail            = L"Failed to copy diagnostics",
    .msgReset               = L"Restored default settings and saved",
    .msgResetArm            = L"Click again within 3 seconds to restore defaults",
    .msgAllOn               = L"All optimizations enabled and saved",
    .msgAllOff              = L"All optimizations disabled and saved",
    .msgSaved               = L"Settings saved",

    // Per-feature labels & descriptions
    .feat = {
        .sst         = {L"Terrain Triangle Pre-Filter",  L"Skips out-of-bounds terrain triangles before detailed ray checks."},
        .icm         = {L"Material Check Batching",      L"Batches material collision tests in groups for faster traversal."},
        .posttick    = {L"Render List Prefetch",         L"Prefetches upcoming resource nodes before render notification walks."},
        .q40         = {L"Fast Rotation Unpack",         L"Decodes compressed character joint rotations quickly."},
        .q32         = {L"Batched Motion Rotation",      L"Unpacks animation interpolation rotations in batches."},
        .occl        = {L"Fast Occlusion Check",         L"Quickly culls objects hidden behind walls and terrain."},
        .occlSnap    = {L"Occlusion Matrix Snapshot",    L"Copies culling matrices upfront to avoid worker thread contention."},
        .pcbWrap     = {L"Fast Collision Buffer Clear",  L"Clears temporary collision scratch buffers quickly."},
        .pcbDecode   = {L"Batch Terrain Vertex Decode",  L"Decompresses terrain mesh vertices in batches."},
        .raySphere   = {L"Skip Ray-Sphere Sqrt",         L"Skips unnecessary square-root math in ray-sphere checks."},
        .pose        = {L"Fast Character Pose Math",     L"Accelerates skeleton pose copying and bone hierarchy updates."},
        .cmdSort     = {L"Fast Draw Command Sort",       L"Speeds up sorting of render draw command lists."},
        .rayTri      = {L"Multi-Triangle Ray Check",     L"Evaluates multiple ray-triangle intersections in parallel."},
        .allocLock   = {L"Reduced Allocator Locking",    L"Moves buffer copies and frees outside allocator lock scopes."},
        .ptSkipIdle  = {L"Skip Idle GPU Notifiers",      L"Omits idle resource entries during render notification walks."},
        .chainWake   = {L"Chained Worker Wakeup",        L"Wakes worker threads in a balanced chain instead of all at once."},
        .stagingPool = {L"Staging Buffer Reuse",         L"Pools and reuses temporary GPU upload staging buffers."},
        .frustum     = {L"Batch Frustum Culling",        L"Accelerates view-frustum visibility checks in batches."},
        .cullOpt     = {L"Fast Visibility Slot Scan",    L"Clears active slots only and scans visibility masks faster."},
        .skinning    = {L"Batch Skinning Matrix Math",   L"Batches bone transform loops for animated characters."},
    },
};

} // namespace ui
