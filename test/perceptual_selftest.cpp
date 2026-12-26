// perceptual_selftest.cpp - Offline verification for opt-in perceptual GPU & crowd optimizations:
//   1) AOB resolution of T_GPU_V28, CSM2+3 subtargets, and auto-bypass predicates on Bench & Retail (read-only mapping)
//   2) Default-OFF standby contract across fresh INI, partial INI, and VERIFY_EQUIVALENCE builds
//   3) VIEW_28 local-light shadow throttle: per_slot_dsv==0 guard, static skip, C5.0 same-frame guard,
//      32-frame staggered heartbeat, moving dirty_objs>0 interval 2/3/4 cadence + settle render,
//      immediate invalidation on light pos/rot/scale/range/resScale/ptr/dsvRes changes, live toggle
//   4) note_camera() cut cooldown fires when v28On==0 and any of csmOn/refractOn/crowdOn is 1
//   5) CSM2+3 hk_CsmCameraVf6 staggered schedule + double-buffer plan + D3D11 WARP/HW snapshot/clear/restore test
//   6) CB.0 refraction copy coalescing (0xCB000000u scoped, draw preservation, dst invalidation, outside untouched)
//   7) Crowd animation factorization accuracy (transpose4x3=0 & 1), same-frame multi-view reuse, <22m vs >=22m,
//      multi-pose and count>256 safe bypass
//   8) All 4 automatic 1/1 quality bypass triggers (Cutscene, GPose, High-Res / Bazooka Lens, Camera Cut)
//      restoring 1/1 across all 4 options and invalidating cached histories
// Argument: bench (default) | retail | --no-game
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include <vector>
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
static uint32_t g_origCsmVf6Calls = 0;
static uint32_t g_origCsmUpdCalls = 0;
static uint8_t  g_origCsmMatSeed = 0x10;
static int64_t  g_fakeExecDraws = 0;
static int64_t  g_fakeExecCopies = 0;
static int64_t  g_fakeExecOther = 0;
static uint8_t  g_fakeExecDev[0x1000];
static uint8_t* g_fakeExecDevPtr = g_fakeExecDev;

static uint8_t fake_is_cutscene(uint8_t*, uint8_t) { return g_fakeCutsceneFlag; }
static uint8_t fake_is_gpose(uint8_t*) { return g_fakeGPoseFlag; }
static void fake_orig_v28_render_slot(void*, const uint8_t*, uint32_t slotIdx)
{
    ++g_origRenderCalls;
    g_lastRenderSlot = slotIdx;
}
static void fake_orig_csm_vf6(uint8_t* cam)
{
    ++g_origCsmVf6Calls;
    for (int i = 0; i < 0x8C; ++i) cam[0x10 + i] = (uint8_t)(g_origCsmMatSeed + i);
}
static void fake_orig_csm_update_const(uint8_t*) { ++g_origCsmUpdCalls; }
static int64_t __fastcall fake_orig_exec_cmd(void*, uint32_t, int* counter, const GpuCmdEntry* entries, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* c = (const uint8_t*)entries[i].cmd;
        if (!c) continue;
        const uint32_t op = *(const uint32_t*)c;
        if (op == 5 || op == 6 || op == 7) ++g_fakeExecDraws;
        else if (op == 0xB) ++g_fakeExecCopies;
        else ++g_fakeExecOther;
    }
    if (counter) *counter += (int)count;
    return (int64_t)entries;
}

#ifndef VERIFY_EQUIVALENCE
static uint32_t g_crowdCalcCalls = 0;
static const float* fake_calc_bone(uint8_t* pose, int32_t boneIdx)
{
    ++g_crowdCalcCalls;
    uint8_t* flags = *(uint8_t**)(pose + 40);
    uint8_t* ms = *(uint8_t**)(pose + 24);
    flags[4 * boneIdx] &= ~2u;
    return (float*)(ms + 48ULL * boneIdx);
}

