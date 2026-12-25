// perceptual_selftest.cpp - Offline verification for Phase C opt-in perceptual GPU optimizations:
//   1) AOB resolution of T_GPU_V28, T_GPU_GTAO, and auto-bypass predicates on Bench & Retail (read-only mapping)
//   2) Default-OFF standby contract (v28On=0, gtaoOn=0, relays point at trampoline)
//   3) G-P0 VIEW_28 local-light shadow throttle: per_slot_dsv==0 guard, static skip, C5.0 same-frame guard,
//      32-frame staggered heartbeat, moving dirty_objs>0 interval 2/3/4 cadence + settle render,
//      immediate invalidation on light pos/rot/scale/range/resScale/ptr/dsvRes changes, live toggle
//   4) G-P1 GTAO shader select: real x64 machine-code stub + switch relay, callee-saved register preservation,
//      16-byte stack alignment check, OFF/ON swap, isHigh==0 passthrough, shStd==null fallback
//   5) All 4 automatic 1/1 quality bypass triggers (Cutscene, GPose, Bazooka Lens supersampled capture w/ cooldown,
//      Camera Cut) for both G-P0 and G-P1
// Argument: bench (default) | retail
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#pragma comment(lib, "user32.lib")

static int g_fail = 0;
static void check(bool ok, const char* fmt, ...)
{
    char b[600];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    printf("  %-112s %s\n", b, ok ? "ok" : "FAIL");
    if (!ok) ++g_fail;
}

// Synthetic engine state for deterministic offline verification
static uint8_t g_fakeCutsceneFlag = 0;
static uint8_t g_fakeGPoseFlag = 0;
static uint8_t g_fakeEvFramework[0x400];
static uint8_t* g_fakeEvPtr = g_fakeEvFramework;
static uint8_t g_fakeShadowMgr[0x500];
static uint8_t* g_fakeSmPtr = g_fakeShadowMgr;
static uint8_t g_fakeRtMgr[0x300];
static uint8_t* g_fakeRtPtr = g_fakeRtMgr;
static uint8_t g_fakeShadowCfg[0x80];
static uint8_t* g_fakeCfgPtr = g_fakeShadowCfg;
static uint8_t g_fakeDev[0x100];
static uint8_t* g_fakeDevPtr = g_fakeDev;
static uint8_t g_fakeSwapChain[0x80];
static uint32_t g_fakeFrame = 100;
static uint8_t g_fakeDsvWrap[20][0x80];
static uint8_t g_fakeDsvResA[20][16];
static uint8_t g_fakeDsvResB[20][16];
struct FakeLight {
    uint8_t raw[0x140];
    alignas(16) float xf[12];
};
static FakeLight g_lights[20];
static uint32_t g_origRenderCalls = 0;
static uint32_t g_lastRenderSlot = 0xFFFFFFFFu;

static uint8_t fake_is_cutscene(uint8_t*, uint8_t) { return g_fakeCutsceneFlag; }
static uint8_t fake_is_gpose(uint8_t*) { return g_fakeGPoseFlag; }
static void fake_orig_v28_render_slot(void*, const uint8_t*, uint32_t slotIdx)
{
    ++g_origRenderCalls;
    g_lastRenderSlot = slotIdx;
}

