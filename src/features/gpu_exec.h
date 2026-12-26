// features/gpu_exec.h - Shared RenderThread_Frame + ExecuteCommands hook for:
//   * gpu_copy_dedup   (F_GPU_COPY):   Bit-exact dirty-resource elision of redundant full CopySubresourceRegion (op 0xB)
//   * gpu_shadow_cache (F_GPU_SHADOW): Bit-exact C3.0 -> C5.0 dynamic local-light shadow map cache (VIEW_32..63)
#pragma once

struct GpuCmdEntry {
    uint32_t key;
    uint32_t pad;
    const void* cmd;
};
static_assert(sizeof(GpuCmdEntry) == 16, "GpuCmdEntry must match ExecuteCommands 16-byte stride");

typedef int64_t(__fastcall* PFN_GpuRtFrame)(void* immCtx, const GpuCmdEntry* entries, uint32_t count);
typedef int64_t(__fastcall* PFN_GpuExecCmd)(void* immCtx, uint32_t viewId, int* cmdCounter, const GpuCmdEntry* entries, uint32_t count);

static PFN_GpuRtFrame o_GpuRtFrame = nullptr;
static PFN_GpuExecCmd o_GpuExecCmd = nullptr;
static void* volatile* g_gpuRtRelaySlot = nullptr;
static void* volatile* g_gpuExecRelaySlot = nullptr;
static uint8_t* g_gpuRtPatchAt = nullptr;
static uint8_t* g_gpuExecPatchAt = nullptr;
static void* g_gpuRtDetourPtr = nullptr;
static void* g_gpuExecDetourPtr = nullptr;
static bool g_gpuExecHooksInstalled = false;

static uint32_t g_gpuRtFrameRva = 0;
static uint32_t g_gpuExecCmdRva = 0;
static uint32_t g_gpuExecDevPtrRva = 0;
static uint8_t** g_gpuExecDevPtr = nullptr;

// Telemetry counters
static std::atomic<long long> g_gpuCopyCalls{0};
static std::atomic<long long> g_gpuCopyElided{0};
static std::atomic<long long> g_gpuShadowHits{0};
static std::atomic<long long> g_gpuShadowZeroCopy{0};
static std::atomic<long long> g_gpuShadowSrvSwaps{0};
static std::atomic<long long> g_gpuShadowRestores{0};
static std::atomic<long long> g_gpuShadowAllocs{0};
static std::atomic<long long> g_gpuShadowSkippedTiny{0};

#ifdef VERIFY_EQUIVALENCE
static FStats g_vGpuCopy;
static FStats g_vGpuShadow;
#endif

// Per-frame render-thread state (single render thread executes RenderThread_Frame & ExecuteCommands)
static constexpr uint32_t kGpuCopyCap = 64;
static constexpr uint32_t kGpuShadowSlots = 32; // VIEW_32..63
static constexpr uint32_t kGpuShadowPoolCap = 8;
static constexpr uint32_t kGpuShadowLazyMinDraws = 16;

struct GpuCopyEntry {
    ID3D11Resource* dstRes;
    uint32_t dstSub;
    ID3D11Resource* srcRes;
    uint32_t srcSub;
};

struct GpuShadowPoolTex {
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    DXGI_FORMAT srvFmt = DXGI_FORMAT_UNKNOWN;
    D3D11_SRV_DIMENSION srvDim = D3D11_SRV_DIMENSION_UNKNOWN;
    D3D11_TEXTURE2D_DESC desc = {};
    bool inUse = false;
};

struct GpuShadowSrvSwap {
    bool active = false;
    uint8_t* texWrap = nullptr;
    ID3D11Resource* dsvRes = nullptr;
    ID3D11ShaderResourceView* origSrv = nullptr;
    ID3D11ShaderResourceView* poolSrv = nullptr;
    ID3D11Texture2D* poolTex = nullptr;
    int slotIdx = -1;
};

struct GpuShadowSlot {
    bool valid = false;
    bool hasTexCopy = false;
    bool allowLazySave = false;
    int poolIdx = -1;
    ID3D11Resource* dsvRes = nullptr;
    const GpuCmdEntry* subEntries = nullptr;
    uint32_t subCount = 0;
    uint64_t vpHash = 0;
};

struct GpuRtShadowState {
    ID3D11Resource* rtv[5] = {};
    ID3D11Resource* dsv = nullptr;
    uint8_t* dsvTexWrap = nullptr;
    ID3D11Resource* stackRtv[5] = {};
    ID3D11Resource* stackDsv = nullptr;
    uint8_t* stackDsvTexWrap = nullptr;
    uint8_t stackDepth = 0;
    uint64_t vpHash = 0;
};

static GpuCopyEntry g_copyTab[kGpuCopyCap];
static uint32_t g_copyTabCount = 0;
static GpuShadowPoolTex g_shPool[kGpuShadowPoolCap];
static uint32_t g_shPoolCount = 0;
static GpuShadowSlot g_shSlots[kGpuShadowSlots];
static int g_shResidentSlot = -1;
static ID3D11Resource* g_shActiveDsv = nullptr;
static GpuShadowSrvSwap g_shSrvSwap;
static GpuRtShadowState g_rtShadow;

static std::atomic<uint8_t> g_gpuExecNeedReset{0};
static std::atomic<uint8_t> g_gpuExecNeedRelease{0};

#ifdef VERIFY_EQUIVALENCE
static ID3D11Texture2D* g_verifyStgA = nullptr;
static ID3D11Texture2D* g_verifyStgB = nullptr;
static D3D11_TEXTURE2D_DESC g_verifyStgDescA = {};
static D3D11_TEXTURE2D_DESC g_verifyStgDescB = {};
static ID3D11Texture2D* g_verifyShSnap = nullptr;
static D3D11_TEXTURE2D_DESC g_verifyShSnapDesc = {};
#endif

static inline void gpu_copy_invalidate_all() { g_copyTabCount = 0; }

static inline void gpu_copy_invalidate_res(ID3D11Resource* res)
{
    if (!res) return;
    uint32_t out = 0;
    for (uint32_t i = 0; i < g_copyTabCount; ++i) {
        if (g_copyTab[i].dstRes != res && g_copyTab[i].srcRes != res) {
            g_copyTab[out++] = g_copyTab[i];
        }
    }
    g_copyTabCount = out;
}

static inline bool gpu_copy_has(ID3D11Resource* dst, uint32_t dstSub, ID3D11Resource* src, uint32_t srcSub)
{
    for (uint32_t i = 0; i < g_copyTabCount; ++i) {
        if (g_copyTab[i].dstRes == dst && g_copyTab[i].dstSub == dstSub &&
            g_copyTab[i].srcRes == src && g_copyTab[i].srcSub == srcSub) {
            return true;
        }
    }
    return false;
}

static inline void gpu_copy_record(ID3D11Resource* dst, uint32_t dstSub, ID3D11Resource* src, uint32_t srcSub)
{
    if (g_copyTabCount < kGpuCopyCap) {
        g_copyTab[g_copyTabCount++] = {dst, dstSub, src, srcSub};
    } else {
        g_copyTab[0] = {dst, dstSub, src, srcSub};
    }
}

static inline void gpu_srv_cache_invalidate_wrap(uint8_t* immCtx, ID3D11DeviceContext* d3dCtx, const uint8_t* texWrap)
{
    if (!immCtx || !texWrap) return;
    const uint64_t key = (uint64_t)texWrap;
    ID3D11ShaderResourceView* nullSrv = nullptr;
    auto clear_stage = [&](size_t cacheOff, size_t maskOff, uint32_t maxSlots, int stageKind) {
        uint32_t clearedMask = 0;
        for (uint32_t s = 0; s < maxSlots; ++s) {
            uint64_t* entry = (uint64_t*)(immCtx + cacheOff + (size_t)s * 24u);
            if (entry[0] == key) {
                entry[0] = 0;
                clearedMask |= (1u << s);
                if (d3dCtx) {
                    if (stageKind == 0) d3dCtx->VSSetShaderResources((UINT)s, 1u, &nullSrv);
                    else if (stageKind == 1) d3dCtx->PSSetShaderResources((UINT)s, 1u, &nullSrv);
                    else d3dCtx->CSSetShaderResources((UINT)s, 1u, &nullSrv);
                }
            }
        }
        if (clearedMask) *(uint32_t*)(immCtx + maskOff) &= ~clearedMask;
    };
    clear_stage(808, 992, 8, 0);     // VS SRV cache
    clear_stage(1008, 1768, 32, 1);  // PS SRV cache
    clear_stage(5104, 6056, 32, 2);  // CS SRV cache
}

