// dlss_selftest.cpp - Offline + Live-Hardware D3D11/NGX verification for Swiftcast Step 3 (gpu_dlss).
// Tests:
//   1) AOB resolution of T_GPU_DLSS (all 8 RVAs) on Bench & Retail
//   2) Pure kernel32 PE version reader on stock nvngx_dlss.dll (3.5.10.0) & OTA 160_E658700.bin (310.9.16.0)
//   3) dlss_bridge::find_best_ota() + stage_dll()
//   4) Version-safe clamp_preset() matrix
//   5) Live D3D11 + real _nvngx.dll PathListInfo loading (OTA preferred over stock 3.5.10.0)
//      + CreateFeature & EvaluateFeature across presets E/J/K/L/M and modes DLAA/UltraQ/Quality/Balanced/Perf/Custom
//   6) Synthetic hk_DlssUpdate hot-swap (0 spurious releases, 1-frame recreate on mode/scale/preset/DRS change, rollback on OFF)
//   7) Live D3D11 RCAS + Motion-Adaptive CS (R16G16B16A16_FLOAT & R8G8B8A8_UNORM), state restore & shutdown
//   8) OptiScaler conflict detector (positive & negative cases)
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include <d3d11.h>
#include <vector>
#include <math.h>
#pragma comment(lib, "d3d11.lib")

static int g_fail = 0;
static void check(bool ok, const char* fmt, ...)
{
    char b[600];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    printf("  %-112s %s\n", b, ok ? "ok" : "FAIL");
    if (!ok) ++g_fail;
}

static void clean_dir_tree(const wchar_t* dir)
{
    wchar_t pat[MAX_PATH];
    if (_snwprintf_s(pat, _countof(pat), _TRUNCATE, L"%s\\*", dir) <= 0) return;
    WIN32_FIND_DATAW fd = {};
    HANDLE hf = FindFirstFileW(pat, &fd);
    if (hf != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            wchar_t child[MAX_PATH];
            if (_snwprintf_s(child, _countof(child), _TRUNCATE, L"%s\\%s", dir, fd.cFileName) <= 0) continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) clean_dir_tree(child);
            else { SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL); DeleteFileW(child); }
        } while (FindNextFileW(hf, &fd));
        FindClose(hf);
    }
    SetFileAttributesW(dir, FILE_ATTRIBUTE_NORMAL);
    RemoveDirectoryW(dir);
}

// ---------------------------------------------------------------- Synthetic Dlss_update harness
static int g_synRelCalls = 0;
static uint8_t syn_orig_update(dlss_bridge::DlssObj* self, const uint32_t* outDims, uint8_t)
{
    self->desired.outW = outDims[0];
    self->desired.outH = outDims[1];
    self->desired.renderW = (outDims[0] * 2u) / 3u;
    self->desired.renderH = (outDims[1] * 2u) / 3u;
    self->desired.minW = outDims[0] / 2u;
    self->desired.minH = outDims[1] / 2u;
    self->desired.maxW = outDims[0];
    self->desired.maxH = outDims[1];
    self->desired.perfQuality = 2; // Quality
    self->desired.preset = 3;      // stock Preset C
    self->desired.sharpness = 0.0f;
    if ((self->flags & 0x30u) == 0 && memcmp(&self->active, &self->desired, 0x2C) != 0) {
        g_synRelCalls++;
        self->flags = (uint8_t)((self->flags & ~0x20u) | 0x10u);
        self->active = self->desired;
    }
    return 1;
}
static uint8_t syn_opt_set(dlss_bridge::DlssObj*, const uint32_t* outDims, int pq, dlss_bridge::DlssOptOut* oo)
{
    float s = (pq == 5) ? 1.0f : (pq == 2) ? (1.0f / 1.5f) : (pq == 1) ? (1.0f / 1.7f) : (pq == 0) ? 0.5f : (1.0f / 3.0f);
    uint32_t rw = dlss_bridge::align2((uint32_t)lroundf((float)outDims[0] * s));
    uint32_t rh = dlss_bridge::align2((uint32_t)lroundf((float)outDims[1] * s));
    if (pq == 2 && outDims[0] == 2560 && outDims[1] == 1440) {
        // D-FIX2: real NGX returns optW = 1707, optH = 960 for 2560x1440 pq=2 (Quality)
        oo->optW = 1707; oo->optH = 960;
    } else {
        oo->optW = rw; oo->optH = rh;
    }
    oo->minW = dlss_bridge::align2(outDims[0] / 2u);
    oo->minH = dlss_bridge::align2(outDims[1] / 2u);
    oo->maxW = outDims[0]; oo->maxH = outDims[1];
    oo->sharpness = 0.0f;
    return 1;
}
static void syn_release_feat(dlss_bridge::DlssObj*) { g_synRelCalls++; }

// Exact NVSDK_NGX_Parameter vtable layout verified from ffxiv_dx11.exe (Bench 0x142128CC0..0x142128E58)
struct NgxParam {
    virtual void Set_ULL(const char*, uint64_t) = 0;         // +0x00
    virtual void Set_Ptr(const char*, void*) = 0;            // +0x08
    virtual void Set_Res(const char*, ID3D11Resource*) = 0;  // +0x10
    virtual void Set_I(const char*, int32_t) = 0;            // +0x18
    virtual void Set_UI(const char*, uint32_t) = 0;          // +0x20
    virtual void Set_D(const char*, double) = 0;             // +0x28
    virtual void Set_F(const char*, float) = 0;              // +0x30
};

// Half-float helper for R16G16B16A16_FLOAT verification
static uint16_t f32_to_f16(float f)
{
    uint32_t x; memcpy(&x, &f, 4);
    uint32_t s = (x >> 16) & 0x8000u;
    int32_t  e = (int32_t)((x >> 23) & 0xFFu) - 127 + 15;
    uint32_t m = x & 0x7FFFFFu;
    if (e <= 0) return (uint16_t)s;
    if (e >= 31) return (uint16_t)(s | 0x7BFFu);
    return (uint16_t)(s | ((uint32_t)e << 10) | (m >> 13));
}
static float f16_to_f32(uint16_t h)
{
    uint32_t s = ((uint32_t)h & 0x8000u) << 16;
    uint32_t e = (h >> 10) & 0x1Fu;
    uint32_t m = h & 0x3FFu;
    uint32_t out = 0;
    if (e == 0) out = s;
    else if (e == 31) out = s | 0x7F800000u | (m << 13);
    else out = s | ((e + 112u) << 23) | (m << 13);
    float f; memcpy(&f, &out, 4); return f;
}