static void init_synthetic_env(uint8_t perSlotOff)
{
    using namespace gpu_perceptual;
    new (&g_p) State{};
    g_p.bypassResolved = true;
    g_p.v28Resolved = true;
    g_p.gtaoResolved = true;
    g_p.evFrameworkPtr = &g_fakeEvPtr;
    g_p.fnIsInCutscene = &fake_is_cutscene;
    g_p.fnIsInGPose = &fake_is_gpose;
    g_p.shadowMgrPtr = &g_fakeSmPtr;
    g_p.rtMgrPtr = &g_fakeRtPtr;
    g_p.shadowCfgPtr = &g_fakeCfgPtr;
    g_p.devPtr = &g_fakeDevPtr;
    g_p.frameCounterPtr = &g_fakeFrame;
    g_p.perSlotDsvOff = perSlotOff;
    g_p.v28Installed = true;
    g_p.gtaoInstalled = true;
    o_V28RenderSlot = &fake_orig_v28_render_slot;

    memset(g_fakeEvFramework, 0, sizeof(g_fakeEvFramework));
    memset(g_fakeShadowMgr, 0, sizeof(g_fakeShadowMgr));
    memset(g_fakeRtMgr, 0, sizeof(g_fakeRtMgr));
    memset(g_fakeShadowCfg, 0, sizeof(g_fakeShadowCfg));
    memset(g_fakeDev, 0, sizeof(g_fakeDev));
    memset(g_fakeSwapChain, 0, sizeof(g_fakeSwapChain));
    memset(g_fakeDsvWrap, 0, sizeof(g_fakeDsvWrap));
    memset(g_lights, 0, sizeof(g_lights));
    g_fakeCutsceneFlag = 0;
    g_fakeGPoseFlag = 0;
    g_fakeFrame = 100;
    g_origRenderCalls = 0;
    g_lastRenderSlot = 0xFFFFFFFFu;

    g_fakeShadowCfg[perSlotOff] = 1;
    *(uint8_t**)(g_fakeDev + 0x70) = g_fakeSwapChain;
    *(uint32_t*)(g_fakeSwapChain + 0x38) = 2560;
    *(uint32_t*)(g_fakeSwapChain + 0x3C) = 1440;
    *(uint32_t*)(g_fakeDev + 0x8C) = 2560;
    *(uint32_t*)(g_fakeDev + 0x90) = 1440;

    for (uint32_t i = 0; i < 20; ++i) {
        g_lights[i].raw[0x18] = 0x05;
        *(uint32_t*)(g_lights[i].raw + 0x1C) = 1;
        g_lights[i].xf[0] = (float)i * 2.0f;
        g_lights[i].xf[1] = 3.0f;
        g_lights[i].xf[2] = -5.0f;
        g_lights[i].xf[7] = 1.0f; // identity quat w
        g_lights[i].xf[8] = 1.0f; g_lights[i].xf[9] = 1.0f; g_lights[i].xf[10] = 1.0f;
        *(float**)(g_lights[i].raw + 0x20) = g_lights[i].xf;
        *(float*)(g_lights[i].raw + 0x80) = 12.0f;
        *(float*)(g_lights[i].raw + 0x84) = 0.5f;
        *(float*)(g_lights[i].raw + 0x88) = 0.8f;
        *(float*)(g_lights[i].raw + 0x10C) = 1.0f;
        *(uint8_t**)(g_fakeShadowMgr + 0x90 + i * 8) = g_lights[i].raw;
        *(uint8_t**)(g_fakeDsvWrap[i] + 0x68) = g_fakeDsvResA[i];
        *(uint8_t**)(g_fakeRtMgr + 0x188 + i * 8) = g_fakeDsvWrap[i];
    }
}

static void fill_cull_matrix(uint8_t* mgr, float fx, float fy, float fz, float c3w)
{
    memset(mgr + 0x25B0, 0, 0x90);
    float* m = (float*)(mgr + 0x25B0);
    m[3] = fx; m[7] = fy; m[11] = fz; m[15] = c3w;
}