static void gpu_shadow_ensure_saved(ID3D11DeviceContext* d3dCtx,
                                    void* immCtx, uint32_t viewId, int* cmdCounter,
                                    const GpuCmdEntry* entries, uint32_t& batchStart, uint32_t flushEnd);

static inline void gpu_shadow_end_srv_swap(ID3D11DeviceContext* d3dCtx, uint8_t* immCtx,
                                           void* immCtxPtr, uint32_t viewId, int* cmdCounter,
                                           const GpuCmdEntry* entries, uint32_t& batchStart, uint32_t flushEnd,
                                           bool needCopyBack)
{
    if (!g_shSrvSwap.active) return;
    if (flushEnd > batchStart && o_GpuExecCmd) {
        o_GpuExecCmd(immCtxPtr, viewId, cmdCounter, entries + batchStart, flushEnd - batchStart);
        batchStart = flushEnd;
    }
    if (g_shSrvSwap.texWrap) {
        *(ID3D11ShaderResourceView**)(g_shSrvSwap.texWrap + 0x70) = g_shSrvSwap.origSrv;
        if (immCtx) gpu_srv_cache_invalidate_wrap(immCtx, d3dCtx, g_shSrvSwap.texWrap);
    }
    if (needCopyBack && d3dCtx && g_shSrvSwap.dsvRes && g_shSrvSwap.poolTex) {
        if (g_shResidentSlot >= 0 && g_shActiveDsv == g_shSrvSwap.dsvRes) {
            gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, flushEnd);
        }
        d3dCtx->CopyResource(g_shSrvSwap.dsvRes, g_shSrvSwap.poolTex);
        if (g_copyTabCount) gpu_copy_invalidate_res(g_shSrvSwap.dsvRes);
        g_shResidentSlot = g_shSrvSwap.slotIdx;
        g_shActiveDsv = g_shSrvSwap.dsvRes;
        nt_add(g_gpuShadowRestores, 1);
    }
    g_shSrvSwap = {};
}

static inline ID3D11ShaderResourceView* gpu_shadow_ensure_pool_srv(ID3D11DeviceContext* d3dCtx,
                                                                   GpuShadowPoolTex& pt,
                                                                   ID3D11ShaderResourceView* origSrv)
{
    if (!d3dCtx || !pt.tex || !origSrv) return nullptr;
    if ((pt.desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) == 0) return nullptr;
    D3D11_SHADER_RESOURCE_VIEW_DESC desc = {};
    origSrv->GetDesc(&desc);
    if (pt.srv && pt.srvFmt == desc.Format && pt.srvDim == desc.ViewDimension) return pt.srv;
    if (pt.srv) { pt.srv->Release(); pt.srv = nullptr; }
    ID3D11Device* dev = nullptr;
    d3dCtx->GetDevice(&dev);
    if (!dev) return nullptr;
    ID3D11ShaderResourceView* created = nullptr;
    const HRESULT hr = dev->CreateShaderResourceView(pt.tex, &desc, &created);
    dev->Release();
    if (FAILED(hr) || !created) return nullptr;
    pt.srv = created;
    pt.srvFmt = desc.Format;
    pt.srvDim = desc.ViewDimension;
    return pt.srv;
}

static inline void gpu_release_shadow_textures()
{
    if (g_shSrvSwap.active && g_shSrvSwap.texWrap) {
        *(ID3D11ShaderResourceView**)(g_shSrvSwap.texWrap + 0x70) = g_shSrvSwap.origSrv;
    }
    g_shSrvSwap = {};
    for (uint32_t i = 0; i < g_shPoolCount; ++i) {
        if (g_shPool[i].srv) {
            g_shPool[i].srv->Release();
            g_shPool[i].srv = nullptr;
        }
        g_shPool[i].srvFmt = DXGI_FORMAT_UNKNOWN;
        g_shPool[i].srvDim = D3D11_SRV_DIMENSION_UNKNOWN;
        if (g_shPool[i].tex) {
            g_shPool[i].tex->Release();
            g_shPool[i].tex = nullptr;
        }
        g_shPool[i].desc = {};
        g_shPool[i].inUse = false;
    }
    g_shPoolCount = 0;
    for (uint32_t i = 0; i < kGpuShadowSlots; ++i) {
        g_shSlots[i].hasTexCopy = false;
        g_shSlots[i].allowLazySave = false;
        g_shSlots[i].poolIdx = -1;
        g_shSlots[i].valid = false;
        g_shSlots[i].dsvRes = nullptr;
        g_shSlots[i].subEntries = nullptr;
        g_shSlots[i].subCount = 0;
        g_shSlots[i].vpHash = 0;
    }
    g_shResidentSlot = -1;
    g_shActiveDsv = nullptr;
#ifdef VERIFY_EQUIVALENCE
    if (g_verifyStgA) { g_verifyStgA->Release(); g_verifyStgA = nullptr; }
    if (g_verifyStgB) { g_verifyStgB->Release(); g_verifyStgB = nullptr; }
    if (g_verifyShSnap) { g_verifyShSnap->Release(); g_verifyShSnap = nullptr; }
    g_verifyStgDescA = {};
    g_verifyStgDescB = {};
    g_verifyShSnapDesc = {};
#endif
}

static inline void gpu_exec_reset_frame()
{
    if (g_shSrvSwap.active && g_shSrvSwap.texWrap) {
        *(ID3D11ShaderResourceView**)(g_shSrvSwap.texWrap + 0x70) = g_shSrvSwap.origSrv;
    }
    g_shSrvSwap = {};
    g_copyTabCount = 0;
    g_shResidentSlot = -1;
    g_shActiveDsv = nullptr;
    for (uint32_t i = 0; i < g_shPoolCount; ++i) {
        g_shPool[i].inUse = false;
    }
    for (uint32_t i = 0; i < kGpuShadowSlots; ++i) {
        g_shSlots[i].valid = false;
        g_shSlots[i].hasTexCopy = false;
        g_shSlots[i].allowLazySave = false;
        g_shSlots[i].poolIdx = -1;
        g_shSlots[i].dsvRes = nullptr;
        g_shSlots[i].subEntries = nullptr;
        g_shSlots[i].subCount = 0;
        g_shSlots[i].vpHash = 0;
    }
    g_rtShadow = {};
}

static void gpu_exec_shutdown()
{
    gpu_exec_reset_frame();
    gpu_release_shadow_textures();
}

static inline ID3D11Resource* gpu_tex_d3d_res(const void* texWrap)
{
    if (!texWrap) return nullptr;
    return *(ID3D11Resource* const*)((const uint8_t*)texWrap + 104);
}