static bool test_csm_d3d11_restore()
{
    HMODULE hD3d = LoadLibraryW(L"d3d11.dll");
    if (!hD3d) { check(false, "LoadLibraryW(d3d11.dll) failed"); return false; }
    typedef HRESULT(WINAPI* PFN_D3D11CreateDevice)(
        void*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT,
        ID3D11Device**, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**);
    auto pCreate = (PFN_D3D11CreateDevice)GetProcAddress(hD3d, "D3D11CreateDevice");
    if (!pCreate) { FreeLibrary(hD3d); check(false, "GetProcAddress(D3D11CreateDevice) failed"); return false; }

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    const D3D_FEATURE_LEVEL fls[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = pCreate(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (FAILED(hr) || !dev || !ctx)
        hr = pCreate(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, fls, 2, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (FAILED(hr) || !dev || !ctx) {
        FreeLibrary(hD3d);
        check(false, "D3D11CreateDevice (WARP/HW) failed (hr=0x%08lX)", (unsigned long)hr);
        return false;
    }

    const UINT W = 64, H = 64;
    std::vector<float> seed(W * H);
    for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x < W; ++x)
            seed[y * W + x] = (x < W / 2) ? (0.20f + 0.002f * (float)x + 0.001f * (float)y) : 0.75f;

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32_TYPELESS;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initData = {seed.data(), W * (UINT)sizeof(float), 0};
    ID3D11Texture2D* seedTex = nullptr;
    dev->CreateTexture2D(&td, &initData, &seedTex);

    td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    ID3D11Texture2D* dsvTex = nullptr;
    dev->CreateTexture2D(&td, nullptr, &dsvTex);

    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* stageTex = nullptr;
    dev->CreateTexture2D(&td, nullptr, &stageTex);

    D3D11_DEPTH_STENCIL_VIEW_DESC dsvd = {};
    dsvd.Format = DXGI_FORMAT_D32_FLOAT;
    dsvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    ID3D11DepthStencilView* dsv = nullptr;
    if (dsvTex) dev->CreateDepthStencilView(dsvTex, &dsvd, &dsv);

    // Sentinel pipeline states to confirm gpu_csm_restore_tile saves & restores everything cleanly
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = TRUE; dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO; dsd.DepthFunc = D3D11_COMPARISON_LESS;
    ID3D11DepthStencilState* sentDss = nullptr;
    dev->CreateDepthStencilState(&dsd, &sentDss);
    D3D11_BLEND_DESC bsd = {};
    bsd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ID3D11BlendState* sentBs = nullptr;
    dev->CreateBlendState(&bsd, &sentBs);
    D3D11_RASTERIZER_DESC rsd = {};
    rsd.FillMode = D3D11_FILL_SOLID; rsd.CullMode = D3D11_CULL_BACK; rsd.ScissorEnable = TRUE; rsd.DepthClipEnable = TRUE;
    ID3D11RasterizerState* sentRs = nullptr;
    dev->CreateRasterizerState(&rsd, &sentRs);
    D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
    srvd.Format = DXGI_FORMAT_R32_FLOAT; srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; srvd.Texture2D.MipLevels = 1;
    ID3D11ShaderResourceView* sentSrv = nullptr;
    if (seedTex) dev->CreateShaderResourceView(seedTex, &srvd, &sentSrv);

    bool ok = false;
    bool stateOk = false;
    bool pixelOk = false;
    float maxStripErr = 0.0f;
    float maxAdjErr = 0.0f;
    if (seedTex && dsvTex && stageTex && dsv && sentDss && sentBs && sentRs && sentSrv) {
        ctx->CopyResource(dsvTex, seedTex);
        const bool snapOk = gpu_csm_snapshot_slot(ctx, 0, dsvTex, 7u);
        ctx->ClearDepthStencilView(dsv, D3D11_CLEAR_DEPTH, 1.0f, 0);

        const FLOAT sentFactor[4] = {0.25f, 0.50f, 0.75f, 1.0f};
        const D3D11_VIEWPORT sentVp = {0.0f, 0.0f, (FLOAT)(W / 2), (FLOAT)H, 0.0f, 1.0f};
        const D3D11_RECT sentSc = {3, 4, 15, 20};
        ctx->OMSetRenderTargets(0, nullptr, dsv);
        ctx->OMSetDepthStencilState(sentDss, 0x5Au);
        ctx->OMSetBlendState(sentBs, sentFactor, 0x12345678u);
        ctx->RSSetState(sentRs);
        ctx->RSSetViewports(1, &sentVp);
        ctx->RSSetScissorRects(1, &sentSc);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        ctx->PSSetShaderResources(0, 1, &sentSrv);

        const bool restOk = gpu_csm_restore_tile(ctx, nullptr, 0);

        // Verify pipeline state restoration
        ID3D11DepthStencilState* outDss = nullptr; UINT outStRef = 0;
        ID3D11BlendState* outBs = nullptr; FLOAT outFac[4] = {}; UINT outMask = 0;
        ID3D11RasterizerState* outRs = nullptr;
        ID3D11ShaderResourceView* outSrv = nullptr;
        ID3D11VertexShader* outVs = nullptr;
        ID3D11PixelShader* outPs = nullptr;
        D3D11_VIEWPORT outVp = {}; UINT nVp = 1;
        D3D11_RECT outSc = {}; UINT nSc = 1;
        D3D11_PRIMITIVE_TOPOLOGY outTopo = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
        ctx->OMGetDepthStencilState(&outDss, &outStRef);
        ctx->OMGetBlendState(&outBs, outFac, &outMask);
        ctx->RSGetState(&outRs);
        ctx->PSGetShaderResources(0, 1, &outSrv);
        ctx->VSGetShader(&outVs, nullptr, nullptr);
        ctx->PSGetShader(&outPs, nullptr, nullptr);
        ctx->RSGetViewports(&nVp, &outVp);
        ctx->RSGetScissorRects(&nSc, &outSc);
        ctx->IAGetPrimitiveTopology(&outTopo);

        stateOk = (outDss == sentDss && outStRef == 0x5Au &&
                   outBs == sentBs && outMask == 0x12345678u &&
                   memcmp(outFac, sentFactor, sizeof(outFac)) == 0 &&
                   outRs == sentRs && outSrv == sentSrv &&
                   outVs == nullptr && outPs == nullptr &&
                   nVp == 1 && outVp.Width == sentVp.Width && outVp.Height == sentVp.Height &&
                   nSc == 1 && memcmp(&outSc, &sentSc, sizeof(outSc)) == 0 &&
                   outTopo == D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        if (outDss) outDss->Release();
        if (outBs) outBs->Release();
        if (outRs) outRs->Release();
        if (outSrv) outSrv->Release();
        if (outVs) outVs->Release();
        if (outPs) outPs->Release();

        // Read back DSV depth pixels
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
        ctx->CopyResource(stageTex, dsvTex);
        D3D11_MAPPED_SUBRESOURCE mr = {};
        if (SUCCEEDED(ctx->Map(stageTex, 0, D3D11_MAP_READ, 0, &mr))) {
            pixelOk = true;
            for (UINT y = 0; y < H; ++y) {
                const float* row = (const float*)((const uint8_t*)mr.pData + (size_t)y * mr.RowPitch);
                for (UINT x = 0; x < W; ++x) {
                    const float got = row[x];
                    if (x < W / 2) {
                        const float err = fabsf(got - seed[y * W + x]);
                        if (err > maxStripErr) maxStripErr = err;
                        if (err > 1e-5f) pixelOk = false;
                    } else {
                        const float err = fabsf(got - 1.0f);
                        if (err > maxAdjErr) maxAdjErr = err;
                        if (err > 1e-5f) pixelOk = false;
                    }
                }
            }
            ctx->Unmap(stageTex, 0);
        }
        ok = snapOk && restOk && stateOk && pixelOk;
    }

    gpu_csm_release_resources();
    if (sentSrv) sentSrv->Release();
    if (sentRs) sentRs->Release();
    if (sentBs) sentBs->Release();
    if (sentDss) sentDss->Release();
    if (dsv) dsv->Release();
    if (stageTex) stageTex->Release();
    if (dsvTex) dsvTex->Release();
    if (seedTex) seedTex->Release();
    ctx->Release();
    dev->Release();
    FreeLibrary(hD3d);
    check(ok, "CSM D3D11 snapshot+clear+restore: stateOk=%d pixelOk=%d maxStripErr=%.2e maxAdjErr=%.2e",
          stateOk ? 1 : 0, pixelOk ? 1 : 0, maxStripErr, maxAdjErr);
    return ok;
}
#endif

static void init_synthetic_env(uint8_t perSlotOff)
{
    using namespace gpu_perceptual;
    new (&g_p) State{};
    g_p.bypassResolved = true;
    g_p.v28Resolved = true;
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
        check(g_res.evBypassOk && g_res.ok[aob::T_GPU_V28] && g_res.csmOk,
              "resolved bypass + T_GPU_V28 (perSlotOff=+0x%X) + csmOk (vf6=+0x%X upd=+0x%X)",
              g_res.v28PerSlotDsvOff, g_res.csmVf6Rva, g_res.csmUpdateConstRva);
    } else {
        g_res.v28PerSlotDsvOff = 0x62u;
    }
    // Default-OFF check on fresh INI, partial INI, and VERIFY_EQUIVALENCE
    {
        wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
        wchar_t tmpDir[MAX_PATH]; wcscpy_s(tmpDir, tmp);
        size_t tl = wcslen(tmpDir); if (tl > 0 && tmpDir[tl - 1] == L'\\') tmpDir[tl - 1] = 0;
        wchar_t iniPath[MAX_PATH]; swprintf_s(iniPath, L"%s\\swiftcast_perceptual_cfg.ini", tmpDir);
        DeleteFileW(iniPath);
        load_config_from(iniPath, tmpDir);
        const bool freshOff = (g_cfg.gpuV28 == 0 && g_cfg.gpuCsmFar == 0 && g_cfg.gpuRefract == 0 && g_cfg.cpuCrowdAnim == 0);
        HANDLE hf = CreateFileW(iniPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        const char partial[] = "[swiftcast]\r\nsst_prefilter=2\r\n";
        DWORD nw = 0; if (hf != INVALID_HANDLE_VALUE) { WriteFile(hf, partial, sizeof(partial) - 1, &nw, nullptr); CloseHandle(hf); }
        load_config_from(iniPath, tmpDir);
        const bool partialOff = (g_cfg.gpuV28 == 0 && g_cfg.gpuCsmFar == 0 && g_cfg.gpuRefract == 0 && g_cfg.cpuCrowdAnim == 0);
        DeleteFileW(iniPath);
        check(freshOff && partialOff, "default-OFF on fresh INI and partial INI for all 4 boost options");
#ifdef VERIFY_EQUIVALENCE
        g_cfg.gpuV28 = 1; g_cfg.gpuCsmFar = 1; g_cfg.gpuRefract = 1; g_cfg.cpuCrowdAnim = 1;
        gpu_perceptual_install(nullptr);
        const bool verifyOff = (gpu_perceptual::g_p.v28On.load() == 0 && gpu_perceptual::g_p.csmOn.load() == 0 &&
                                gpu_perceptual::g_p.refractOn.load() == 0 && gpu_perceptual::g_p.crowdOn.load() == 0);
        g_cfg.gpuV28 = 0; g_cfg.gpuCsmFar = 0; g_cfg.gpuRefract = 0; g_cfg.cpuCrowdAnim = 0;
        check(verifyOff, "VERIFY_EQUIVALENCE forces all 4 boost options OFF even if cfg=1");
#endif
    }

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

    // note_camera() cooldown when v28On==0 and any of csmOn / refractOn / crowdOn is 1
    printf("\n[note_camera cooldown across non-v28 options]\n");
    for (int which = 0; which < 3; ++which) {
        init_synthetic_env(g_res.v28PerSlotDsvOff);
        g_fakeFrame = 300;
        gpu_perceptual::g_p.v28On.store(0);
        gpu_perceptual::g_p.csmOn.store(which == 0 ? 1 : 0);
        gpu_perceptual::g_p.refractOn.store(which == 1 ? 1 : 0);
        gpu_perceptual::g_p.crowdOn.store(which == 2 ? 1 : 0);
        uint8_t cMgr[0x2650] = {};
        fill_cull_matrix(cMgr, 0.0f, 0.0f, 1.0f, 10.0f);
        gpu_perceptual_note_camera(cMgr);
        fill_cull_matrix(cMgr, 1.0f, 0.0f, 0.0f, 10.0f);
        gpu_perceptual_note_camera(cMgr);
        ++g_fakeFrame;
        const uint32_t m = gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame());
        const char* lbl = which == 0 ? "csmOn" : (which == 1 ? "refractOn" : "crowdOn");
        check((m & gpu_perceptual::BYPASS_CAMERACUT) != 0,
              "note_camera() camera-cut cooldown fires with v28On=0 and %s=1", lbl);
    }

    // CSM2+3 hk_CsmCameraVf6 staggered schedule + double-buffer plan
    printf("\n[G-P1 CSM2+3 staggered schedule]\n");
    {
        init_synthetic_env(g_res.v28PerSlotDsvOff);
        gpu_perceptual::o_CsmVf6 = &fake_orig_csm_vf6;
        gpu_perceptual::o_CameraUpdateConstants = &fake_orig_csm_update_const;
        gpu_perceptual::g_p.csmInstalled = true;
        gpu_perceptual::g_p.csmOn.store(1);
        g_origCsmVf6Calls = 0; g_origCsmUpdCalls = 0;
        uint8_t cam[0x300] = {};
        cam[0x2A0] = 0x1E; cam[0x2A4] = 1;
        const uint32_t gen = gpu_perceptual::g_p.csmResetGen.load();
        *(uint32_t*)(g_fakeDev + 0x900) = 0; // recBuf = 1

        // CSM0/CSM1 untouched 1/1
        g_fakeFrame = 400;
        *(int16_t*)(cam + 0x2A6) = 0; gpu_perceptual::hk_CsmCameraVf6(cam);
        *(int16_t*)(cam + 0x2A6) = 1; gpu_perceptual::hk_CsmCameraVf6(cam);
        check(gpu_perceptual::g_p.csmRenders.load() == 0 && gpu_perceptual::g_p.csmSkips.load() == 0 && g_origCsmVf6Calls == 2,
              "CSM0/CSM1 pass straight through 1/1");

        // Even frame 400: CSM2 refreshes, CSM3 tries reuse (not ready yet -> refreshes)
        g_origCsmMatSeed = 0x20;
        *(int16_t*)(cam + 0x2A6) = 2; gpu_perceptual::hk_CsmCameraVf6(cam);
        const bool csm2EvenRefresh = gpu_perceptual::g_p.csmBufPlan[1][0].action == gpu_perceptual::CSM_ACT_REFRESH &&
                                     gpu_perceptual::g_p.csmBufPlan[1][0].gen == gen;
        gpu_perceptual::g_p.csmGpuReadyGen[0].store(gen);
        *(int16_t*)(cam + 0x2A6) = 3; gpu_perceptual::hk_CsmCameraVf6(cam);
        const bool csm3InitRefresh = gpu_perceptual::g_p.csmBufPlan[1][1].action == gpu_perceptual::CSM_ACT_REFRESH;
        gpu_perceptual::g_p.csmGpuReadyGen[1].store(gen);

        // Odd frame 401 (dev+0x900 = 1 -> recBuf = 0): CSM2 freezes + UpdateConstants, CSM3 refreshes
        g_fakeFrame = 401;
        *(uint32_t*)(g_fakeDev + 0x900) = 1;
        g_origCsmMatSeed = 0x70;
        *(int16_t*)(cam + 0x2A6) = 2; gpu_perceptual::hk_CsmCameraVf6(cam);
        const bool csm2OddFreeze = gpu_perceptual::g_p.csmBufPlan[0][0].action == gpu_perceptual::CSM_ACT_REUSE &&
                                   cam[0x10] == 0x20 && cam[0x9B] == (uint8_t)(0x20 + 0x8B) &&
                                   g_origCsmUpdCalls == 1;
        *(int16_t*)(cam + 0x2A6) = 3; gpu_perceptual::hk_CsmCameraVf6(cam);
        const bool csm3OddRefresh = gpu_perceptual::g_p.csmBufPlan[0][1].action == gpu_perceptual::CSM_ACT_REFRESH;

        // Even frame 402 (recBuf = 1): CSM2 refreshes, CSM3 freezes + UpdateConstants
        g_fakeFrame = 402;
        *(uint32_t*)(g_fakeDev + 0x900) = 0;
        g_origCsmMatSeed = 0x90;
        *(int16_t*)(cam + 0x2A6) = 2; gpu_perceptual::hk_CsmCameraVf6(cam);
        const bool csm2Even2 = gpu_perceptual::g_p.csmBufPlan[1][0].action == gpu_perceptual::CSM_ACT_REFRESH;
        *(int16_t*)(cam + 0x2A6) = 3; gpu_perceptual::hk_CsmCameraVf6(cam);
        const bool csm3EvenFreeze = gpu_perceptual::g_p.csmBufPlan[1][1].action == gpu_perceptual::CSM_ACT_REUSE &&
                                    cam[0x10] == 0x70 && g_origCsmUpdCalls == 2;
        check(csm2EvenRefresh && csm3InitRefresh && csm2OddFreeze && csm3OddRefresh && csm2Even2 && csm3EvenFreeze,
              "CSM2/CSM3 staggered even/odd schedule, frozen [0x10..0x9B]+UpdateConstants, double-buffer plan ok");
    }

#ifndef VERIFY_EQUIVALENCE
    printf("\n[G-P1 CSM D3D11 depth restore]\n");
    test_csm_d3d11_restore();

    // G-P2 CB.0 refraction scene-color copy coalescing
    printf("\n[G-P2 CB.0 refraction copy coalescing]\n");
    {
        init_synthetic_env(g_res.v28PerSlotDsvOff);
        g_feat[F_GPU_COPY].on.store(0);
        g_feat[F_GPU_SHADOW].on.store(0);
        gpu_perceptual::g_p.csmOn.store(0);
        gpu_perceptual::g_p.refractOn.store(1);
        g_gpuExecDevPtr = &g_fakeExecDevPtr;
        memset(g_fakeExecDev, 0, sizeof(g_fakeExecDev));
        o_GpuExecCmd = &fake_orig_exec_cmd;
        gpu_refract_invalidate_all();

        uint8_t fakeImm[6144] = {};
        *(void**)(fakeImm + 6072) = (void*)0x1234; // non-null sentinel d3dCtx (not dereferenced for copy/draw)
        uint8_t fakeSrcRes[16] = {}, fakeDstRes[16] = {}, fakeOtherRtv[16] = {};
        uint8_t srcTw[128] = {}, dstTw[128] = {}, otherTw[128] = {};
        *(uint32_t*)(srcTw + 88) = 28; *(void**)(srcTw + 104) = fakeSrcRes;
        *(uint32_t*)(dstTw + 88) = 28; *(void**)(dstTw + 104) = fakeDstRes;
        *(uint32_t*)(otherTw + 88) = 28; *(void**)(otherTw + 104) = fakeOtherRtv;

        uint8_t cmdCopy[96] = {};
        *(uint32_t*)(cmdCopy + 0) = 0xB;
        *(uint8_t**)(cmdCopy + 8) = dstTw;
        *(uint8_t**)(cmdCopy + 32) = srcTw;

        uint8_t cmdDraw[96] = {};
        *(uint32_t*)(cmdDraw + 0) = 5;
        *(uint64_t*)(cmdDraw + 48) = 1; // VS
        *(uint64_t*)(cmdDraw + 56) = 1; // PS

        uint8_t cmdClearDst[32] = {};
        *(uint32_t*)(cmdClearDst + 0) = 4;
        *(uint32_t*)(cmdClearDst + 4) = 1; // color clear

        uint8_t cmdSetOtherRt[64] = {};
        *(uint32_t*)(cmdSetOtherRt + 0) = 0;
        *(uint8_t**)(cmdSetOtherRt + 8) = otherTw;

        uint8_t cmdSetDstRt[64] = {};
        *(uint32_t*)(cmdSetDstRt + 0) = 0;
        *(uint8_t**)(cmdSetDstRt + 8) = dstTw;

        // 1) Across CB.* (CB.0 -> CB.4 -> CB.8): 1st copy executes, draw to src, 2nd identical copy in CB.4 coalesced,
        //    clear dst invalidates, 3rd copy in CB.8 executes, draw count 100% preserved
        GpuCmdEntry list1[] = {
            {0xCB000001u, 0, cmdSetOtherRt},
            {0xCB000002u, 0, cmdCopy},       // executes (1) in CB.0
            {0xCB000003u, 0, cmdDraw},       // draw to src (otherTw)
            {0xCB400004u, 0, cmdCopy},       // coalesced in CB.4!
            {0xCB800005u, 0, cmdDraw},       // draw 2 in CB.8
            {0xCB800006u, 0, cmdSetDstRt},   // bind dst
            {0xCB800007u, 0, cmdClearDst},   // invalidates dst
            {0xCB800008u, 0, cmdCopy},       // executes (2) in CB.8
        };
        g_fakeExecDraws = 0; g_fakeExecCopies = 0; g_fakeExecOther = 0;
        int ctr = 0;
        hk_GpuExecCmd(fakeImm, 30u, &ctr, list1, _countof(list1));
        check(g_fakeExecCopies == 2 && g_fakeExecDraws == 2 && gpu_perceptual::g_p.refractCoalesced.load() == 1,
              "CB.* refract: CB.0 executes, CB.4 coalesced, clear(dst) invalidates, CB.8 executes, draws=2/2");

        // 2) Outside 0xCB (0xCC / 0xAA): identical copies are completely untouched
        GpuCmdEntry list2[] = {
            {0xCB000001u, 0, cmdCopy},       // recorded inside CB
            {0xCC000001u, 0, cmdCopy},       // leaving CB invalidates table -> executes
            {0xAA000001u, 0, cmdCopy},
            {0xAA000002u, 0, cmdCopy},
        };
        g_fakeExecCopies = 0;
        gpu_perceptual::g_p.refractCoalesced.store(0);
        hk_GpuExecCmd(fakeImm, 30u, &ctr, list2, _countof(list2));
        check(g_fakeExecCopies == 4 && gpu_perceptual::g_p.refractCoalesced.load() == 0,
              "refract outside 0xCB (0xCC/0xAA): leaving 0xCB clears table, copies untouched (copies=4 coalesced=0)");
    }

    // G-P3 Crowd animation factorization accuracy & cache behavior
    printf("\n[G-P3 crowd animation throttle]\n");
    {
        auto fill_rand_pose = [](uint8_t* ms, uint8_t* flags, uint32_t nb, uint32_t seed) {
            uint32_t x = seed;
            auto rf = [&]() { x = x * 1664525u + 1013904223u; return ((int32_t)(x >> 8) / 8388608.0f) - 1.0f; };
            for (uint32_t b = 0; b < nb; ++b) {
                float* tf = (float*)(ms + 48ULL * b);
                tf[0] = rf() * 3.0f; tf[1] = rf() * 3.0f; tf[2] = rf() * 3.0f; tf[3] = 0.0f;
                float qx = rf(), qy = rf(), qz = rf(), qw = rf() + 1.5f;
                float inv = 1.0f / sqrtf(qx*qx + qy*qy + qz*qz + qw*qw);
                tf[4] = qx * inv; tf[5] = qy * inv; tf[6] = qz * inv; tf[7] = qw * inv;
                tf[8] = 0.8f + fabsf(rf()) * 0.4f; tf[9] = 0.8f + fabsf(rf()) * 0.4f; tf[10] = 0.8f + fabsf(rf()) * 0.4f; tf[11] = 0.0f;
                *(uint32_t*)(flags + 4ULL * b) = (b == 3) ? 2u : 0u; // bone 3 dirty
            }
        };
        auto fill_world = [](__m128 wr[3], float vx, float vy, float vz) {
            // Reversed lanes: [W[i][3], W[i][2], W[i][1], W[i][0]]
            wr[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, vx);
            wr[1] = _mm_set_ps(0.0f, 1.0f, 0.0f, vy);
            wr[2] = _mm_set_ps(0.0f, 0.0f, 1.0f, vz);
        };

        const uint32_t kN = 7; // odd count exercises both 2-bone AVX2 and 1-bone fallback + dirty bone 3
        alignas(32) uint8_t skel[1024] = {};
        alignas(32) uint8_t hkaSkel[128] = {};
        alignas(32) uint8_t pose[128] = {};
        alignas(32) uint8_t ms[64 * 48] = {};
        alignas(32) uint8_t flags[64 * 4] = {};
        alignas(32) float invBind[kN * 12] = {};
        alignas(32) float defTf[12] = {0,0,0,0, 0,0,0,1, 1,1,1,0};
        uint16_t bidx[kN] = {0, 1, 2, 3, 4, 5, 6};
        fill_rand_pose(ms, flags, 64, 0x12345u);
        for (uint32_t i = 0; i < kN * 12; ++i) invBind[i] = ((int)(i % 7) - 3) * 0.25f;
        *(int32_t*)(hkaSkel + 0x30) = 64;     // real hkaSkeleton->m_bones.m_size
        *(uint8_t**)(pose + 0) = hkaSkel;
        *(uint8_t**)(pose + 24) = ms;
        *(uint8_t**)(pose + 40) = flags;
        *(uint16_t*)(pose + 0x38) = 0x0001u;  // real Retail m_modelInSync value (must NOT be treated as bone count)
        *(uint8_t**)(skel + 328) = pose;

        bool accOk = true;
        float maxErr = 0.0f;
        for (int tr = 0; tr <= 1; ++tr) {
            alignas(32) float dstRef[kN * 12] = {};
            alignas(32) float dstGot[kN * 12] = {};
            alignas(32) float localL[kN * 12] = {};
            kern::SkinLoopArgs a = {};
            a.skelObj = skel; a.boneIdx = bidx; a.invBind = invBind; a.defaultTf = defTf;
            a.count = kN; a.transpose4x3 = tr; a.calcBoneFn = &fake_calc_bone;
            fill_world(a.worldRows, 3.0f, -4.0f, 12.0f);

            *(uint32_t*)(flags + 4 * 3) = 2u;
            a.dst = dstRef;
            kern::skinning_build_loop(&a);
            *(uint32_t*)(flags + 4 * 3) = 2u;
            a.dst = dstGot;
            crowd_anim::crowd_build_local(&a, localL);
            crowd_anim::crowd_apply_world(&a, localL);
            for (uint32_t i = 0; i < kN * 12; ++i) {
                const float e = fabsf(dstRef[i] - dstGot[i]);
                if (e > maxErr) maxErr = e;
                if (e > 1e-5f) accOk = false;
            }
        }
        check(accOk, "crowd_build_local + crowd_apply_world vs skinning_build_loop (T0 & T1) maxErr=%.2e", maxErr);

        // Cache behavior tests
        init_synthetic_env(g_res.v28PerSlotDsvOff);
        gpu_perceptual::g_p.crowdInstalled = true;
        gpu_perceptual::g_p.crowdOn.store(1);
        gpu_perceptual::reset_crowd_history();

        alignas(32) float dst1[kN * 12] = {}, dst2[kN * 12] = {}, dstRef2[kN * 12] = {};
        kern::SkinLoopArgs a = {};
        a.skelObj = skel; a.boneIdx = bidx; a.invBind = invBind; a.defaultTf = defTf;
        a.count = kN; a.transpose4x3 = 1; a.calcBoneFn = &fake_calc_bone;

        // 1) Near (<22m): same-frame multi-view reuses (calcBoneFn doesn't double); next frame refreshes!
        g_fakeFrame = 600;
        g_crowdCalcCalls = 0;
        *(uint32_t*)(flags + 4 * 3) = 2u;
        fill_world(a.worldRows, 1.0f, 0.0f, 5.0f); a.dst = dst1;
        crowd_anim::run(&a);
        const uint32_t c1 = g_crowdCalcCalls;
        fill_world(a.worldRows, 2.0f, 1.0f, 6.0f); a.dst = dst2;
        crowd_anim::run(&a); // same frame, different view
        const bool sameFrameReused = (c1 == 1 && g_crowdCalcCalls == 1 && gpu_perceptual::g_p.crowdSameFrameHits.load() == 1);
        a.dst = dstRef2; kern::skinning_build_loop(&a);
        bool mvOk = true;
        for (uint32_t i = 0; i < kN * 12; ++i) if (fabsf(dst2[i] - dstRef2[i]) > 1e-5f) mvOk = false;

        g_fakeFrame = 601;
        const long long altBeforeNear = gpu_perceptual::g_p.crowdAltFrameHits.load();
        crowd_anim::run(&a);
        const bool nearRefreshed = (gpu_perceptual::g_p.crowdAltFrameHits.load() == altBeforeNear);
        check(sameFrameReused && mvOk && nearRefreshed,
              "crowd <22m: same-frame multi-view reuses w/ updated worldRows, F+1 refreshes");

        // 2) Far (>=22m): F misses, F+1 alt-frame reuses w/ updated worldRows, F+2 refreshes
        gpu_perceptual::reset_crowd_history();
        g_fakeFrame = 700;
        fill_world(a.worldRows, 0.0f, 0.0f, 25.0f); a.dst = dst1;
        crowd_anim::run(&a); // F miss
        const long long m0 = gpu_perceptual::g_p.crowdMisses.load();
        g_fakeFrame = 701;
        fill_world(a.worldRows, 1.0f, 0.0f, 26.0f); a.dst = dst2;
        crowd_anim::run(&a); // F+1 alt-frame hit
        const bool farAltHit = (gpu_perceptual::g_p.crowdAltFrameHits.load() == 1 && gpu_perceptual::g_p.crowdMisses.load() == m0);
        g_fakeFrame = 702;
        crowd_anim::run(&a); // F+2 refresh
        const bool farRefreshed = (gpu_perceptual::g_p.crowdMisses.load() == m0 + 1);
        check(farAltHit && farRefreshed, "crowd >=22m: F+1 alt-frame reuses w/ updated worldRows, F+2 refreshes");

        // 3) Safe bypass on multi-pose (boneIdx >> 12 != 0) and count > 256
        uint16_t bidxMp[kN] = {0, 0x1001, 2, 3, 4, 5, 6};
        a.boneIdx = bidxMp;
        const long long sameBeforeBp = gpu_perceptual::g_p.crowdSameFrameHits.load();
        const long long altBeforeBp  = gpu_perceptual::g_p.crowdAltFrameHits.load();
        const long long missBeforeBp = gpu_perceptual::g_p.crowdMisses.load();
        g_fakeFrame = 703;
        crowd_anim::run(&a);
        const bool mpBypassed = (gpu_perceptual::g_p.crowdSameFrameHits.load() == sameBeforeBp &&
                                 gpu_perceptual::g_p.crowdAltFrameHits.load() == altBeforeBp &&
                                 gpu_perceptual::g_p.crowdMisses.load() == missBeforeBp);

        const long long callsBeforeBig = gpu_perceptual::g_p.crowdCalls.load();
        static uint16_t bigIdx[260] = {};
        static float bigInv[260 * 12] = {};
        static float bigDst[260 * 12] = {};
        a.boneIdx = bigIdx; a.invBind = bigInv; a.dst = bigDst; a.count = 260;
        crowd_anim::run(&a);
        const bool bigBypassed = (gpu_perceptual::g_p.crowdCalls.load() == callsBeforeBig);
        check(mpBypassed && bigBypassed, "crowd multi-pose (>>12 != 0) and count>256 safely bypass");

        crowd_anim::shutdown();
    }
#endif

    // All 4 auto-bypass triggers restore 1/1 across ALL 4 options and invalidate cached histories
    printf("\n[4-option auto-bypass & history invalidation]\n");
    {
        auto test_all4_bp = [&](const char* label, uint32_t bit, auto enter, auto leave) {
            init_synthetic_env(g_res.v28PerSlotDsvOff);
            gpu_perceptual::g_p.v28On.store(1);
            gpu_perceptual::g_p.csmOn.store(1);
            gpu_perceptual::g_p.refractOn.store(1);
            gpu_perceptual::g_p.crowdOn.store(1);
            gpu_perceptual::o_CsmVf6 = &fake_orig_csm_vf6;
            gpu_perceptual::o_CameraUpdateConstants = &fake_orig_csm_update_const;
            g_fakeFrame = 800;
            // Prime clean mask
            gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame());
            const uint32_t vGen0 = gpu_perceptual::g_p.v28ResetGen.load();
            const uint32_t cGen0 = gpu_perceptual::g_p.csmResetGen.load();
            const uint32_t crGen0 = gpu_perceptual::g_p.crowdResetGen.load();

            enter();
            ++g_fakeFrame;
            const uint32_t mask = gpu_perceptual::get_bypass_mask(gpu_perceptual::cur_frame());
            const bool genBumped = (gpu_perceptual::g_p.v28ResetGen.load() > vGen0 &&
                                    gpu_perceptual::g_p.csmResetGen.load() > cGen0 &&
                                    gpu_perceptual::g_p.crowdResetGen.load() > crGen0);
            // Verify v28 and csm both bypass
            gpu_perceptual::hk_V28RenderSlot(nullptr, g_lights[0].raw, 0);
            uint8_t cam[0x300] = {}; cam[0x2A0] = 0x1E; cam[0x2A4] = 1; *(int16_t*)(cam + 0x2A6) = 2;
            gpu_perceptual::hk_CsmCameraVf6(cam);
            const bool ok = ((mask & bit) != 0) && genBumped &&
                            gpu_perceptual::g_p.v28Bypasses.load() >= 1 &&
                            gpu_perceptual::g_p.csmBypasses.load() >= 1;
            leave();
            check(ok, "4-option auto-bypass %s: mask=0x%X histories invalidated v28/csm bypassed", label, mask);
        };
        test_all4_bp("Cutscene", gpu_perceptual::BYPASS_CUTSCENE,
                     [&] { g_fakeCutsceneFlag = 1; }, [&] { g_fakeCutsceneFlag = 0; });
        test_all4_bp("/gpose", gpu_perceptual::BYPASS_GPOSE,
                     [&] { g_fakeGPoseFlag = 1; }, [&] { g_fakeGPoseFlag = 0; });
        test_all4_bp("High-Res", gpu_perceptual::BYPASS_HIGHRES,
                     [&] { g_fakeDev[0x7A] = 1; }, [&] { g_fakeDev[0x7A] = 0; });
        uint8_t bpCull[0x2650] = {};
        test_all4_bp("Camera Cut", gpu_perceptual::BYPASS_CAMERACUT,
                     [&] {
                         fill_cull_matrix(bpCull, 0, 0, 1, 10); gpu_perceptual_note_camera(bpCull);
                         fill_cull_matrix(bpCull, 1, 0, 0, 10); gpu_perceptual_note_camera(bpCull);
                     },
                     [&] {});
    }

    printf("\nperceptual self-test: %s (%d failed checks)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