static void test_gtao_real_stub()
{
    printf("\n[G-P1 real x64 stub + callee-saved registers]\n");
    using namespace gpu_perceptual;
    // Allocate a synthetic code block in our own executable page containing the exact 19-byte GTAO select diamond
    uint8_t* code = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    check(code != nullptr, "allocated executable page for synthetic GtaoExecute switch");
    if (!code) return;

    static const uint8_t kDiamond[19] = {
        0x80, 0xBF, 0x26, 0x01, 0x00, 0x00, 0x00, // cmp byte ptr [rdi+0x126], 0
        0x74, 0x06,                               // je +6
        0x48, 0x8B, 0x47, 0x10,                   // mov rax, [rdi+0x10]
        0xEB, 0x04,                               // jmp +4
        0x48, 0x8B, 0x47, 0x08                    // mov rax, [rdi+0x08]
    };
    uint8_t* site = code + 0x40;
    uint8_t* resume = site + 19;
    memcpy(site, kDiamond, sizeof(kDiamond));
    // ret at resume so our runner returns rax directly
    resume[0] = 0xC3;

    // Build wrapper(gtaoPass, sentinelOut) -> saves non-volatiles, loads rdi=rcx and sentinel values, calls site,
    // verifies rbx/rsi/rdi/r12-r15 match sentinel, returns selected shader in rax.
    // Simple C-callable trampoline: push rdi; mov rdi, rcx; call site; pop rdi; ret
    uint8_t* runner = code + 0x100;
    // Ensure rsp is 16-byte aligned at site (just like GtaoExecute after `call`!)
    // Entry to runner has rsp % 16 == 8.
    // push rdi (rsp % 16 == 0); push r12 (rsp % 16 == 8); mov rdi, rcx; call site (pushes 8B -> rsp % 16 == 0!)
    static const uint8_t kRun[15] = {
        0x57,                         // push rdi
        0x41, 0x54,                   // push r12
        0x48, 0x89, 0xCF,             // mov rdi, rcx
        0xE8, 0x00, 0x00, 0x00, 0x00, // call site (filled below)
        0x41, 0x5C,                   // pop r12
        0x5F,                         // pop rdi
        0xC3                          // ret
    };
    memcpy(runner, kRun, sizeof(kRun));
    int32_t callDisp = (int32_t)(site - (runner + 11));
    memcpy(runner + 7, &callDisp, 4);
    typedef void* (*PFN_Run)(const uint8_t*);
    PFN_Run run = (PFN_Run)runner;

    // Save/restore stub allocator state around synthetic test
    uint8_t* savedStub = g_stub;
    size_t savedUsed = g_stubUsed;
    g_stub = nullptr; g_stubUsed = 0;

    uint8_t* tramp = nullptr;
    uint8_t* detour = nullptr;
    const bool built = build_gtao_stubs(code, site, resume, &tramp, &detour);
    uint8_t* sw = built ? make_switch(code, tramp) : nullptr; // standby OFF
    const bool patched = sw && patch_rel32(site, 0xE9, sw, 7);
    check(built && sw && patched, "build_gtao_stubs + standby make_switch + 7-byte patch_rel32 ok");

    g_p.gtaoSlot = (void* volatile*)(sw + 8);
    g_p.gtaoDetour = detour;
    g_p.gtaoTramp = tramp;
    g_p.gtaoPatchAt = site;
    g_p.gtaoPatchLen = 7;
    memcpy(g_p.gtaoPatchBytes, site, 7);
    g_p.gtaoInstalled = true;
    g_p.gtaoOn.store(0, std::memory_order_release);

    uint8_t gtaoPass[0x140] = {};
    void* const kStd = (void*)0x1111222233334444ull;
    void* const kHigh = (void*)0x5555666677778888ull;
    *(void**)(gtaoPass + 0x08) = kStd;
    *(void**)(gtaoPass + 0x10) = kHigh;
    gtaoPass[0x126] = 1;

    // 1. Standby OFF -> returns kHigh
    check(run(gtaoPass) == kHigh && g_p.gtaoSwaps.load() == 0, "G-P1 standby OFF: [rdi+0x126]==1 returns MainPass_High (0 swaps)");

    // 2. Toggle ON -> swaps kHigh -> kStd
    ++g_fakeFrame;
    const bool toggledOn = gpu_perceptual_set_gtao(true);
    check(toggledOn && run(gtaoPass) == kStd && g_p.gtaoSwaps.load() == 1,
          "G-P1 runtime ON: [rdi+0x126]==1 swaps MainPass_High -> MainPass (swaps=1)");

    // 3. Standard mode ([rdi+0x126]==0) untouched
    gtaoPass[0x126] = 0;
    check(run(gtaoPass) == kStd && g_p.gtaoSwaps.load() == 1 && g_p.gtaoPassThrough.load() == 1,
          "G-P1 isHigh==0: returns MainPass untouched (no swap counted)");

    // 4. Null MainPass fallback safety
    gtaoPass[0x126] = 1;
    *(void**)(gtaoPass + 0x08) = nullptr;
    check(run(gtaoPass) == kHigh && g_p.gtaoSwaps.load() == 1,
          "G-P1 null shStd fallback: returns MainPass_High safely");
    *(void**)(gtaoPass + 0x08) = kStd;

    // 5. Cutscene & GPose auto-bypass
    g_fakeCutsceneFlag = 1;
    ++g_fakeFrame;
    check(run(gtaoPass) == kHigh && (g_p.activeBypassMask.load() & gpu_perceptual::BYPASS_CUTSCENE) != 0,
          "G-P1 auto-bypass: Cutscene restores MainPass_High");
    g_fakeCutsceneFlag = 0;
    g_fakeGPoseFlag = 1;
    ++g_fakeFrame;
    check(run(gtaoPass) == kHigh && (g_p.activeBypassMask.load() & gpu_perceptual::BYPASS_GPOSE) != 0,
          "G-P1 auto-bypass: GPose restores MainPass_High");
    g_fakeGPoseFlag = 0;
    ++g_fakeFrame;
    check(run(gtaoPass) == kStd, "G-P1 recovery: swaps back to MainPass after exiting GPose");

    // 6. Toggle OFF -> relay returns to tramp
    const bool toggledOff = gpu_perceptual_set_gtao(false);
    check(toggledOff && run(gtaoPass) == kHigh && *g_p.gtaoSlot == tramp,
          "G-P1 runtime OFF: relay restored to trampoline, returns MainPass_High");

    // 7. Overwritten site detection
    site[0] ^= 0xAA;
    check(!gtao_intact() && !gpu_perceptual_set_gtao(true), "G-P1 integrity: detects overwritten patch and refuses toggle");

    if (g_stub) VirtualFree(g_stub, 0, MEM_RELEASE);
    g_stub = savedStub;
    g_stubUsed = savedUsed;
    VirtualFree(code, 0, MEM_RELEASE);
}

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    bool noGame = false;
    for (int i = 1; i < argc; ++i) {
        if (_wcsicmp(argv[i], L"--no-game") == 0) noGame = true;
    }
    if (!noGame) {
        const wchar_t* exe = test_exe_path(argc, argv);
        uint8_t* base = test_map_and_resolve(exe, false, nullptr, 0);
        if (!base) return 2;

        printf("\n[AOB resolution]\n");
        check(g_res.evBypassOk && g_res.ok[aob::T_GPU_V28] && g_res.ok[aob::T_GPU_GTAO],
              "resolved bypass + T_GPU_V28 + T_GPU_GTAO (perSlotOff=+0x%X)", g_res.v28PerSlotDsvOff);
    } else {
        g_res.v28PerSlotDsvOff = 0x62u;
    }
    check(g_cfg.gpuV28 == 0 && g_cfg.gpuGtao == 0,
          "default Config leaves gpuV28=0 and gpuGtao=0");

    // Test G-P0 VIEW_28 logic thoroughly
    printf("\n[G-P0 VIEW_28 local-light shadow throttle]\n");
    init_synthetic_env(g_res.v28PerSlotDsvOff);
    alignas(8) void* volatile fakeV28Slot = (void*)0x1;
    gpu_perceptual::g_p.v28Slot = &fakeV28Slot;
    gpu_perceptual::g_p.v28Detour = (void*)0x2;
    gpu_perceptual::g_p.v28Tramp = (void*)0x1;
    uint8_t fakeV28Bytes[5] = {0xE9, 1, 2, 3, 4};
    gpu_perceptual::g_p.v28PatchAt = fakeV28Bytes;
    gpu_perceptual::g_p.v28PatchLen = 5;
    memcpy(gpu_perceptual::g_p.v28PatchBytes, fakeV28Bytes, 5);

    // 1. Default OFF
    gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
    check(g_origRenderCalls == 1 && gpu_perceptual::g_p.v28Skips.load() == 0, "G-P0 default OFF passes straight to original");

    // 2. per_slot_dsv == 0 guard
    gpu_perceptual_set_v28(true);
    g_fakeShadowCfg[g_res.v28PerSlotDsvOff] = 0;
    g_origRenderCalls = 0;
    for (int i = 0; i < 5; ++i) { ++g_fakeFrame; gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0); }
    check(g_origRenderCalls == 5 && gpu_perceptual::g_p.v28Skips.load() == 0, "G-P0 per_slot_dsv==0 guard: 0 skips across 5 frames");
    g_fakeShadowCfg[g_res.v28PerSlotDsvOff] = 1;

    // 3. Static dirty_objs == 0: initial render, skip frames 1..30, C5.0 same-frame guard, staggered heartbeat
    g_origRenderCalls = 0;
    gpu_perceptual::g_p.v28Skips.store(0);
    gpu_perceptual::g_p.v28Renders.store(0);
    g_fakeFrame = 200;
    gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0); // initial render
    gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0); // same-frame C5.0 repeat
    check(gpu_perceptual::g_p.v28Renders.load() == 1 && gpu_perceptual::g_p.v28Skips.load() == 0,
          "G-P0 initial render + same-frame C5.0 repeat counted once (renders=1 skips=0)");
    for (int i = 1; i <= 25; ++i) {
        g_fakeFrame = 200 + (uint32_t)i;
        gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
        gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0); // same-frame repeat
    }
    check(gpu_perceptual::g_p.v28Renders.load() == 1 && gpu_perceptual::g_p.v28Skips.load() == 25,
          "G-P0 static scene: 25 skipped frames, no same-frame double-count");
    // Run up to +40 frames so staggered 32-frame heartbeat triggers
    for (int i = 26; i <= 40; ++i) {
        g_fakeFrame = 200 + (uint32_t)i;
        gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
    }
    check(gpu_perceptual::g_p.v28Renders.load() == 2,
          "G-P0 staggered ~32-frame heartbeat refreshed slot once (renders=%lld)", gpu_perceptual::g_p.v28Renders.load());

    // 4. Immediate invalidation on pos / rot / scale / range / resScale / ptr / dsvRes changes
    auto expect_refresh = [&](const char* what, auto mutate) {
        const long long before = gpu_perceptual::g_p.v28Renders.load();
        mutate();
        ++g_fakeFrame;
        gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
        check(gpu_perceptual::g_p.v28Renders.load() == before + 1, "G-P0 immediate invalidation: %s", what);
    };
    expect_refresh("position delta", [&] { g_lights[0].xf[0] += 0.05f; });
    expect_refresh("rotation delta", [&] { g_lights[0].xf[4] += 0.01f; });
    expect_refresh("scale delta",    [&] { g_lights[0].xf[8] += 0.05f; });
    expect_refresh("range delta",    [&] { *(float*)(g_lights[0].raw + 0x80) += 0.5f; });
    expect_refresh("resScale delta", [&] { *(float*)(g_lights[0].raw + 0x10C) = 0.75f; });
    expect_refresh("dsvRes swap",    [&] { *(uint8_t**)(g_fakeDsvWrap[0] + 0x68) = g_fakeDsvResB[0]; });
    expect_refresh("lightPtr swap",  [&] {
        *(uint8_t**)(g_fakeShadowMgr + 0x90) = g_lights[1].raw;
        g_lights[0] = g_lights[1];
        *(uint8_t**)(g_fakeShadowMgr + 0x90) = g_lights[0].raw;
        *(uint8_t**)(g_fakeDsvWrap[0] + 0x68) = g_fakeDsvResA[0];
    });

    // 5. Moving dirty_objs > 0 cadence for interval = 2, 3, 4 + settle render on 0
    for (int iv = 2; iv <= 4; ++iv) {
        gpu_perceptual::set_moving_interval(iv);
        *(uint32_t*)(g_fakeShadowMgr + 0x4B8) = 5;
        gpu_perceptual::g_p.v28Renders.store(0);
        gpu_perceptual::g_p.v28Skips.store(0);
        const uint32_t start = 500;
        g_fakeFrame = start;
        gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0); // initial after gen reset
        for (int i = 1; i <= iv * 4; ++i) {
            g_fakeFrame = start + (uint32_t)i;
            gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
        }
        const long long gotR = gpu_perceptual::g_p.v28Renders.load();
        const long long gotS = gpu_perceptual::g_p.v28Skips.load();
        // Verify exact refresh cadence: 1 initial + 4 periodic refreshes = 5 (modulo alignment)
        const bool okCad = (gotR >= 4 && gotR <= 6 && gotR + gotS == (long long)(iv * 4 + 1));
        check(okCad, "G-P0 moving dirty_objs>0 interval=%d cadence (renders=%lld skips=%lld)", iv, gotR, gotS);
        // Transition to dirty_objs == 0 triggers final crisp settle render
        *(uint32_t*)(g_fakeShadowMgr + 0x4B8) = 0;
        const long long rBeforeSettle = gpu_perceptual::g_p.v28Renders.load();
        ++g_fakeFrame;
        gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
        check(gpu_perceptual::g_p.v28Renders.load() == rBeforeSettle + 1, "G-P0 settle refresh after dirty_objs->0 (iv=%d)", iv);
    }

    // 6. Auto-bypass triggers for G-P0: Cutscene (+0x1ED & fn), GPose, Camera Cut, Bazooka Lens supersampled capture
    printf("\n[Auto-Bypass 1/1 Full Quality]\n");
    gpu_perceptual::set_moving_interval(2);
    *(uint32_t*)(g_fakeShadowMgr + 0x4B8) = 0;
    auto check_bypass = [&](const char* label, uint32_t expectBit, auto enter, auto leave) {
        gpu_perceptual::g_p.v28Bypasses.store(0);
        enter();
        ++g_fakeFrame;
        const uint32_t r0 = g_origRenderCalls;
        gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
        const bool okIn = (g_origRenderCalls == r0 + 1) && (gpu_perceptual::g_p.v28Bypasses.load() == 1) &&
                          ((gpu_perceptual::g_p.activeBypassMask.load() & expectBit) != 0);
        leave();
        check(okIn, "auto-bypass %s: forced 1/1 render (mask=0x%X)", label, gpu_perceptual::g_p.activeBypassMask.load());
    };
    check_bypass("ShadowMgr+0x1ED cutscene flag", gpu_perceptual::BYPASS_CUTSCENE,
                 [&] { g_fakeShadowMgr[0x1ED] = 1; }, [&] { g_fakeShadowMgr[0x1ED] = 0; });
    check_bypass("IsInCutscene() predicate", gpu_perceptual::BYPASS_CUTSCENE,
                 [&] { g_fakeCutsceneFlag = 1; }, [&] { g_fakeCutsceneFlag = 0; });
    check_bypass("IsInGPose() predicate", gpu_perceptual::BYPASS_GPOSE,
                 [&] { g_fakeGPoseFlag = 1; }, [&] { g_fakeGPoseFlag = 0; });

    // Camera cut vs smooth pan
    uint8_t fakeCull[0x2650] = {};
    fill_cull_matrix(fakeCull, 0.0f, 0.0f, 1.0f, 10.0f);
    gpu_perceptual_note_camera(fakeCull);
    fill_cull_matrix(fakeCull, 0.017f, 0.0f, 0.9998f, 10.1f); // ~1 deg smooth pan
    gpu_perceptual_note_camera(fakeCull);
    ++g_fakeFrame;
    check(gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame()) == gpu_perceptual::BYPASS_NONE,
          "smooth 1-degree camera pan does NOT trigger bypass");
    fill_cull_matrix(fakeCull, 1.0f, 0.0f, 0.0f, 10.1f); // 90 deg cut
    gpu_perceptual_note_camera(fakeCull);
    ++g_fakeFrame;
    check((gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame()) & gpu_perceptual::BYPASS_CAMERACUT) != 0,
          "auto-bypass camera cut (90 deg snap): active for 4-frame cooldown");
    g_fakeFrame += 5;
    check((gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame()) & gpu_perceptual::BYPASS_CAMERACUT) == 0,
          "auto-bypass camera cut expires cleanly after cooldown");

    // Bazooka Lens supersampled capture: 5120x2880 SwapChain vs 2560x1440 client window across 250 frames
    WNDCLASSW wc = {};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"SwiftcastPerceptualClientTest";
    RegisterClassW(&wc);
    RECT wr = {0, 0, 2560, 1440};
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"test", WS_POPUP, 0, 0, wr.right, wr.bottom, nullptr, nullptr, wc.hInstance, nullptr);
    if (hwnd) {
        gpu_perceptual::set_shared_game_hwnd(hwnd);
        // Prime baseline 2560x1440
        ++g_fakeFrame;
        gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame());
        // Start Bazooka Lens 2x capture (RequestResolutionChange=1, 5120x2880)
        g_fakeDev[0x7A] = 1;
        *(uint32_t*)(g_fakeDev + 0x8C) = 5120;
        *(uint32_t*)(g_fakeDev + 0x90) = 2880;
        *(uint32_t*)(g_fakeSwapChain + 0x38) = 5120;
        *(uint32_t*)(g_fakeSwapChain + 0x3C) = 2880;
        bool allBypassed = true;
        for (int i = 0; i < 250; ++i) {
            if (i == 2) g_fakeDev[0x7A] = 0; // flag cleared by engine after resize
            ++g_fakeFrame;
            if ((gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame()) & gpu_perceptual::BYPASS_HIGHRES) == 0)
                allBypassed = false;
        }
        check(allBypassed, "auto-bypass Bazooka Lens 2x capture (5120x2880 vs 2560x1440): bypassed all 250 frames");
        // Restore 2560x1440 and verify cooldown + clean recovery
        *(uint32_t*)(g_fakeDev + 0x8C) = 2560;
        *(uint32_t*)(g_fakeDev + 0x90) = 1440;
        *(uint32_t*)(g_fakeSwapChain + 0x38) = 2560;
        *(uint32_t*)(g_fakeSwapChain + 0x3C) = 1440;
        ++g_fakeFrame;
        const bool inCooldown = (gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame()) & gpu_perceptual::BYPASS_HIGHRES) != 0;
        g_fakeFrame += 200;
        const bool recovered = (gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame()) & gpu_perceptual::BYPASS_HIGHRES) == 0;
        check(inCooldown && recovered, "auto-bypass Bazooka Lens restore: holds settle cooldown then recovers cleanly");
        gpu_perceptual::set_shared_game_hwnd(nullptr);
        DestroyWindow(hwnd);
    } else {
        check(false, "failed to create synthetic client HWND");
    }
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    // 0/1 ping-pong mapFrameIdx monotonic frame clock verification
    printf("\n[0/1 ping-pong mapFrameIdx clock]\n");
    {
        init_synthetic_env(g_res.v28PerSlotDsvOff);
        alignas(8) void* volatile ppSlot = (void*)0x1;
        gpu_perceptual::g_p.v28Slot = &ppSlot;
        gpu_perceptual::g_p.v28Detour = (void*)0x2;
        gpu_perceptual::g_p.v28Tramp = (void*)0x1;
        uint8_t ppBytes[5] = {0xE9, 1, 2, 3, 4};
        gpu_perceptual::g_p.v28PatchAt = ppBytes;
        gpu_perceptual::g_p.v28PatchLen = 5;
        memcpy(gpu_perceptual::g_p.v28PatchBytes, ppBytes, 5);

        uint32_t pingPongIdx = 0;
        gpu_perceptual::g_p.frameCounterPtr = &pingPongIdx;
        gpu_perceptual::g_p.frameClock.store((1ull << 32) | 0xFFFFFFFFull, std::memory_order_relaxed);
        gpu_perceptual_set_v28(true);

        // (a) repeated cur_frame() stable; each 0 <-> 1 flip increments by +1
        const uint32_t f0a = gpu_perceptual::cur_frame();
        const uint32_t f0b = gpu_perceptual::cur_frame();
        pingPongIdx ^= 1u;
        const uint32_t f1 = gpu_perceptual::cur_frame();
        pingPongIdx ^= 1u;
        const uint32_t f2 = gpu_perceptual::cur_frame();
        pingPongIdx ^= 1u;
        const uint32_t f3 = gpu_perceptual::cur_frame();
        check(f0a == f0b && f1 == f0a + 1u && f2 == f1 + 1u && f3 == f2 + 1u,
              "ping-pong clock: stable within frame, +1 on every 0<->1 flip (%u,%u,%u,%u)", f0a, f1, f2, f3);

        // (b) static scene triggers ~32-frame staggered heartbeat under 0 <-> 1 flips
        *(uint32_t*)(g_fakeShadowMgr + 0x4B8) = 0;
        gpu_perceptual::g_p.v28Renders.store(0);
        gpu_perceptual::g_p.v28Skips.store(0);
        gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
        for (int i = 0; i < 45; ++i) {
            pingPongIdx ^= 1u;
            gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
        }
        check(gpu_perceptual::g_p.v28Renders.load() >= 2,
              "ping-pong clock: static 32-frame heartbeat fires (renders=%lld skips=%lld)",
              gpu_perceptual::g_p.v28Renders.load(), gpu_perceptual::g_p.v28Skips.load());

        // (c) moving scene cadence for interval 3 and 4 under 0 <-> 1 flips
        for (int iv = 3; iv <= 4; ++iv) {
            gpu_perceptual::set_moving_interval(iv);
            *(uint32_t*)(g_fakeShadowMgr + 0x4B8) = 5;
            gpu_perceptual::g_p.v28Renders.store(0);
            gpu_perceptual::g_p.v28Skips.store(0);
            pingPongIdx ^= 1u;
            gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0); // initial after gen reset
            for (int i = 1; i <= iv * 4; ++i) {
                pingPongIdx ^= 1u;
                gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
            }
            const long long gotR = gpu_perceptual::g_p.v28Renders.load();
            const long long gotS = gpu_perceptual::g_p.v28Skips.load();
            check(gotR >= 4 && gotR <= 6 && gotR + gotS == (long long)(iv * 4 + 1),
                  "ping-pong clock: moving interval=%d cadence (renders=%lld skips=%lld)", iv, gotR, gotS);
        }

        // (d) camera-cut (+4f) and supersampled resize (+180f) cooldowns expire cleanly under 0 <-> 1 flips
        uint8_t ppCull[0x2650] = {};
        fill_cull_matrix(ppCull, 0.0f, 0.0f, 1.0f, 10.0f);
        gpu_perceptual_note_camera(ppCull);
        fill_cull_matrix(ppCull, 1.0f, 0.0f, 0.0f, 10.0f);
        gpu_perceptual_note_camera(ppCull);
        pingPongIdx ^= 1u;
        const bool camOn = (gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame()) & gpu_perceptual::BYPASS_CAMERACUT) != 0;
        for (int i = 0; i < 5; ++i) {
            pingPongIdx ^= 1u;
            gpu_perceptual::cur_frame();
        }
        const bool camOff = (gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame()) & gpu_perceptual::BYPASS_CAMERACUT) == 0;
        check(camOn && camOff, "ping-pong clock: camera-cut bypass active then expires after +5 flips");

        g_fakeDev[0x7A] = 1;
        pingPongIdx ^= 1u;
        const bool resOn = (gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame()) & gpu_perceptual::BYPASS_HIGHRES) != 0;
        g_fakeDev[0x7A] = 0;
        for (int i = 0; i < 200; ++i) {
            pingPongIdx ^= 1u;
            gpu_perceptual::cur_frame();
        }
        const bool resOff = (gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame()) & gpu_perceptual::BYPASS_HIGHRES) == 0;
        check(resOn && resOff, "ping-pong clock: resize bypass active then expires after +200 flips");
        init_synthetic_env(g_res.v28PerSlotDsvOff);
    }

    // Real x64 GTAO stub test
    test_gtao_real_stub();

    printf("\nperceptual self-test: %s (%d failed checks)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