static inline uint64_t gpu_hash_bytes(const void* data, size_t len, uint64_t seed = 14695981039346656037ull)
{
    const uint8_t* p = (const uint8_t*)data;
    uint64_t h = seed;
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

static inline uint64_t gpu_vp_hash_from_rt(const uint8_t* cmd)
{
    const uint8_t* rtv0 = *(const uint8_t* const*)(cmd + 8);
    const uint16_t mip = *(const uint16_t*)(cmd + 56);
    uint32_t dims[2] = {0, 0};
    if (rtv0) {
        dims[0] = *(const uint32_t*)(rtv0 + 72) >> mip;
        dims[1] = *(const uint32_t*)(rtv0 + 76) >> mip;
    }
    return gpu_hash_bytes(dims, sizeof(dims), 0xCBF29CE484222325ull);
}

static inline uint64_t gpu_vp_hash_from_vp(const uint8_t* cmd)
{
    return gpu_hash_bytes(cmd + 4, 24, 0x9E3779B97F4A7C15ull);
}

static inline void gpu_sync_rt_shadow(const uint8_t* immCtx)
{
    for (int i = 0; i < 5; ++i) {
        const void* tw = *(const void* const*)(immCtx + 40 + (size_t)i * 8u);
        g_rtShadow.rtv[i] = gpu_tex_d3d_res(tw);
    }
    uint8_t* dw = *(uint8_t* const*)(immCtx + 80);
    g_rtShadow.dsvTexWrap = dw;
    g_rtShadow.dsv = gpu_tex_d3d_res(dw);
    g_rtShadow.stackDepth = *(const uint8_t*)(immCtx + 6065);
    if (g_rtShadow.stackDepth > 0) {
        for (int i = 0; i < 5; ++i) {
            const void* tw = *(const void* const*)(immCtx + 88 + (size_t)i * 8u);
            g_rtShadow.stackRtv[i] = gpu_tex_d3d_res(tw);
        }
        uint8_t* sdw = *(uint8_t* const*)(immCtx + 128);
        g_rtShadow.stackDsvTexWrap = sdw;
        g_rtShadow.stackDsv = gpu_tex_d3d_res(sdw);
    }
}

static inline bool gpu_desc_matches(const D3D11_TEXTURE2D_DESC& a, const D3D11_TEXTURE2D_DESC& b)
{
    return a.Width == b.Width && a.Height == b.Height && a.MipLevels == b.MipLevels &&
           a.ArraySize == b.ArraySize && a.Format == b.Format &&
           a.SampleDesc.Count == b.SampleDesc.Count && a.SampleDesc.Quality == b.SampleDesc.Quality;
}

static bool gpu_ensure_cache_tex(ID3D11DeviceContext* d3dCtx, ID3D11Texture2D* srcTex,
                                 ID3D11Texture2D** slotTex, D3D11_TEXTURE2D_DESC* slotDesc,
                                 bool staging)
{
    D3D11_TEXTURE2D_DESC d = {};
    srcTex->GetDesc(&d);
    if (d.SampleDesc.Count != 1) return false;
    if (*slotTex && gpu_desc_matches(*slotDesc, d)) return true;
    if (*slotTex) { (*slotTex)->Release(); *slotTex = nullptr; }

    ID3D11Device* dev = nullptr;
    d3dCtx->GetDevice(&dev);
    if (!dev) return false;
    D3D11_TEXTURE2D_DESC nd = d;
    if (staging) {
        nd.Usage = D3D11_USAGE_STAGING;
        nd.BindFlags = 0;
        nd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        nd.MiscFlags = 0;
    } else {
        nd.Usage = D3D11_USAGE_DEFAULT;
        nd.BindFlags = 0;
        nd.CPUAccessFlags = 0;
        nd.MiscFlags = 0;
    }
    ID3D11Texture2D* created = nullptr;
    const HRESULT hr = dev->CreateTexture2D(&nd, nullptr, &created);
    dev->Release();
    if (FAILED(hr) || !created) return false;
    *slotTex = created;
    *slotDesc = d;
    return true;
}

static int gpu_shadow_pool_acquire(ID3D11DeviceContext* d3dCtx, ID3D11Texture2D* srcTex)
{
    D3D11_TEXTURE2D_DESC d = {};
    srcTex->GetDesc(&d);
    if (d.SampleDesc.Count != 1) return -1;
    for (uint32_t i = 0; i < g_shPoolCount; ++i) {
        if (!g_shPool[i].inUse && g_shPool[i].tex && gpu_desc_matches(g_shPool[i].desc, d)) {
            g_shPool[i].inUse = true;
            return (int)i;
        }
    }
    int slot = -1;
    if (g_shPoolCount < kGpuShadowPoolCap) {
        slot = (int)g_shPoolCount;
    } else {
        for (uint32_t i = 0; i < g_shPoolCount; ++i) {
            if (!g_shPool[i].inUse) { slot = (int)i; break; }
        }
        if (slot < 0) return -1;
    }
    ID3D11Device* dev = nullptr;
    d3dCtx->GetDevice(&dev);
    if (!dev) return -1;
    D3D11_TEXTURE2D_DESC nd = d;
    nd.Usage = D3D11_USAGE_DEFAULT;
    nd.BindFlags = d.BindFlags & (D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE);
    nd.CPUAccessFlags = 0;
    nd.MiscFlags = 0;
    ID3D11Texture2D* created = nullptr;
    HRESULT hr = dev->CreateTexture2D(&nd, nullptr, &created);
    if ((FAILED(hr) || !created) && nd.BindFlags != 0) {
        nd.BindFlags = 0;
        hr = dev->CreateTexture2D(&nd, nullptr, &created);
    }
    dev->Release();
    if (FAILED(hr) || !created) return -1;
    if (slot == (int)g_shPoolCount) {
        ++g_shPoolCount;
    } else {
        if (g_shPool[slot].srv) {
            g_shPool[slot].srv->Release();
            g_shPool[slot].srv = nullptr;
        }
        g_shPool[slot].srvFmt = DXGI_FORMAT_UNKNOWN;
        g_shPool[slot].srvDim = D3D11_SRV_DIMENSION_UNKNOWN;
        if (g_shPool[slot].tex) {
            g_shPool[slot].tex->Release();
        }
    }
    g_shPool[slot].tex = created;
    g_shPool[slot].desc = d;
    g_shPool[slot].inUse = true;
    nt_add(g_gpuShadowAllocs, 1);
    return slot;
}

// Counts raster draws (op 5..7) up to limit and verifies the sub-view contains no non-raster/state/copy/subview ops.
static inline uint32_t gpu_analyze_shadow_subview(const GpuCmdEntry* subEntries, uint32_t subCount,
                                                  uint32_t limit, bool* outSafe)
{
    if (!subEntries || subCount == 0) {
        if (outSafe) *outSafe = true;
        return 0u;
    }
    bool safe = true;
    uint32_t n = 0;
    for (uint32_t i = 0; i < subCount; ++i) {
        const uint8_t* cmd = (const uint8_t*)subEntries[i].cmd;
        if (!cmd) continue;
        const uint32_t op = *(const uint32_t*)cmd;
        if (op >= 5u && op <= 7u) {
            if (n < limit) ++n;
        } else if (op == 0u || op == 4u || (op >= 8u && op <= 9u) ||
                   (op >= 0xBu && op <= 0xEu) || op == 0x13u || op == 0x14u || op == 0x15u) {
            safe = false;
        }
    }
    if (outSafe) *outSafe = safe;
    return n;
}

// Bit 0: sub-view may mutate GPU texture contents.
// Bit 1: sub-view may alter bound RTV/DSV state.
static inline uint32_t gpu_scan_subview_effects(const GpuCmdEntry* subEntries, uint32_t subCount)
{
    if (!subEntries || subCount == 0) return 0u;
    uint32_t flags = 0u;
    for (uint32_t i = 0; i < subCount; ++i) {
        const uint8_t* cmd = (const uint8_t*)subEntries[i].cmd;
        if (!cmd) continue;
        const uint32_t op = *(const uint32_t*)cmd;
        if (op == 4u || (op >= 5u && op <= 9u) || (op >= 0xBu && op <= 0xEu) || op == 0x13u)
            return 3u;
        if (op == 0u || op == 0x14u || op == 0x15u)
            flags |= 2u;
    }
    return flags;
}

static void gpu_shadow_ensure_saved(ID3D11DeviceContext* d3dCtx,
                                    void* immCtx, uint32_t viewId, int* cmdCounter,
                                    const GpuCmdEntry* entries, uint32_t& batchStart, uint32_t flushEnd)
{
    if (g_shResidentSlot < 0 || !g_shActiveDsv) return;
    GpuShadowSlot& s = g_shSlots[g_shResidentSlot];
    if (s.hasTexCopy || !s.valid) {
        if (s.hasTexCopy) { g_shResidentSlot = -1; g_shActiveDsv = nullptr; }
        return;
    }
    if (!s.allowLazySave) {
        s.valid = false;
        g_shResidentSlot = -1;
        g_shActiveDsv = nullptr;
        return;
    }
    if (flushEnd > batchStart) {
        o_GpuExecCmd(immCtx, viewId, cmdCounter, entries + batchStart, flushEnd - batchStart);
        batchStart = flushEnd;
    }
    ID3D11Texture2D* srcTex = nullptr;
    if (SUCCEEDED(g_shActiveDsv->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&srcTex)) && srcTex) {
        const int pi = gpu_shadow_pool_acquire(d3dCtx, srcTex);
        if (pi >= 0) {
            d3dCtx->CopyResource(g_shPool[pi].tex, srcTex);
            s.poolIdx = pi;
            s.hasTexCopy = true;
        } else {
            s.valid = false;
        }
        srcTex->Release();
    } else {
        s.valid = false;
    }
    g_shResidentSlot = -1;
    g_shActiveDsv = nullptr;
}