static bool test_live_rcas(ID3D11Device* dev, ID3D11DeviceContext* ctx)
{
    printf("\n[live D3D11 RCAS + motion-adaptive CS]\n");
    const UINT W = 64, H = 64;
    auto run_format = [&](DXGI_FORMAT fmt, bool isFp16, const char* label) {
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = W; td.Height = H; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = fmt; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;

        D3D11_TEXTURE2D_DESC sd = td;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.BindFlags = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

        // Build input image: left half flat dark (0.2), right half flat bright (0.8), hard edge at x=32
        std::vector<uint8_t> initBuf(W * H * (isFp16 ? 8 : 4));
        for (UINT y = 0; y < H; ++y) {
            for (UINT x = 0; x < W; ++x) {
                float v = (x >= 32) ? 0.8f : 0.2f;
                if (isFp16) {
                    uint16_t* p = (uint16_t*)(initBuf.data() + (y * W + x) * 8);
                    p[0] = f32_to_f16(v); p[1] = f32_to_f16(v); p[2] = f32_to_f16(v); p[3] = f32_to_f16(1.0f);
                } else {
                    uint8_t* p = initBuf.data() + (y * W + x) * 4;
                    uint8_t c = (uint8_t)lroundf(v * 255.0f);
                    p[0] = c; p[1] = c; p[2] = c; p[3] = 255;
                }
            }
        }
        D3D11_SUBRESOURCE_DATA initData = {initBuf.data(), W * (isFp16 ? 8u : 4u), 0};
        ID3D11Texture2D *tex = nullptr, *stage = nullptr;
        HRESULT hr = dev->CreateTexture2D(&td, &initData, &tex);
        HRESULT hr2 = dev->CreateTexture2D(&sd, nullptr, &stage);
        if (FAILED(hr) || FAILED(hr2)) { check(false, "RCAS %s tex create failed", label); return; }

        // Motion vector texture: zero everywhere except y >= 32 has MV=(2,0)
        D3D11_TEXTURE2D_DESC md = {};
        md.Width = W; md.Height = H; md.MipLevels = 1; md.ArraySize = 1;
        md.Format = DXGI_FORMAT_R16G16_FLOAT; md.SampleDesc.Count = 1;
        md.Usage = D3D11_USAGE_DEFAULT; md.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        std::vector<uint16_t> mvBuf(W * H * 2, 0);
        for (UINT y = 32; y < H; ++y)
            for (UINT x = 0; x < W; ++x)
                mvBuf[(y * W + x) * 2] = f32_to_f16(2.0f);
        D3D11_SUBRESOURCE_DATA mvData = {mvBuf.data(), W * 4u, 0};
        ID3D11Texture2D* mvTex = nullptr;
        dev->CreateTexture2D(&md, &mvData, &mvTex);

        auto sample_luma = [&](UINT x, UINT y) -> float {
            ctx->CopyResource(stage, tex);
            D3D11_MAPPED_SUBRESOURCE ms = {};
            if (FAILED(ctx->Map(stage, 0, D3D11_MAP_READ, 0, &ms))) return -1.0f;
            float v = 0.0f;
            if (isFp16) {
                const uint16_t* p = (const uint16_t*)((const uint8_t*)ms.pData + y * ms.RowPitch + x * 8);
                v = f16_to_f32(p[0]);
            } else {
                const uint8_t* p = (const uint8_t*)ms.pData + y * ms.RowPitch + x * 4;
                v = (float)p[0] / 255.0f;
            }
            ctx->Unmap(stage, 0);
            return v;
        };

        // 1) Sentinel CS state restore check
        D3D11_BUFFER_DESC cbd = {16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        ID3D11Buffer* sentinelCb = nullptr;
        dev->CreateBuffer(&cbd, nullptr, &sentinelCb);
        ctx->CSSetConstantBuffers(0, 1, &sentinelCb);

        // 2) Passthrough at (0,0) returns false and preserves edge
        const bool passRet = gpu_dlss_rcas_apply(ctx, tex, mvTex, 0.0f, 0.0f, 1.0f, 1.0f);
        const float edgeBefore = sample_luma(32, 16) - sample_luma(31, 16);

        // 3) Sharpen at (0.5, 0.0): edge contrast increases, flat regions preserved
        const bool shOk = gpu_dlss_rcas_apply(ctx, tex, mvTex, 0.5f, 0.0f, 1.0f, 1.0f);
        ID3D11Buffer* afterCb = nullptr;
        ctx->CSGetConstantBuffers(0, 1, &afterCb);
        const bool cbRestored = (afterCb == sentinelCb);
        if (afterCb) afterCb->Release();
        const float flatL = sample_luma(8, 16), flatR = sample_luma(56, 16);
        const float edgeAfter = sample_luma(32, 16) - sample_luma(31, 16);
        const bool flatOk = fabsf(flatL - 0.2f) < 0.01f && fabsf(flatR - 0.8f) < 0.01f;
        const bool edgeOk = edgeAfter >= edgeBefore - 0.001f;
        check(!passRet && shOk && cbRestored && flatOk && edgeOk,
              "RCAS %s: passthrough/sharpen/flat(%.3f,%.3f)/edge(%.3f->%.3f)/CS-restore",
              label, flatL, flatR, edgeBefore, edgeAfter);

        // 4) Motion-adaptive boost: row y=48 (MV=2) gets stronger edge delta than row y=16 (MV=0)
        ctx->UpdateSubresource(tex, 0, nullptr, initBuf.data(), W * (isFp16 ? 8u : 4u), 0);
        const bool mvOk = gpu_dlss_rcas_apply(ctx, tex, mvTex, 0.2f, 0.8f, 1.0f, 1.0f);
        const float edgeStatic = sample_luma(32, 16) - sample_luma(31, 16);
        const float edgeMoving = sample_luma(32, 48) - sample_luma(31, 48);
        check(mvOk && edgeMoving >= edgeStatic - 0.001f,
              "RCAS %s motion boost: static edge=%.3f moving edge=%.3f", label, edgeStatic, edgeMoving);

        // 5) Restore null CB and release
        ID3D11Buffer* nullCb = nullptr;
        ctx->CSSetConstantBuffers(0, 1, &nullCb);
        if (sentinelCb) sentinelCb->Release();
        if (mvTex) mvTex->Release();
        stage->Release();
        tex->Release();
    };

    run_format(DXGI_FORMAT_R16G16B16A16_FLOAT, true, "FP16");
    run_format(DXGI_FORMAT_R8G8B8A8_UNORM, false, "RGBA8");
    // D-RCAS Part 1: view caching, CB map dedup, no-motion CS variant, and release hook invalidation
    {
        gpu_dlss_rcas_shutdown();
        gpu_dlss_rcas_reset_stats();
        D3D11_TEXTURE2D_DESC td = {};
        td.Width = 64; td.Height = 64; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        ID3D11Texture2D* tex = nullptr;
        const bool okTex = SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &tex)) && tex != nullptr;
        bool okRun = okTex;
        for (int i = 0; i < 10 && okRun; ++i) {
            okRun = gpu_dlss_rcas_apply(ctx, tex, nullptr, 0.4f, 0.0f, 1.0f, 1.0f);
        }
        check(okRun && g_rcas.uavCreates.load() == 1 && g_rcas.srvCreates.load() == 0 &&
              g_rcas.cbMaps.load() == 1 && g_rcas.noMotionDispatches.load() == 10 && g_rcas.motionDispatches.load() == 0,
              "D-RCAS Part 1: 10 static frames -> uav=%llu srv=%llu cbMap=%llu noMv=%llu mv=%llu",
              (unsigned long long)g_rcas.uavCreates.load(), (unsigned long long)g_rcas.srvCreates.load(),
              (unsigned long long)g_rcas.cbMaps.load(), (unsigned long long)g_rcas.noMotionDispatches.load(),
              (unsigned long long)g_rcas.motionDispatches.load());
        dlss_bridge::o_DlssReleaseFeat = syn_release_feat;
        dlss_bridge::hk_DlssReleaseFeat(nullptr);
        check(!gpu_dlss_rcas_has_resources() && g_rcas.cachedOutUav == nullptr && g_rcas.cachedMvSrv == nullptr,
              "D-RCAS Part 1: hk_DlssReleaseFeat immediately released cached UAV/SRV/resources");
        if (tex) tex->Release();
    }
    // Mipmapped texture regression test (D-6: CopySubresourceRegion on mip 0)
    {
        D3D11_TEXTURE2D_DESC md = {};
        md.Width = 64; md.Height = 64; md.MipLevels = 2; md.ArraySize = 1;
        md.Format = DXGI_FORMAT_R16G16B16A16_FLOAT; md.SampleDesc.Count = 1;
        md.Usage = D3D11_USAGE_DEFAULT;
        md.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        ID3D11Texture2D* mipTex = nullptr;
        const bool created = SUCCEEDED(dev->CreateTexture2D(&md, nullptr, &mipTex)) && mipTex != nullptr;
        const bool mipOk = created && gpu_dlss_rcas_apply(ctx, mipTex, nullptr, 0.5f, 0.0f, 1.0f, 1.0f);
        check(mipOk, "RCAS FP16 MipLevels=2 (CopySubresourceRegion mip 0)");
        if (mipTex) mipTex->Release();
    }
    gpu_dlss_rcas_shutdown();
    check(!gpu_dlss_rcas_has_resources(), "RCAS shutdown freed all D3D11 resources");
    return true;
}