#ifdef VERIFY_EQUIVALENCE
static UINT gpu_bytes_per_pixel_row(DXGI_FORMAT fmt, UINT width)
{
    switch (fmt) {
    case DXGI_FORMAT_R32G32B32A32_TYPELESS:
    case DXGI_FORMAT_R32G32B32A32_FLOAT:
    case DXGI_FORMAT_R32G32B32A32_UINT:
    case DXGI_FORMAT_R32G32B32A32_SINT:
        return width * 16u;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS:
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R16G16B16A16_UNORM:
    case DXGI_FORMAT_R16G16B16A16_UINT:
    case DXGI_FORMAT_R16G16B16A16_SNORM:
    case DXGI_FORMAT_R16G16B16A16_SINT:
    case DXGI_FORMAT_R32G32_TYPELESS:
    case DXGI_FORMAT_R32G32_FLOAT:
    case DXGI_FORMAT_R32G32_UINT:
    case DXGI_FORMAT_R32G32_SINT:
        return width * 8u;
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_R8G8B8A8_UINT:
    case DXGI_FORMAT_R8G8B8A8_SNORM:
    case DXGI_FORMAT_R8G8B8A8_SINT:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_R10G10B10A2_TYPELESS:
    case DXGI_FORMAT_R10G10B10A2_UNORM:
    case DXGI_FORMAT_R10G10B10A2_UINT:
    case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R16G16_TYPELESS:
    case DXGI_FORMAT_R16G16_FLOAT:
    case DXGI_FORMAT_R16G16_UNORM:
    case DXGI_FORMAT_R24G8_TYPELESS:
    case DXGI_FORMAT_D24_UNORM_S8_UINT:
    case DXGI_FORMAT_R32_TYPELESS:
    case DXGI_FORMAT_D32_FLOAT:
    case DXGI_FORMAT_R32_FLOAT:
    case DXGI_FORMAT_R32_UINT:
        return width * 4u;
    case DXGI_FORMAT_R16_TYPELESS:
    case DXGI_FORMAT_R16_FLOAT:
    case DXGI_FORMAT_D16_UNORM:
    case DXGI_FORMAT_R16_UNORM:
    case DXGI_FORMAT_R8G8_TYPELESS:
    case DXGI_FORMAT_R8G8_UNORM:
        return width * 2u;
    case DXGI_FORMAT_R8_TYPELESS:
    case DXGI_FORMAT_R8_UNORM:
        return width;
    default:
        return 0u; // unsupported/compressed format -> compare via unverified fallback
    }
}

// Returns: 1 = bit-exact equal, 0 = mismatch, -1 = unverified (unsupported format / MSAA / map fail)
static int gpu_verify_tex_equal(ID3D11DeviceContext* d3dCtx,
                                ID3D11Resource* resA, UINT subA,
                                ID3D11Resource* resB, UINT subB,
                                bool corrupt)
{
    if (!d3dCtx || !resA || !resB) return -1;
    ID3D11Texture2D* tA = nullptr;
    ID3D11Texture2D* tB = nullptr;
    if (FAILED(resA->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tA)) || !tA) return -1;
    if (FAILED(resB->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tB)) || !tB) { tA->Release(); return -1; }
    D3D11_TEXTURE2D_DESC dA = {}, dB = {};
    tA->GetDesc(&dA);
    tB->GetDesc(&dB);
    int res = -1;
    if (gpu_desc_matches(dA, dB) && dA.SampleDesc.Count == 1 &&
        gpu_ensure_cache_tex(d3dCtx, tA, &g_verifyStgA, &g_verifyStgDescA, true) &&
        gpu_ensure_cache_tex(d3dCtx, tB, &g_verifyStgB, &g_verifyStgDescB, true)) {
        const UINT mip = subA % dA.MipLevels;
        const UINT mw = (dA.Width >> mip) ? (dA.Width >> mip) : 1u;
        const UINT mh = (dA.Height >> mip) ? (dA.Height >> mip) : 1u;
        const UINT rowBytes = gpu_bytes_per_pixel_row(dA.Format, mw);
        if (rowBytes > 0) {
            d3dCtx->CopySubresourceRegion(g_verifyStgA, subA, 0, 0, 0, tA, subA, nullptr);
            d3dCtx->CopySubresourceRegion(g_verifyStgB, subB, 0, 0, 0, tB, subB, nullptr);
            D3D11_MAPPED_SUBRESOURCE mA = {}, mB = {};
            if (SUCCEEDED(d3dCtx->Map(g_verifyStgA, subA, D3D11_MAP_READ, 0, &mA))) {
                if (SUCCEEDED(d3dCtx->Map(g_verifyStgB, subB, D3D11_MAP_READ, 0, &mB))) {
                    res = corrupt ? 0 : 1;
                    const UINT cmpBytes = (rowBytes <= mA.RowPitch && rowBytes <= mB.RowPitch) ? rowBytes : (mA.RowPitch < mB.RowPitch ? mA.RowPitch : mB.RowPitch);
                    for (UINT y = 0; y < mh && res == 1; ++y) {
                        const uint8_t* pA = (const uint8_t*)mA.pData + (size_t)y * mA.RowPitch;
                        const uint8_t* pB = (const uint8_t*)mB.pData + (size_t)y * mB.RowPitch;
                        if (memcmp(pA, pB, cmpBytes) != 0) res = 0;
                    }
                    d3dCtx->Unmap(g_verifyStgB, subB);
                }
                d3dCtx->Unmap(g_verifyStgA, subA);
            }
        }
    }
    tB->Release();
    tA->Release();
    return res;
}
#endif

static inline bool gpu_is_depth_clear_1(const uint8_t* cmd)
{
    if (*(const uint32_t*)(cmd + 0) != 4u) return false;
    const uint32_t flags = *(const uint32_t*)(cmd + 4);
    const float depth = *(const float*)(cmd + 24);
    const uint8_t stMask = *(const uint8_t*)(cmd + 29);
    const uint64_t rectPtr = *(const uint64_t*)(cmd + 32);
    return flags == 2u && depth == 1.0f && stMask == 0xFFu && rectPtr == 0;
}

static inline bool gpu_is_fast_full_copy(const uint8_t* cmd, ID3D11Resource** outDst, uint32_t* outDstSub,
                                         ID3D11Resource** outSrc, uint32_t* outSrcSub)
{
    const uint8_t* dstTex = *(const uint8_t* const*)(cmd + 8);
    const uint8_t* srcTex = *(const uint8_t* const*)(cmd + 32);
    if (!dstTex || !srcTex) return false;
    if ((*(const uint32_t*)(dstTex + 92) & 0x200000u) != 0) return false;
    if (*(const uint32_t*)(dstTex + 88) != *(const uint32_t*)(srcTex + 88)) return false;
    if (*(const int32_t*)(cmd + 16) < 0) return false;
    if (*(const uint64_t*)(cmd + 72) != 0) return false;
    if (*(const uint64_t*)(cmd + 48) != 0) return false;
    if (*(const uint32_t*)(cmd + 20) != 0 || *(const uint32_t*)(cmd + 24) != 0) return false;
    ID3D11Resource* d = gpu_tex_d3d_res(dstTex);
    ID3D11Resource* s = gpu_tex_d3d_res(srcTex);
    if (!d || !s || d == s) return false;
    *outDst = d;
    *outDstSub = *(const uint32_t*)(cmd + 16) & 0x7FFFFFFFu;
    *outSrc = s;
    *outSrcSub = *(const uint32_t*)(cmd + 40);
    return true;
}

static void gpu_exec_sync_relays();

static int64_t __fastcall hk_GpuRtFrame(void* immCtx, const GpuCmdEntry* entries, uint32_t count)
{
    const bool didRel = g_gpuExecNeedRelease.exchange(0, std::memory_order_acq_rel) != 0;
    const bool didRst = g_gpuExecNeedReset.exchange(0, std::memory_order_acq_rel) != 0;
    if (didRel) {
        gpu_exec_shutdown();
    } else {
        gpu_exec_reset_frame();
    }
    if (didRel || didRst) {
        gpu_exec_sync_relays();
    }
    const bool anyOn = (g_feat[F_GPU_COPY].on.load(std::memory_order_relaxed) != 0) ||
                       (g_feat[F_GPU_SHADOW].on.load(std::memory_order_relaxed) != 0);
    if (!anyOn) {
        return o_GpuRtFrame(immCtx, entries, count);
    }
    const int64_t ret = o_GpuRtFrame(immCtx, entries, count);
    gpu_copy_invalidate_all();
    return ret;
}

static int64_t __fastcall hk_GpuExecCmd(void* immCtxPtr, uint32_t viewId, int* cmdCounter,
                                        const GpuCmdEntry* entries, uint32_t count)
{
    const bool copyOn = g_feat[F_GPU_COPY].on.load(std::memory_order_relaxed) != 0;
    const bool shOn = g_feat[F_GPU_SHADOW].on.load(std::memory_order_relaxed) != 0;
    if (viewId != 30u || (!copyOn && !shOn) || !immCtxPtr || !entries || count == 0 || !g_gpuExecDevPtr || !*g_gpuExecDevPtr) {
        return o_GpuExecCmd(immCtxPtr, viewId, cmdCounter, entries, count);
    }
    uint8_t* dev = *g_gpuExecDevPtr;
    if (*(const uint32_t*)(dev + 0x80) != 0) {
        return o_GpuExecCmd(immCtxPtr, viewId, cmdCounter, entries, count);
    }

    uint8_t* immCtx = (uint8_t*)immCtxPtr;
    ID3D11DeviceContext* d3dCtx = *(ID3D11DeviceContext**)(immCtx + 6072);
    if (!d3dCtx) {
        return o_GpuExecCmd(immCtxPtr, viewId, cmdCounter, entries, count);
    }

    gpu_sync_rt_shadow(immCtx);
    uint32_t batchStart = 0;

    auto flush_before = [&](uint32_t idx) {
        if (idx > batchStart) {
            o_GpuExecCmd(immCtxPtr, viewId, cmdCounter, entries + batchStart, idx - batchStart);
            batchStart = idx;
        }
    };

    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* cmd = (const uint8_t*)entries[i].cmd;
        if (!cmd) continue;
        const uint32_t op = *(const uint32_t*)cmd;

        switch (op) {
        case 0: { // CommandSetRenderTarget
            const uint16_t rtvMip = *(const uint16_t*)(cmd + 56);
            const uint8_t* rtv0 = *(const uint8_t* const*)(cmd + 8);
            for (int r = 0; r < 5; ++r)
                g_rtShadow.rtv[r] = gpu_tex_d3d_res(*(const void* const*)(cmd + 8 + (size_t)r * 8u));
            uint8_t* dw = *(uint8_t* const*)(cmd + 48);
            g_rtShadow.dsvTexWrap = dw;
            g_rtShadow.dsv = gpu_tex_d3d_res(dw);
            if (rtv0) {
                uint32_t dims[2] = {*(const uint32_t*)(rtv0 + 72) >> rtvMip, *(const uint32_t*)(rtv0 + 76) >> rtvMip};
                g_rtShadow.vpHash = gpu_hash_bytes(dims, sizeof(dims), 0xCBF29CE484222325ull);
            } else {
                g_rtShadow.vpHash = 0;
            }
            break;
        }
        case 1: { // CommandSetViewport
            g_rtShadow.vpHash = gpu_vp_hash_from_vp(cmd);
            break;
        }
        case 2: { // CommandSetViewports (multi-viewport state, 0x7C bytes at +4..+0x7F)
            g_rtShadow.vpHash = gpu_hash_bytes(cmd + 4, 0x7Cu, 0xD6E8FEB86659FD93ull);
            break;
        }
        case 4: { // CommandClear
            const uint32_t flags = *(const uint32_t*)(cmd + 4);
            // Shadow cache hit lookahead (only in main view 30 with single depth-only clear 1.0f)
            if (shOn && viewId == 30u && g_rtShadow.dsv &&
                !g_rtShadow.rtv[1] && !g_rtShadow.rtv[2] && !g_rtShadow.rtv[3] && !g_rtShadow.rtv[4] &&
                gpu_is_depth_clear_1(cmd)) {
                int idxVp = -1;
                int idxSub = -1;
                uint64_t expectVpHash = g_rtShadow.vpHash;
                for (uint32_t j = i + 1; j < count && j <= i + 2; ++j) {
                    const uint8_t* nxt = (const uint8_t*)entries[j].cmd;
                    if (!nxt) continue;
                    const uint32_t nop = *(const uint32_t*)nxt;
                    if ((nop == 1u || nop == 2u) && idxVp < 0) {
                        idxVp = (int)j;
                        expectVpHash = (nop == 1u)
                            ? gpu_vp_hash_from_vp(nxt)
                            : gpu_hash_bytes(nxt + 4, 0x7Cu, 0xD6E8FEB86659FD93ull);
                    } else if (nop == 0x13u) {
                        idxSub = (int)j;
                        break;
                    } else {
                        break;
                    }
                }
                if (idxSub >= 0) {
                    const uint8_t* subCmd = (const uint8_t*)entries[idxSub].cmd;
                    const uint32_t subViewId = *(const uint32_t*)(subCmd + 4);
                    if (subViewId >= 32u && subViewId < 64u) {
                        const uint32_t slotIdx = subViewId - 32u;
                        const uint32_t frameIdx = *(const uint32_t*)(dev + 0x900);
                        const uint64_t flat = (uint64_t)subViewId + 87ull * frameIdx;
                        const GpuCmdEntry* curSubEntries = *(const GpuCmdEntry* const*)(dev + 0xD8 + 8ull * flat);
                        const uint32_t curSubCount = *(const uint32_t*)(dev + 0x648 + 4ull * flat);
                        GpuShadowSlot& sl = g_shSlots[slotIdx];
                        const bool isRes = (g_shResidentSlot == (int)slotIdx);
                        ID3D11Texture2D* poolTex = (sl.hasTexCopy && sl.poolIdx >= 0 && (uint32_t)sl.poolIdx < g_shPoolCount)
                            ? g_shPool[sl.poolIdx].tex : nullptr;
                        const bool hasBuf = isRes || (poolTex != nullptr);
                        if (sl.valid && hasBuf && sl.dsvRes == g_rtShadow.dsv &&
                            sl.subEntries == curSubEntries && sl.subCount == curSubCount &&
                            sl.vpHash == expectVpHash) {
                            feat_seen(F_GPU_SHADOW);
                            nt_add(g_gpuShadowHits, 1);
                            flush_before(i);
#ifdef VERIFY_EQUIVALENCE
                            if (!isRes && g_shResidentSlot >= 0 && g_rtShadow.dsv == g_shActiveDsv) {
                                gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                            }
                            const long long vIdx = g_vGpuShadow.calls.fetch_add(1, std::memory_order_relaxed);
                            const bool doVer = fin_verify(g_vGpuShadow, vIdx);
                            ID3D11Resource* snapRes = nullptr;
                            if (doVer) {
                                ID3D11Resource* cachedRes = isRes ? g_rtShadow.dsv : (ID3D11Resource*)poolTex;
                                ID3D11Texture2D* cTex = nullptr;
                                if (cachedRes && SUCCEEDED(cachedRes->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&cTex)) && cTex) {
                                    if (gpu_ensure_cache_tex(d3dCtx, cTex, &g_verifyShSnap, &g_verifyShSnapDesc, false)) {
                                        d3dCtx->CopyResource(g_verifyShSnap, cTex);
                                        snapRes = g_verifyShSnap;
                                    }
                                    cTex->Release();
                                }
                            }
                            g_shResidentSlot = -1;
                            g_shActiveDsv = nullptr;
                            // Run original clear + optional vp + subview so game gets fresh depth
                            o_GpuExecCmd(immCtxPtr, viewId, cmdCounter, entries + i, (uint32_t)(idxSub - i + 1));
                            if (doVer) {
                                const bool corruptSh =
#ifdef SWIFTCAST_SELFTEST
                                    (g_finTestCorrupt & 2097152u) != 0;
#else
                                    false;
#endif
                                const int eq = snapRes ? gpu_verify_tex_equal(
                                    d3dCtx, snapRes, 0, g_rtShadow.dsv, 0, corruptSh) : -1;
                                if (eq < 0) {
                                    g_vGpuShadow.unverified.fetch_add(1, std::memory_order_relaxed);
                                } else {
                                    g_vGpuShadow.verified.fetch_add(1, std::memory_order_relaxed);
                                    if (eq == 0) {
                                        if (fin_fail(g_vGpuShadow))
                                            logf("VERIFY MISMATCH gpu_shadow_cache: subView=%u resident=%d depth differs",
                                                 subViewId, isRes ? 1 : 0);
                                    } else {
                                        g_vGpuShadow.ok.fetch_add(1, std::memory_order_relaxed);
                                    }
                                }
                            }
                            if (g_copyTabCount) gpu_copy_invalidate_res(g_rtShadow.dsv);
                            gpu_sync_rt_shadow(immCtx);
                            g_rtShadow.vpHash = expectVpHash;
                            g_shResidentSlot = (int)slotIdx;
                            g_shActiveDsv = g_rtShadow.dsv;
                            sl.hasTexCopy = false;
                            if (sl.poolIdx >= 0 && (uint32_t)sl.poolIdx < g_shPoolCount) {
                                g_shPool[sl.poolIdx].inUse = false;
                                sl.poolIdx = -1;
                            }
                            i = (uint32_t)idxSub;
                            batchStart = (uint32_t)idxSub + 1u;
                            continue;
#else
                            if (idxVp >= 0) {
                                o_GpuExecCmd(immCtxPtr, viewId, cmdCounter, entries + idxVp, 1);
                            }
                            g_rtShadow.vpHash = expectVpHash;
                            if (!isRes) {
                                // G-P4: prefer zero-copy SRV-swap on texWrap+0x70 when DSV already exposes a compatible SRV.
                                bool swapped = false;
                                if (g_shSrvSwap.active) {
                                    gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter,
                                                            entries, batchStart, i, false);
                                }
                                uint8_t* dsvWrap = g_rtShadow.dsvTexWrap;
                                ID3D11ShaderResourceView* origSrv = dsvWrap
                                    ? *(ID3D11ShaderResourceView**)(dsvWrap + 0x70) : nullptr;
                                ID3D11ShaderResourceView* poolSrv = (dsvWrap && origSrv && sl.poolIdx >= 0)
                                    ? gpu_shadow_ensure_pool_srv(d3dCtx, g_shPool[sl.poolIdx], origSrv) : nullptr;
                                if (poolSrv) {
                                    *(ID3D11ShaderResourceView**)(dsvWrap + 0x70) = poolSrv;
                                    gpu_srv_cache_invalidate_wrap(immCtx, d3dCtx, dsvWrap);
                                    g_shSrvSwap = {true, dsvWrap, g_rtShadow.dsv, origSrv, poolSrv, poolTex, (int)slotIdx};
                                    nt_add(g_gpuShadowSrvSwaps, 1);
                                    nt_add(g_gpuShadowZeroCopy, 1);
                                    swapped = true;
                                }
                                if (!swapped) {
                                    if (g_shResidentSlot >= 0 && g_rtShadow.dsv == g_shActiveDsv) {
                                        gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                                    }
                                    d3dCtx->CopyResource(g_rtShadow.dsv, poolTex);
                                    if (g_copyTabCount) gpu_copy_invalidate_res(g_rtShadow.dsv);
                                    g_shResidentSlot = (int)slotIdx;
                                    g_shActiveDsv = g_rtShadow.dsv;
                                    nt_add(g_gpuShadowRestores, 1);
                                }
                            } else {
                                if (g_shSrvSwap.active) {
                                    gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter,
                                                            entries, batchStart, i, false);
                                }
                                nt_add(g_gpuShadowZeroCopy, 1);
                            }
                            if (cmdCounter) *cmdCounter += 2; // skipped op 4 + op 0x13
                            i = (uint32_t)idxSub;
                            batchStart = (uint32_t)idxSub + 1u;
                            continue;
#endif
                        }
                    }
                }
            }
            if ((flags & 1u) != 0 && g_copyTabCount) {
                for (int r = 0; r < 5; ++r) gpu_copy_invalidate_res(g_rtShadow.rtv[r]);
            }
            if ((flags & 6u) != 0 && g_rtShadow.dsv) {
                if (g_shSrvSwap.active && g_rtShadow.dsv == g_shSrvSwap.dsvRes) {
                    const bool fullDepthClear = gpu_is_depth_clear_1(cmd);
                    gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter,
                                            entries, batchStart, i, !fullDepthClear);
                }
                if (g_shResidentSlot >= 0 && g_rtShadow.dsv == g_shActiveDsv)
                    gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                if (g_copyTabCount) gpu_copy_invalidate_res(g_rtShadow.dsv);
            }
            break;
        }
        case 5: case 6: case 7: { // Draw / DrawIndexed / DrawIndexedInstanced
            const bool hasShaders = (op == 5u)
                ? (*(const uint64_t*)(cmd + 48) != 0 && *(const uint64_t*)(cmd + 56) != 0)
                : (*(const uint64_t*)(cmd + 64) != 0 && *(const uint64_t*)(cmd + 72) != 0);
            if (!hasShaders) break;
            if (g_copyTabCount) {
                for (int r = 0; r < 5; ++r) gpu_copy_invalidate_res(g_rtShadow.rtv[r]);
            }
            const uint8_t* ds = (op == 5u) ? (cmd + 16) : (cmd + 32);
            const uint32_t dsLo = *(const uint32_t*)ds;
            const uint64_t dsHi = *(const uint64_t*)ds;
            const bool writesDepth = (dsLo & 2u) != 0;
            const bool writesStencil = ((dsHi & 0x2000000ull) != 0) && ((dsHi >> 56) != 0);
            if ((writesDepth || writesStencil) && g_rtShadow.dsv) {
                if (g_shSrvSwap.active && g_rtShadow.dsv == g_shSrvSwap.dsvRes) {
                    gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter,
                                            entries, batchStart, i, true);
                }
                if (g_shResidentSlot >= 0 && g_rtShadow.dsv == g_shActiveDsv)
                    gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                if (g_copyTabCount) gpu_copy_invalidate_res(g_rtShadow.dsv);
            }
            break;
        }
        case 8: case 9: { // Dispatch / DispatchIndirect
            for (int r = 0; r < 5; ++r) g_rtShadow.rtv[r] = nullptr;
            g_rtShadow.dsv = nullptr;
            g_rtShadow.dsvTexWrap = nullptr;
            const uint8_t* shader = *(const uint8_t* const*)(cmd + 8);
            const uint8_t* uavs = *(const uint8_t* const*)(cmd + 32);
            if (shader) {
                const uint32_t nUav = *(const uint32_t*)(shader + 76);
                if (nUav == 0u) {
                    // no UAV writes -> keep caches intact
                } else if (!uavs || nUav > 8u) {
                    if (g_shSrvSwap.active)
                        gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i, true);
                    if (g_shResidentSlot >= 0)
                        gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                    if (g_copyTabCount) gpu_copy_invalidate_all();
                } else {
                    for (uint32_t u = 0; u < nUav; ++u) {
                        const void* tw = *(const void* const*)(uavs + (size_t)u * 24u + 8u);
                        ID3D11Resource* uRes = gpu_tex_d3d_res(tw);
                        if (uRes) {
                            if (g_shSrvSwap.active && uRes == g_shSrvSwap.dsvRes)
                                gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i, true);
                            if (g_shResidentSlot >= 0 && uRes == g_shActiveDsv)
                                gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                            if (g_copyTabCount) gpu_copy_invalidate_res(uRes);
                        }
                    }
                }
            } else {
                if (g_shSrvSwap.active)
                    gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i, true);
                if (g_shResidentSlot >= 0)
                    gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                if (g_copyTabCount) gpu_copy_invalidate_all();
            }
            break;
        }
        case 0xB: { // CopySubresourceRegion
            ID3D11Resource* dstRes = nullptr; uint32_t dstSub = 0;
            ID3D11Resource* srcRes = nullptr; uint32_t srcSub = 0;
            if (gpu_is_fast_full_copy(cmd, &dstRes, &dstSub, &srcRes, &srcSub)) {
                if (g_shSrvSwap.active && (dstRes == g_shSrvSwap.dsvRes || srcRes == g_shSrvSwap.dsvRes)) {
                    gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter,
                                            entries, batchStart, i, srcRes == g_shSrvSwap.dsvRes);
                }
                if (g_shResidentSlot >= 0 && dstRes == g_shActiveDsv)
                    gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                if (copyOn) {
                    feat_seen(F_GPU_COPY);
                    nt_add(g_gpuCopyCalls, 1);
                    if (gpu_copy_has(dstRes, dstSub, srcRes, srcSub)) {
                        flush_before(i);
#ifdef VERIFY_EQUIVALENCE
                        const long long vIdx = g_vGpuCopy.calls.fetch_add(1, std::memory_order_relaxed);
                        if (fin_verify(g_vGpuCopy, vIdx)) {
                            const bool corruptCp =
#ifdef SWIFTCAST_SELFTEST
                                (g_finTestCorrupt & 1048576u) != 0;
#else
                                false;
#endif
                            const int eq = gpu_verify_tex_equal(
                                d3dCtx, dstRes, dstSub, srcRes, srcSub, corruptCp);
                            if (eq < 0) {
                                g_vGpuCopy.unverified.fetch_add(1, std::memory_order_relaxed);
                            } else {
                                g_vGpuCopy.verified.fetch_add(1, std::memory_order_relaxed);
                                if (eq == 0) {
                                    if (fin_fail(g_vGpuCopy))
                                        logf("VERIFY MISMATCH gpu_copy_dedup: dst=%p[%u] != src=%p[%u]",
                                             dstRes, dstSub, srcRes, srcSub);
                                } else {
                                    g_vGpuCopy.ok.fetch_add(1, std::memory_order_relaxed);
                                }
                            }
                        }
                        // Execute original copy in verify mode so game sees original result.
                        o_GpuExecCmd(immCtxPtr, viewId, cmdCounter, entries + i, 1);
                        batchStart = i + 1u;
                        nt_add(g_gpuCopyElided, 1);
                        continue;
#else
                        nt_add(g_gpuCopyElided, 1);
                        if (cmdCounter) *cmdCounter += 1;
                        batchStart = i + 1u;
                        continue;
#endif
                    }
                    if (g_copyTabCount) gpu_copy_invalidate_res(dstRes);
                    gpu_copy_record(dstRes, dstSub, srcRes, srcSub);
                } else {
                    if (g_copyTabCount) gpu_copy_invalidate_res(dstRes);
                }
            } else {
                const void* dstTw = *(const void* const*)(cmd + 8);
                ID3D11Resource* d = gpu_tex_d3d_res(dstTw);
                if (g_shSrvSwap.active)
                    gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i, true);
                if (g_shResidentSlot >= 0 && d == g_shActiveDsv)
                    gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                if (g_copyTabCount) {
                    if (d) gpu_copy_invalidate_res(d);
                    else gpu_copy_invalidate_all();
                }
            }
            break;
        }
        case 0xC: { // Stretch / Resolve
            const void* dstTw = *(const void* const*)(cmd + 8);
            const void* srcTw = *(const void* const*)(cmd + 32);
            ID3D11Resource* d = gpu_tex_d3d_res(dstTw);
            ID3D11Resource* s = gpu_tex_d3d_res(srcTw);
            if (g_shSrvSwap.active && (d == g_shSrvSwap.dsvRes || s == g_shSrvSwap.dsvRes)) {
                gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter,
                                        entries, batchStart, i, s == g_shSrvSwap.dsvRes);
            }
            if (g_shResidentSlot >= 0 && d == g_shActiveDsv)
                gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
            if (g_copyTabCount) {
                if (d) gpu_copy_invalidate_res(d);
                else gpu_copy_invalidate_all();
            }
            flush_before(i + 1u);
            gpu_sync_rt_shadow(immCtx);
            break;
        }
        case 0xE: { // External callback (DLSS / ImGui / etc.)
            if (g_shSrvSwap.active)
                gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i, true);
            if (g_shResidentSlot >= 0)
                gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
            flush_before(i + 1u);
            if (g_copyTabCount) gpu_copy_invalidate_all();
            gpu_sync_rt_shadow(immCtx);
            break;
        }
        case 0x13: { // ExecuteSubView
            const uint32_t subViewId = *(const uint32_t*)(cmd + 4);
            const uint32_t frameIdx = *(const uint32_t*)(dev + 0x900);
            const GpuCmdEntry* subEntries = nullptr;
            uint32_t subCount = 0;
            if (subViewId < 87u) {
                const uint64_t flat = (uint64_t)subViewId + 87ull * frameIdx;
                subEntries = *(const GpuCmdEntry* const*)(dev + 0xD8 + 8ull * flat);
                subCount = *(const uint32_t*)(dev + 0x648 + 4ull * flat);
            }
            const bool isLocalShadow = shOn && subViewId >= 32u && subViewId < 64u &&
                                       g_rtShadow.dsv &&
                                       !g_rtShadow.rtv[1] && !g_rtShadow.rtv[2] &&
                                       !g_rtShadow.rtv[3] && !g_rtShadow.rtv[4];
            if (!isLocalShadow) {
                const uint32_t fx = (subViewId < 87u) ? gpu_scan_subview_effects(subEntries, subCount) : 3u;
                if (fx & 1u) {
                    if (g_shSrvSwap.active)
                        gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i, true);
                    if (g_shResidentSlot >= 0)
                        gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                    if (g_copyTabCount) gpu_copy_invalidate_all();
                }
                if (fx & 2u) {
                    flush_before(i + 1u);
                    gpu_sync_rt_shadow(immCtx);
                }
                break;
            }
            bool safeForCache = false;
            const uint32_t draws = gpu_analyze_shadow_subview(subEntries, subCount, kGpuShadowLazyMinDraws, &safeForCache);
            if (!safeForCache || draws == 0u) {
                if (safeForCache && draws == 0u) nt_add(g_gpuShadowSkippedTiny, 1);
                const uint32_t fx = gpu_scan_subview_effects(subEntries, subCount);
                if (fx & 1u) {
                    if (g_shSrvSwap.active)
                        gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i, false);
                    if (g_shResidentSlot >= 0) {
                        if (g_shResidentSlot != (int)(subViewId - 32u))
                            gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                        else {
                            g_shResidentSlot = -1;
                            g_shActiveDsv = nullptr;
                        }
                    }
                    if (g_copyTabCount) gpu_copy_invalidate_all();
                }
                if (fx & 2u) {
                    flush_before(i + 1u);
                    gpu_sync_rt_shadow(immCtx);
                }
                break;
            }
            if (g_shSrvSwap.active) {
                gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i, false);
            }
            if (g_shResidentSlot >= 0) {
                if (g_shResidentSlot != (int)(subViewId - 32u))
                    gpu_shadow_ensure_saved(d3dCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, i);
                else {
                    g_shResidentSlot = -1;
                    g_shActiveDsv = nullptr;
                }
            }
            flush_before(i);
            const ID3D11Resource* savedDsv = g_rtShadow.dsv;
            const uint64_t savedVpHash = g_rtShadow.vpHash;
            if (subEntries && subCount > 0) {
                o_GpuExecCmd(immCtxPtr, subViewId, cmdCounter, subEntries, subCount);
            }
            if (cmdCounter) *cmdCounter += 1;
            batchStart = i + 1u;
            if (savedDsv) {
                const uint32_t slotIdx = subViewId - 32u;
                GpuShadowSlot& sl = g_shSlots[slotIdx];
                if (sl.poolIdx >= 0 && (uint32_t)sl.poolIdx < g_shPoolCount) {
                    g_shPool[sl.poolIdx].inUse = false;
                }
                sl.valid = true;
                sl.hasTexCopy = false;
                sl.allowLazySave = (draws >= kGpuShadowLazyMinDraws);
                sl.poolIdx = -1;
                sl.dsvRes = (ID3D11Resource*)savedDsv;
                sl.subEntries = subEntries;
                sl.subCount = subCount;
                sl.vpHash = savedVpHash;
                g_shResidentSlot = (int)slotIdx;
                g_shActiveDsv = (ID3D11Resource*)savedDsv;
            }
            if (g_copyTabCount) gpu_copy_invalidate_all();
            gpu_sync_rt_shadow(immCtx);
            break;
        }
        case 0x14: { // PushRT
            if (g_rtShadow.stackDepth == 0) {
                for (int r = 0; r < 5; ++r) g_rtShadow.stackRtv[r] = g_rtShadow.rtv[r];
                g_rtShadow.stackDsv = g_rtShadow.dsv;
                g_rtShadow.stackDsvTexWrap = g_rtShadow.dsvTexWrap;
            }
            g_rtShadow.stackDepth++;
            break;
        }
        case 0x15: { // PopRT
            if (g_rtShadow.stackDepth > 0) {
                --g_rtShadow.stackDepth;
                if (g_rtShadow.stackDepth == 0 && g_rtShadow.stackRtv[0]) {
                    for (int r = 0; r < 5; ++r) g_rtShadow.rtv[r] = g_rtShadow.stackRtv[r];
                    g_rtShadow.dsv = g_rtShadow.stackDsv;
                    g_rtShadow.dsvTexWrap = g_rtShadow.stackDsvTexWrap;
                }
            }
            break;
        }
        default:
            break;
        }
    }

    int64_t retVal = (int64_t)entries;
    if (batchStart < count) {
        retVal = o_GpuExecCmd(immCtxPtr, viewId, cmdCounter, entries + batchStart, count - batchStart);
        batchStart = count;
    }
    if (g_shSrvSwap.active) {
        gpu_shadow_end_srv_swap(d3dCtx, immCtx, immCtxPtr, viewId, cmdCounter, entries, batchStart, count, false);
    }
    return retVal;
}