static void test_live_ngx(ID3D11Device* dev, ID3D11DeviceContext* ctx, const wchar_t* otaPath, const wchar_t* stockPath)
{
    printf("\n[live D3D11 + _nvngx.dll hardware test]\n");
    wchar_t drvDir[MAX_PATH] = {};
    if (!dlss_bridge::query_ngx_driver_dir(drvDir, _countof(drvDir))) {
        printf("  (no NVIDIA NGX driver dir found; skipping live NGX test)\n");
        return;
    }
    wchar_t nvngxPath[MAX_PATH];
    _snwprintf_s(nvngxPath, _countof(nvngxPath), _TRUNCATE, L"%s\\_nvngx.dll", drvDir);
    HMODULE hNvngx = LoadLibraryW(nvngxPath);
    if (!hNvngx) { check(false, "LoadLibraryW(_nvngx.dll) failed (%lu)", GetLastError()); return; }

    typedef uint32_t (*PFN_InitExt)(uint64_t, const wchar_t*, ID3D11Device*, int, const dlss_bridge::NgxFeatureCommonInfo*);
    typedef uint32_t (*PFN_GetCap)(void**);
    typedef uint32_t (*PFN_CreateFeat)(ID3D11DeviceContext*, int, void*, void**);
    typedef uint32_t (*PFN_EvalFeat)(ID3D11DeviceContext*, void*, void*, void*);
    typedef uint32_t (*PFN_ReleaseFeat)(void*);
    typedef uint32_t (*PFN_DestroyParams)(void*);
    typedef uint32_t (*PFN_Shutdown1)(ID3D11Device*);

    auto pInitExt  = (PFN_InitExt)GetProcAddress(hNvngx, "NVSDK_NGX_D3D11_Init_Ext");
    auto pGetCap   = (PFN_GetCap)GetProcAddress(hNvngx, "NVSDK_NGX_D3D11_GetCapabilityParameters");
    auto pCreate   = (PFN_CreateFeat)GetProcAddress(hNvngx, "NVSDK_NGX_D3D11_CreateFeature");
    auto pEval     = (PFN_EvalFeat)GetProcAddress(hNvngx, "NVSDK_NGX_D3D11_EvaluateFeature");
    auto pRelease  = (PFN_ReleaseFeat)GetProcAddress(hNvngx, "NVSDK_NGX_D3D11_ReleaseFeature");
    auto pDestroy  = (PFN_DestroyParams)GetProcAddress(hNvngx, "NVSDK_NGX_D3D11_DestroyParameters");
    auto pShutdown = (PFN_Shutdown1)GetProcAddress(hNvngx, "NVSDK_NGX_D3D11_Shutdown1");
    if (!pInitExt || !pGetCap || !pCreate || !pEval || !pRelease || !pDestroy) {
        check(false, "missing required _nvngx.dll exports");
        return;
    }

    wchar_t tmp[MAX_PATH], rootDir[MAX_PATH], otaDir[MAX_PATH], stockDir[MAX_PATH], stagedOta[MAX_PATH], stagedStock[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf_s(rootDir, _countof(rootDir), _TRUNCATE, L"%sswiftcast_dlss_ngx_%lu", tmp, GetCurrentProcessId());
    _snwprintf_s(otaDir, _countof(otaDir), _TRUNCATE, L"%s\\ota", rootDir);
    _snwprintf_s(stockDir, _countof(stockDir), _TRUNCATE, L"%s\\stock", rootDir);
    clean_dir_tree(rootDir);
    const bool stOta = dlss_bridge::stage_dll(otaPath, otaDir, stagedOta, _countof(stagedOta));
    const bool stStk = stockPath && stockPath[0] ? dlss_bridge::stage_dll(stockPath, stockDir, stagedStock, _countof(stagedStock)) : false;
    check(stOta, "staged OTA DLL to temp dir");

    HMODULE hPreloadedStock = nullptr;
    if (stockPath && stockPath[0] && path_is_file(stockPath)) {
        hPreloadedStock = LoadLibraryExW(stockPath, nullptr, 0);
        check(hPreloadedStock != nullptr, "pre-loaded stock nvngx_dlss.dll (simulating GetFeatureRequirements)");
    }

    const wchar_t* paths[2] = {stagedOta, stagedStock};
    dlss_bridge::NgxFeatureCommonInfo fci = {};
    fci.PathListInfo.Path = paths;
    fci.PathListInfo.Length = stStk ? 2u : 1u;

    const uint32_t ir = pInitExt(100918011, rootDir, dev, 21, &fci);
    if (hPreloadedStock) {
        check(GetModuleHandleW(L"nvngx_dlss.dll") == hPreloadedStock,
              "basename GetModuleHandleW returns pre-loaded stock module");
    }
    wchar_t loadedPath[MAX_PATH] = {};
    uint16_t loadedVer[4] = {};
    int resolvedKind = 0;
    dlss_bridge::resolve_loaded_dlss_module(stagedOta, 1, loadedPath, _countof(loadedPath), loadedVer, &resolvedKind);
    check(dlss_bridge::ngx_ok(ir) && resolvedKind == 1 && loadedVer[0] >= 310,
          "resolve_loaded_dlss_module preferred OTA %u.%u.%u.%u (kind=%d, res=0x%08X)",
          loadedVer[0], loadedVer[1], loadedVer[2], loadedVer[3], resolvedKind, ir);

    wchar_t fbPath[MAX_PATH] = {};
    uint16_t fbVer[4] = {};
    int fbKind = 0;
    const bool fbOk = dlss_bridge::resolve_loaded_dlss_module(L"C:\\__swiftcast_nonexistent_dlss_dir__", 1,
                                                              fbPath, _countof(fbPath), fbVer, &fbKind);
    if (hPreloadedStock) {
        check(fbOk && fbKind == 2 && fbVer[0] == 3,
              "resolve_loaded_dlss_module fallback returns stock %u.%u.%u.%u (kind=%d)",
              fbVer[0], fbVer[1], fbVer[2], fbVer[3], fbKind);
    }

    dlss_bridge::g_dlss.overrideOn.store(1);
    dlss_bridge::g_dlss.dllSource.store(dlss_bridge::SRC_OTA);
    dlss_bridge::g_dlss.loadedSourceKind.store(resolvedKind);
    const bool restartSame = dlss_bridge::needs_dll_restart();
    dlss_bridge::g_dlss.dllSource.store(dlss_bridge::SRC_STOCK);
    const bool restartDiff = dlss_bridge::needs_dll_restart();
    dlss_bridge::g_dlss.loadedSourceKind.store(0);
    dlss_bridge::g_dlss.overrideOn.store(0);
    dlss_bridge::g_dlss.dllSource.store(dlss_bridge::SRC_OTA);
    check(!restartSame && restartDiff,
          "needs_dll_restart: false on matching OTA, true after switching to Stock");

    void* params = nullptr;
    const uint32_t cr = pGetCap(&params);
    check(dlss_bridge::ngx_ok(cr) && params != nullptr, "GetCapabilityParameters ok (0x%08X)", cr);
    if (params) {
        auto* p = (NgxParam*)params;
        // Test presets E(5), J(10), K(11), L(12), M(13) with CreateFeature + EvaluateFeature
        const int testPresets[5] = {5, 10, 11, 12, 13};
        const uint32_t ow = 1280, oh = 720;
        const struct { const char* nm; uint32_t rw, rh, pq; } modes[8] = {
            {"DLAA",     1280, 720, 5},
            {"UltraQ",    984, 554, 2},
            {"Quality",   854, 480, 2},
            {"Balanced",  754, 424, 1},
            {"Perf",      640, 360, 0},
            {"Custom80", 1024, 576, 2},
            {"DFix2Q",   1706, 960, 2},
            {"DFix2UQ",  1969, 1108, 2},
        };
        auto make_tex = [&](uint32_t w, uint32_t h, DXGI_FORMAT fmt, UINT bind) -> ID3D11Texture2D* {
            D3D11_TEXTURE2D_DESC td = {};
            td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = fmt; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = bind;
            ID3D11Texture2D* t = nullptr;
            dev->CreateTexture2D(&td, nullptr, &t);
            return t;
        };
        ID3D11Texture2D* texOut = make_tex(ow, oh, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        for (int i = 0; i < 5; ++i) {
            const int pre = testPresets[i];
            const uint32_t rw = modes[i].rw, rh = modes[i].rh, pq = modes[i].pq;
            ID3D11Texture2D* texIn = make_tex(rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE);
            ID3D11Texture2D* texMv = make_tex(rw, rh, DXGI_FORMAT_R16G16_FLOAT, D3D11_BIND_SHADER_RESOURCE);
            ID3D11Texture2D* texDp = make_tex(rw, rh, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE);

            p->Set_UI("Width", rw);
            p->Set_UI("Height", rh);
            p->Set_UI("OutWidth", ow);
            p->Set_UI("OutHeight", oh);
            p->Set_I("PerfQualityValue", (int32_t)pq);
            p->Set_I("DLSS.Feature.Create.Flags", 10);
            p->Set_I("DLSS.Enable.Output.Subrects", 0);
            p->Set_UI("DLSS.Hint.Render.Preset.DLAA", (uint32_t)pre);
            p->Set_UI("DLSS.Hint.Render.Preset.Quality", (uint32_t)pre);
            p->Set_UI("DLSS.Hint.Render.Preset.Balanced", (uint32_t)pre);
            p->Set_UI("DLSS.Hint.Render.Preset.Performance", (uint32_t)pre);
            p->Set_UI("DLSS.Hint.Render.Preset.UltraPerformance", (uint32_t)pre);

            void* handle = nullptr;
            const uint32_t cfr = pCreate(ctx, 1, params, &handle);
            uint32_t evr = 0xBAD00001u;
            if (dlss_bridge::ngx_ok(cfr) && handle) {
                p->Set_Res("Color", texIn);
                p->Set_Res("Output", texOut);
                p->Set_Res("Depth", texDp);
                p->Set_Res("MotionVectors", texMv);
                p->Set_F("Jitter.Offset.X", 0.0f);
                p->Set_F("Jitter.Offset.Y", 0.0f);
                p->Set_F("Sharpness", 0.0f);
                p->Set_I("Reset", 1);
                p->Set_F("MV.Scale.X", 1.0f);
                p->Set_F("MV.Scale.Y", 1.0f);
                p->Set_UI("DLSS.Render.Subrect.Dimensions.Width", rw);
                p->Set_UI("DLSS.Render.Subrect.Dimensions.Height", rh);
                evr = pEval(ctx, handle, params, nullptr);
                pRelease(handle);
            }
            check(dlss_bridge::ngx_ok(cfr) && dlss_bridge::ngx_ok(evr),
                  "NGX %s (%ux%u->%ux%u pq=%u) preset=%s create=0x%08X eval=0x%08X",
                  modes[i].nm, rw, rh, ow, oh, pq, dlss_bridge::preset_label_a(pre), cfr, evr);
            if (texIn) texIn->Release();
            if (texMv) texMv->Release();
            if (texDp) texDp->Release();
        }
        // Extra check for mode[5] Custom80 with Preset K(11) and D-FIX2 odd-width modes (1706x960 / 1969x1108 -> 2560x1440)
        {
            const uint32_t rw = modes[5].rw, rh = modes[5].rh, pq = modes[5].pq;
            ID3D11Texture2D* texIn = make_tex(rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE);
            ID3D11Texture2D* texMv = make_tex(rw, rh, DXGI_FORMAT_R16G16_FLOAT, D3D11_BIND_SHADER_RESOURCE);
            ID3D11Texture2D* texDp = make_tex(rw, rh, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE);
            p->Set_UI("Width", rw); p->Set_UI("Height", rh); p->Set_UI("OutWidth", ow); p->Set_UI("OutHeight", oh);
            p->Set_I("PerfQualityValue", (int32_t)pq); p->Set_I("DLSS.Feature.Create.Flags", 10);
            p->Set_UI("DLSS.Hint.Render.Preset.Quality", 11);
            void* handle = nullptr;
            const uint32_t cfr = pCreate(ctx, 1, params, &handle);
            if (dlss_bridge::ngx_ok(cfr) && handle) pRelease(handle);
            check(dlss_bridge::ngx_ok(cfr), "NGX Custom80 (1024x576->1280x720 pq=2) preset=K create=0x%08X", cfr);
            if (texIn) texIn->Release();
            if (texMv) texMv->Release();
            if (texDp) texDp->Release();
        }
        {
            ID3D11Texture2D* texOut1440 = make_tex(2560, 1440, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
            for (int m = 6; m < 8; ++m) {
                const uint32_t rw = modes[m].rw, rh = modes[m].rh, pq = modes[m].pq;
                ID3D11Texture2D* texIn = make_tex(rw, rh, DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE);
                ID3D11Texture2D* texMv = make_tex(rw, rh, DXGI_FORMAT_R16G16_FLOAT, D3D11_BIND_SHADER_RESOURCE);
                ID3D11Texture2D* texDp = make_tex(rw, rh, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE);
                p->Set_UI("Width", rw); p->Set_UI("Height", rh); p->Set_UI("OutWidth", 2560); p->Set_UI("OutHeight", 1440);
                p->Set_I("PerfQualityValue", (int32_t)pq); p->Set_I("DLSS.Feature.Create.Flags", 10);
                p->Set_UI("DLSS.Hint.Render.Preset.Quality", 11);
                void* handle = nullptr;
                const uint32_t cfr = pCreate(ctx, 1, params, &handle);
                uint32_t evr = 0xBAD00001u;
                if (dlss_bridge::ngx_ok(cfr) && handle) {
                    p->Set_Res("Color", texIn); p->Set_Res("Output", texOut1440);
                    p->Set_Res("Depth", texDp); p->Set_Res("MotionVectors", texMv);
                    p->Set_F("Jitter.Offset.X", 0.0f); p->Set_F("Jitter.Offset.Y", 0.0f);
                    p->Set_F("Sharpness", 0.0f); p->Set_I("Reset", 1);
                    p->Set_F("MV.Scale.X", 1.0f); p->Set_F("MV.Scale.Y", 1.0f);
                    p->Set_UI("DLSS.Render.Subrect.Dimensions.Width", rw);
                    p->Set_UI("DLSS.Render.Subrect.Dimensions.Height", rh);
                    evr = pEval(ctx, handle, params, nullptr);
                    pRelease(handle);
                }
                check(dlss_bridge::ngx_ok(cfr) && dlss_bridge::ngx_ok(evr),
                      "NGX %s (%ux%u->2560x1440 pq=%u) create=0x%08X eval=0x%08X", modes[m].nm, rw, rh, pq, cfr, evr);
                if (texIn) texIn->Release();
                if (texMv) texMv->Release();
                if (texDp) texDp->Release();
            }
            if (texOut1440) texOut1440->Release();
        }
        if (texOut) texOut->Release();
        pDestroy(params);
    }
    if (pShutdown) pShutdown(dev);
    if (hPreloadedStock) FreeLibrary(hPreloadedStock);
    clean_dir_tree(rootDir);
}

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    const bool noGame = (argc >= 2 && _wcsicmp(argv[1], L"--no-game") == 0);
    bool hasStock = false;
    bool hasOta = false;
    wchar_t stockDll[MAX_PATH] = {};
    wchar_t otaPath[MAX_PATH] = {};

    if (noGame) {
        printf("dlss self-test: --no-game\n");
        printf("\n[PE version reader]\n");
        wchar_t sysDll[MAX_PATH] = {};
        const UINT sn = GetSystemDirectoryW(sysDll, MAX_PATH);
        if (sn > 0 && sn < MAX_PATH - 16) wcscat_s(sysDll, L"\\kernel32.dll");
        uint16_t kver[4] = {};
        const bool kpe = dlss_bridge::is_valid_x64_pe_file(sysDll) && dlss_bridge::read_pe_version(sysDll, kver);
        check(kpe && kver[0] >= 6, "system kernel32.dll x64 PE version %u.%u.%u.%u", kver[0], kver[1], kver[2], kver[3]);
    } else {
        const wchar_t* exe = test_exe_path(argc, argv);
        printf("dlss self-test: %ls\n", exe);

        // 1) AOB resolution
        uint8_t* base = test_map_and_resolve(exe, false, nullptr, 0);
        check(base && g_res.ok[aob::T_GPU_DLSS] && g_res.dlssUpdate && g_res.dlssInit && g_res.dlssOptSet &&
                  g_res.dlssQueueCrt && g_res.dlssCrtCb && g_res.dlssReleaseFeat && g_res.ngxInit && g_res.ngxEvalExt &&
                  g_res.dlssRmPtr != 0 && g_res.dlssRmMinHOff >= 0x400u,
              "T_GPU_DLSS resolved all 8 RVAs + RenderManager refs (rm=0x%X minHOff=0x%X)",
              g_res.dlssRmPtr, g_res.dlssRmMinHOff);

        // 2) PE version reader + OTA discovery
        printf("\n[PE version & OTA discovery]\n");
        wcscpy_s(stockDll, exe);
        if (wchar_t* sl = wcsrchr(stockDll, L'\\')) wcscpy_s(sl + 1, _countof(stockDll) - (sl + 1 - stockDll), L"nvngx_dlss.dll");
        uint16_t stockVer[4] = {};
        hasStock = path_is_file(stockDll) && dlss_bridge::read_pe_version(stockDll, stockVer);
        check(hasStock && stockVer[0] == 3, "stock nvngx_dlss.dll version %u.%u.%u.%u", stockVer[0], stockVer[1], stockVer[2], stockVer[3]);

        uint16_t otaVer[4] = {};
        hasOta = dlss_bridge::find_best_ota(otaPath, _countof(otaPath), otaVer);
        check(hasOta && otaVer[0] >= 310, "find_best_ota() -> %u.%u.%u.%u", otaVer[0], otaVer[1], otaVer[2], otaVer[3]);
    }

    // 3) Preset clamping matrix
    printf("\n[preset clamp matrix]\n");
    const uint16_t v35[4] = {3, 5, 10, 0}, v37[4] = {3, 7, 10, 0}, v3104[4] = {310, 4, 0, 0}, v3109[4] = {310, 9, 16, 0};
    bool cl = false;
    const bool c1 = dlss_bridge::clamp_preset(11, v35, &cl) == 0 && cl;
    const bool c2 = dlss_bridge::clamp_preset(5, v35, &cl) == 0 && cl;
    const bool c3 = dlss_bridge::clamp_preset(3, v35, &cl) == 3 && !cl;
    const bool c4 = dlss_bridge::clamp_preset(11, v37, &cl) == 5 && cl;
    const bool c5 = dlss_bridge::clamp_preset(13, v3104, &cl) == 11 && cl;
    const bool c6 = dlss_bridge::clamp_preset(13, v3109, &cl) == 13 && !cl;
    check(c1 && c2 && c3 && c4 && c5 && c6, "clamp_preset matrix (3.5.10 / 3.7.10 / 310.4 / 310.9.16)");

    // 4) Synthetic hk_DlssUpdate hot-swap + RenderManager resize trigger test
    printf("\n[synthetic hk_DlssUpdate hot-swap]\n");
    uint8_t fakeRm[0x800] = {};
    uint8_t* fakeRmPtr = fakeRm;
    const uint32_t kMinHOff = 0x706u;
    dlss_bridge::g_rmPtrGlobal = &fakeRmPtr;
    dlss_bridge::g_rmMinHOff = kMinHOff;
    auto rm_curH = [&]() -> uint16_t { return *(uint16_t*)(fakeRm + kMinHOff - 4u); };
    auto rm_flag = [&]() -> uint8_t  { return *(uint8_t*)(fakeRm + kMinHOff + 2u); };
    auto rm_clear = [&]() { *(uint16_t*)(fakeRm + kMinHOff - 4u) = 0; *(uint8_t*)(fakeRm + kMinHOff + 2u) = 0; };

    dlss_bridge::o_DlssUpdate = syn_orig_update;
    dlss_bridge::o_DlssOptSet = syn_opt_set;
    dlss_bridge::o_DlssReleaseFeat = syn_release_feat;
    dlss_bridge::g_dlss.cacheOutW = dlss_bridge::g_dlss.cacheOutH = 0;
    memcpy(dlss_bridge::g_dlss.loadedVer, v3109, sizeof(v3109));
    dlss_bridge::g_dlss.overrideOn.store(1);
    dlss_bridge::g_dlss.mode.store(dlss_bridge::MODE_DLAA);
    dlss_bridge::g_dlss.preset.store(11);
    dlss_bridge::g_dlss.drsLock.store(1);

    dlss_bridge::DlssObj obj = {};
    obj.flags = 0x03;
    const uint32_t dims[2] = {2560, 1440};
    g_synRelCalls = 0;
    rm_clear();
    dlss_bridge::hk_DlssUpdate(&obj, dims, 1);
    const bool initCreate = g_synRelCalls == 1 && obj.active.renderW == 2560 && obj.active.perfQuality == 5 &&
                            obj.active.preset == 11 && rm_flag() == 1 && rm_curH() == 1440;
    obj.flags = 0x03;
    g_synRelCalls = 0;
    rm_clear();
    for (int i = 0; i < 10; ++i) dlss_bridge::hk_DlssUpdate(&obj, dims, 1);
    check(initCreate && g_synRelCalls == 0 && rm_flag() == 0,
          "DLAA+K creates once (+rm resize 1440), 0 spurious releases/resizes over 10 steady frames");

    // (a) scale switch (DLAA 1440 -> UltraQ 1108, arg3=1) triggers resizeFlag=1 & curRenderH=1108, D-FIX2 renderW=1969
    dlss_bridge::g_dlss.mode.store(dlss_bridge::MODE_ULTRAQ);
    dlss_bridge::g_dlss.preset.store(13);
    g_synRelCalls = 0;
    rm_clear();
    dlss_bridge::hk_DlssUpdate(&obj, dims, 1);
    check(g_synRelCalls == 1 && obj.active.perfQuality == 2 && obj.active.preset == 13 &&
              obj.active.renderW == 1969 && obj.active.renderH == 1108 &&
              obj.active.minW == obj.active.renderW && obj.active.maxW == obj.active.renderW &&
              rm_flag() == 1 && rm_curH() == obj.active.renderH,
          "hot-swap UltraQ (PQ=2) + Preset M + DRS Lock triggered 1 recreate & rm resize (%ux%u, curH=%u flag=%u)",
          obj.active.renderW, obj.active.renderH, rm_curH(), rm_flag());

    // (a2) D-FIX2: MODE_QUALITY at 2560x1440 truncates NGX 1707x960 -> 1706x960 matching Upscaler_2DB7D0
    obj.flags = 0x03;
    dlss_bridge::g_dlss.mode.store(dlss_bridge::MODE_QUALITY);
    dlss_bridge::hk_DlssUpdate(&obj, dims, 1);
    check(obj.active.renderW == 1706 && obj.active.renderH == 960,
          "D-FIX2: MODE_QUALITY 2560x1440 aligns NGX 1707x960 -> %ux%u (want 1706x960)",
          obj.active.renderW, obj.active.renderH);
    obj.flags = 0x03;
    dlss_bridge::g_dlss.mode.store(dlss_bridge::MODE_ULTRAQ);
    dlss_bridge::hk_DlssUpdate(&obj, dims, 1);

    // (b) preset-only switch (M -> K, same resolution, arg3=1) leaves resizeFlag == 0
    obj.flags = 0x03;
    dlss_bridge::g_dlss.preset.store(11);
    g_synRelCalls = 0;
    rm_clear();
    dlss_bridge::hk_DlssUpdate(&obj, dims, 1);
    check(g_synRelCalls == 1 && obj.active.preset == 11 && rm_flag() == 0,
          "preset-only switch (M->K) recreated without spurious rm resize (flag=%u)", rm_flag());

    // (c) arg3 == 0 call leaves resizeFlag == 0 even when resolution changes
    obj.flags = 0x03;
    dlss_bridge::g_dlss.mode.store(dlss_bridge::MODE_DLAA);
    g_synRelCalls = 0;
    rm_clear();
    dlss_bridge::hk_DlssUpdate(&obj, dims, 0);
    check(g_synRelCalls == 1 && obj.active.renderH == 1440 && rm_flag() == 0,
          "arg3=0 scale switch does not set rm resizeFlag (flag=%u)", rm_flag());

    // (d) overrideOn 1 -> 0 when renderH changes triggers resizeFlag == 1 and restores stock curRenderH
    obj.flags = 0x03;
    dlss_bridge::g_dlss.overrideOn.store(0);
    g_synRelCalls = 0;
    rm_clear();
    dlss_bridge::hk_DlssUpdate(&obj, dims, 1);
    check(g_synRelCalls == 1 && obj.active.preset == 3 && rm_flag() == 1 && rm_curH() == obj.active.renderH,
          "override OFF rolled back to stock Preset C + rm resize (curH=%u flag=%u)", rm_curH(), rm_flag());

    // (e) H-1 + D-5: hk_DlssCrtCb snapshots arg BEFORE o_DlssCrtCb frees/unmaps it, and triggers single-shot Auto fallback
    {
        auto freeing_cb = [](void* p) -> uint8_t {
            DWORD old = 0;
            VirtualProtect(p, 4096, PAGE_NOACCESS, &old);
            return 0;
        };
        void* pg = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        dlss_bridge::DlssObj failObj = {};
        failObj.flags = 0x01; // no 0x02 (creation failed)
        failObj.active.preset = 13;
        failObj.active.outW = 2560;
        failObj.active.outH = 1440;
        *(uint32_t*)((uint8_t*)pg + 0x00) = 1920;
        *(uint32_t*)((uint8_t*)pg + 0x04) = 1080;
        *(uint32_t*)((uint8_t*)pg + 0x08) = 2560;
        *(uint32_t*)((uint8_t*)pg + 0x0C) = 1440;
        *(uint32_t*)((uint8_t*)pg + 0x10) = 2;
        *(dlss_bridge::DlssObj**)((uint8_t*)pg + 0x20) = &failObj;
        dlss_bridge::o_DlssCrtCb = freeing_cb;
        dlss_bridge::g_dlss.overrideOn.store(1);
        dlss_bridge::g_dlss.preset.store(13);
        dlss_bridge::g_dlss.fallbackAutoPreset.store(false);
        const uint8_t cbRet = dlss_bridge::hk_DlssCrtCb(pg);
        const bool h1Ok = (cbRet == 0) && dlss_bridge::g_dlss.fallbackAutoPreset.load() &&
                          (failObj.active.outW == 0xFFFFFFFFu);
        failObj.flags = 0x03;
        g_synRelCalls = 0;
        dlss_bridge::hk_DlssUpdate(&failObj, dims, 1);
        const bool d5Ok = (failObj.active.preset == 0) && dlss_bridge::g_dlss.presetClamped.load();
        check(h1Ok && d5Ok, "H-1/D-5: hk_DlssCrtCb survives freed arg (PAGE_NOACCESS) and falls back once to Auto");
        dlss_bridge::o_DlssCrtCb = nullptr;
        dlss_bridge::g_dlss.overrideOn.store(0);
        dlss_bridge::g_dlss.fallbackAutoPreset.store(false);
        VirtualFree(pg, 0, MEM_RELEASE);
    }

    dlss_bridge::g_rmPtrGlobal = nullptr;
    dlss_bridge::g_rmMinHOff = 0;

    // 5) OptiScaler conflict detection (PE-verified, immune to ReShade / leftover OptiScaler.ini)
    printf("\n[OptiScaler conflict detector]\n");
    auto write_fake_pe64_dll = [](const wchar_t* path, const char* exportDllName) -> bool {
        uint8_t buf[0x400] = {};
        auto* dos = (IMAGE_DOS_HEADER*)buf;
        dos->e_magic = IMAGE_DOS_SIGNATURE;
        dos->e_lfanew = 0x80;
        auto* nt = (IMAGE_NT_HEADERS64*)(buf + dos->e_lfanew);
        nt->Signature = IMAGE_NT_SIGNATURE;
        nt->FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
        nt->FileHeader.NumberOfSections = 1;
        nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
        nt->OptionalHeader.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
        nt->OptionalHeader.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress = 0x1000;
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].Size = 0x80;
        auto* sec = (IMAGE_SECTION_HEADER*)(buf + dos->e_lfanew + 4 + sizeof(IMAGE_FILE_HEADER) + sizeof(IMAGE_OPTIONAL_HEADER64));
        memcpy(sec->Name, ".rdata", 6);
        sec->Misc.VirtualSize = 0x200;
        sec->VirtualAddress = 0x1000;
        sec->SizeOfRawData = 0x200;
        sec->PointerToRawData = 0x200;
        auto* exp = (IMAGE_EXPORT_DIRECTORY*)(buf + 0x200);
        exp->Name = 0x1040;
        const size_t nlen = strlen(exportDllName);
        if (nlen >= 64) return false;
        memcpy(buf + 0x240, exportDllName, nlen + 1);
        HANDLE hf = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hf == INVALID_HANDLE_VALUE) return false;
        DWORD wr = 0;
        const BOOL ok = WriteFile(hf, buf, sizeof(buf), &wr, nullptr) && wr == sizeof(buf);
        CloseHandle(hf);
        return ok != 0;
    };
    wchar_t tmp[MAX_PATH], fakeDir[MAX_PATH], fakeIni[MAX_PATH], fakeDxgi[MAX_PATH], fakeWinmm[MAX_PATH], reason[96];
    GetTempPathW(MAX_PATH, tmp);
    _snwprintf_s(fakeDir, _countof(fakeDir), _TRUNCATE, L"%sswiftcast_opti_test_%lu", tmp, GetCurrentProcessId());
    clean_dir_tree(fakeDir);
    ensure_dir_recursive(fakeDir);
    const bool negClean = !dlss_bridge::detect_optiscaler_in_dir(fakeDir, reason, _countof(reason));

    _snwprintf_s(fakeIni, _countof(fakeIni), _TRUNCATE, L"%s\\OptiScaler.ini", fakeDir);
    _snwprintf_s(fakeDxgi, _countof(fakeDxgi), _TRUNCATE, L"%s\\dxgi.dll", fakeDir);
    _snwprintf_s(fakeWinmm, _countof(fakeWinmm), _TRUNCATE, L"%s\\winmm.dll", fakeDir);
    HANDLE hIni = CreateFileW(fakeIni, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hIni != INVALID_HANDLE_VALUE) CloseHandle(hIni);
    const bool wroteReshade = write_fake_pe64_dll(fakeDxgi, "ReShade64.dll");
    const bool negReshade = wroteReshade && !dlss_bridge::detect_optiscaler_in_dir(fakeDir, reason, _countof(reason));

    const bool wrotePlainWinmm = write_fake_pe64_dll(fakeWinmm, "WINMM.dll");
    const bool negPlainWinmm = wrotePlainWinmm && !dlss_bridge::detect_optiscaler_in_dir(fakeDir, reason, _countof(reason));

    DeleteFileW(fakeIni);
    DeleteFileW(fakeWinmm);
    const bool wroteOptiDxgi = write_fake_pe64_dll(fakeDxgi, "OptiScaler.dll");
    const bool posOptiDxgi = wroteOptiDxgi && dlss_bridge::detect_optiscaler_in_dir(fakeDir, reason, _countof(reason));

    DeleteFileW(fakeDxgi);
    const bool wroteOptiWinmm = write_fake_pe64_dll(fakeWinmm, "OptiScaler.dll");
    const bool posOptiWinmm = wroteOptiWinmm && dlss_bridge::detect_optiscaler_in_dir(fakeDir, reason, _countof(reason));

    // M-2: winhttp.dll & version.dll candidates
    DeleteFileW(fakeWinmm);
    wchar_t fakeWinhttp[MAX_PATH], fakeVer[MAX_PATH];
    _snwprintf_s(fakeWinhttp, _countof(fakeWinhttp), _TRUNCATE, L"%s\\winhttp.dll", fakeDir);
    _snwprintf_s(fakeVer, _countof(fakeVer), _TRUNCATE, L"%s\\version.dll", fakeDir);
    const bool posOptiWinhttp = write_fake_pe64_dll(fakeWinhttp, "OptiScaler.dll") &&
                                dlss_bridge::detect_optiscaler_in_dir(fakeDir, reason, _countof(reason));
    DeleteFileW(fakeWinhttp);
    const bool negPlainVer = write_fake_pe64_dll(fakeVer, "Swiftcast.dll") &&
                             !dlss_bridge::detect_optiscaler_in_dir(fakeDir, reason, _countof(reason));
    const bool posOptiVer = write_fake_pe64_dll(fakeVer, "OptiScaler.dll") &&
                            dlss_bridge::detect_optiscaler_in_dir(fakeDir, reason, _countof(reason));
    clean_dir_tree(fakeDir);
    check(negClean && negReshade && negPlainWinmm && posOptiDxgi && posOptiWinmm &&
          posOptiWinhttp && negPlainVer && posOptiVer,
          "OptiScaler PE detector: clean=%d ini+ReShade=%d plainWinmm=%d optiDxgi=%d optiWinmm=%d winhttp=%d plainVer=%d optiVer=%d",
          negClean, negReshade, negPlainWinmm, posOptiDxgi, posOptiWinmm, posOptiWinhttp, negPlainVer, posOptiVer);

    // 6) Live D3D11 hardware tests (RCAS + real NGX DLSS; WARP fallback in --no-game mode)
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                   D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if ((FAILED(hr) || !dev || !ctx) && noGame) {
        printf("  (hardware D3D11 device unavailable hr=0x%08X; falling back to WARP)\n", (unsigned)hr);
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                               D3D11_SDK_VERSION, &dev, &fl, &ctx);
    }
    if (SUCCEEDED(hr) && dev && ctx) {
        test_live_rcas(dev, ctx);
        if (!noGame && hasOta) test_live_ngx(dev, ctx, otaPath, hasStock ? stockDll : nullptr);
        ctx->Release();
        dev->Release();
    } else {
        printf("  (D3D11 device unavailable hr=0x%08X; skipping live GPU tests)\n", (unsigned)hr);
    }

    printf("\ndlss self-test: %s (%d failed checks)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