static bool gpu_exec_install_one(uint8_t* base, uint32_t rva, uint8_t steal, aob::PatId pat,
                                 void* detour, void* volatile** outSlot, void** outTramp)
{
    uint8_t* target = base + rva;
    if (!aob::match_at(g_res.im, rva, aob::g_pats[pat])) {
        logf("gpu_exec: signature %s mismatch at +0x%X - NOT hooked", aob::kSigs[pat]->name, rva);
        return false;
    }
    uint8_t* tramp = stub_alloc(base, 64);
    if (!tramp) return false;
    memcpy(tramp, target, steal);
    write_abs_jmp(tramp + steal, target + steal);
    size_t ro = steal + 14;
    while (((uintptr_t)(tramp + ro + 6)) & 7) tramp[ro++] = 0xCC;
    uint8_t* relay = tramp + ro;
    write_abs_jmp(relay, detour);
    int32_t rel = 0;
    if (!rel32(target + 5, relay, &rel)) return false;
    uint8_t patch[16];
    patch[0] = 0xE9; memcpy(patch + 1, &rel, 4);
    for (int i = 5; i < steal; ++i) patch[i] = 0xCC;
    FlushInstructionCache(GetCurrentProcess(), tramp, ro + 14);
    if (!patch_code(target, patch, steal)) return false;
    *outSlot = (void* volatile*)(relay + 6);
    *outTramp = tramp;
    return true;
}

static bool gpu_exec_ensure_installed(uint8_t* base)
{
    if (g_gpuExecHooksInstalled) return true;
    if (!g_res.ok[aob::T_GPU_EXEC] || g_res.im.base != base || !g_gpuExecDevPtrRva) {
        logf("gpu_exec: %s - NOT patched", g_res.why[aob::T_GPU_EXEC]);
        return false;
    }
    g_gpuExecDevPtr = (uint8_t**)(base + g_gpuExecDevPtrRva);
    void* trampRt = nullptr;
    void* trampEx = nullptr;
    if (!gpu_exec_install_one(base, g_gpuRtFrameRva, 9, aob::P_GPU_RT_FRAME, (void*)&hk_GpuRtFrame,
                              &g_gpuRtRelaySlot, &trampRt)) {
        return false;
    }
    if (!gpu_exec_install_one(base, g_gpuExecCmdRva, 11, aob::P_GPU_EXEC_CMD, (void*)&hk_GpuExecCmd,
                              &g_gpuExecRelaySlot, &trampEx)) {
        InterlockedExchangePointer((PVOID volatile*)g_gpuRtRelaySlot, trampRt);
        return false;
    }
    o_GpuRtFrame = (PFN_GpuRtFrame)trampRt;
    o_GpuExecCmd = (PFN_GpuExecCmd)trampEx;
    g_gpuRtPatchAt = base + g_gpuRtFrameRva;
    g_gpuExecPatchAt = base + g_gpuExecCmdRva;
    g_gpuRtDetourPtr = (void*)&hk_GpuRtFrame;
    g_gpuExecDetourPtr = (void*)&hk_GpuExecCmd;
    g_gpuExecHooksInstalled = true;
    logf("gpu_exec: installed (RenderThread_Frame +0x%X, ExecuteCommands +0x%X, devPtr +0x%X)",
         g_gpuRtFrameRva, g_gpuExecCmdRva, g_gpuExecDevPtrRva);
    return true;
}

static void gpu_exec_sync_relays()
{
    if (!g_gpuExecHooksInstalled) return;
    const bool anyOn = (g_feat[F_GPU_COPY].on.load(std::memory_order_acquire) != 0) ||
                       (g_feat[F_GPU_SHADOW].on.load(std::memory_order_acquire) != 0);
    const bool pending = (g_gpuExecNeedRelease.load(std::memory_order_acquire) != 0) ||
                         (g_gpuExecNeedReset.load(std::memory_order_acquire) != 0);
    InterlockedExchangePointer((PVOID volatile*)g_gpuRtRelaySlot, (anyOn || pending) ? g_gpuRtDetourPtr : (void*)o_GpuRtFrame);
    InterlockedExchangePointer((PVOID volatile*)g_gpuExecRelaySlot, anyOn ? g_gpuExecDetourPtr : (void*)o_GpuExecCmd);
}

static void gpu_exec_bind(const aob::Result& r)
{
    g_gpuRtFrameRva = r.gpuRtFrame;
    g_gpuExecCmdRva = r.gpuExecCmd;
    g_gpuExecDevPtrRva = r.gpuDevicePtr;
}

static bool gpu_copy_install(uint8_t* base, const CpuCaps&)
{
    if (!gpu_exec_ensure_installed(base)) return false;
    feat_add_patch(F_GPU_COPY, g_gpuRtPatchAt, 9);
    feat_add_patch(F_GPU_COPY, g_gpuExecPatchAt, 11);
    feat_ready(F_GPU_COPY, true);
    feat_track(F_GPU_COPY);
    gpu_exec_sync_relays();
    return true;
}

static bool gpu_shadow_install(uint8_t* base, const CpuCaps&)
{
    if (!gpu_exec_ensure_installed(base)) return false;
    feat_add_patch(F_GPU_SHADOW, g_gpuRtPatchAt, 9);
    feat_add_patch(F_GPU_SHADOW, g_gpuExecPatchAt, 11);
    feat_ready(F_GPU_SHADOW, true);
    feat_track(F_GPU_SHADOW);
    gpu_exec_sync_relays();
    return true;
}

static bool gpu_copy_toggle(bool on)
{
    g_feat[F_GPU_COPY].on.store(on ? 1 : 0, std::memory_order_seq_cst);
    g_gpuExecNeedReset.store(1, std::memory_order_release);
    gpu_exec_sync_relays();
    logf("runtime: %s %s", kFeat[F_GPU_COPY].key, on ? "ON" : "OFF (the game's original code runs)");
    return true;
}

static bool gpu_shadow_toggle(bool on)
{
    g_feat[F_GPU_SHADOW].on.store(on ? 1 : 0, std::memory_order_seq_cst);
    g_gpuExecNeedReset.store(1, std::memory_order_release);
    if (!on) g_gpuExecNeedRelease.store(1, std::memory_order_release);
    gpu_exec_sync_relays();
    logf("runtime: %s %s", kFeat[F_GPU_SHADOW].key, on ? "ON" : "OFF (the game's original code runs)");
    return true;
}

static int gpu_copy_extra_json(char* dst, size_t cap)
{
    return snprintf(dst, cap, ", \"gpu_copy_calls\": %lld, \"gpu_copy_elided\": %lld",
                    g_gpuCopyCalls.load(std::memory_order_relaxed),
                    g_gpuCopyElided.load(std::memory_order_relaxed));
}

static int gpu_shadow_extra_json(char* dst, size_t cap)
{
    return snprintf(dst, cap, ", \"gpu_shadow_hits\": %lld, \"gpu_shadow_zero_copy\": %lld, \"gpu_shadow_srv_swaps\": %lld, \"gpu_shadow_restores\": %lld, \"gpu_shadow_allocs\": %lld, \"gpu_shadow_skipped_tiny\": %lld",
                    g_gpuShadowHits.load(std::memory_order_relaxed),
                    g_gpuShadowZeroCopy.load(std::memory_order_relaxed),
                    g_gpuShadowSrvSwaps.load(std::memory_order_relaxed),
                    g_gpuShadowRestores.load(std::memory_order_relaxed),
                    g_gpuShadowAllocs.load(std::memory_order_relaxed),
                    g_gpuShadowSkippedTiny.load(std::memory_order_relaxed));
}

static void gpu_exec_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_GPU_EXEC])
        logf("aob: gpu_exec RtFrame +0x%X ExecCmd +0x%X devPtr +0x%X",
             r.gpuRtFrame, r.gpuExecCmd, r.gpuDevicePtr);
}

#ifdef VERIFY_EQUIVALENCE
static FStats* gpu_copy_fstats() { return &g_vGpuCopy; }
static FStats* gpu_shadow_fstats() { return &g_vGpuShadow; }
#endif

static const FeatureOps kOps_GpuCopy = {
    gpu_exec_bind, gpu_copy_install, nullptr, nullptr,
    "gpu_copy_dedup", "gpuCopy", nullptr, gpu_copy_extra_json, gpu_exec_log_res, gpu_copy_toggle, nullptr
#ifdef VERIFY_EQUIVALENCE
    , gpu_copy_fstats
#endif
};

static const FeatureOps kOps_GpuShadow = {
    nullptr, gpu_shadow_install, nullptr, nullptr,
    "gpu_shadow_cache", "gpuShadow", nullptr, gpu_shadow_extra_json, nullptr, gpu_shadow_toggle, nullptr
#ifdef VERIFY_EQUIVALENCE
    , gpu_shadow_fstats
#endif
};

static void gpu_exec_notify_perceptual(bool, bool) {}
static bool gpu_exec_perceptual_intact() { return false; }
