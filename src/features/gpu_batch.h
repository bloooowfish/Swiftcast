// features/gpu_batch.h - Bitmask-driven batched SRV unbind in CommandSetRenderTarget
// and batched CSSetUnorderedAccessViews null unbind in ExecuteCommands case 8/9.
#pragma once

typedef int64_t(__fastcall* PFN_CommandSetRenderTarget)(void* immCtx, const void* cmd);
typedef int64_t(__fastcall* PFN_CommandSetScissorRects)(void* immCtx, const void* cmd);
typedef void(__fastcall* PFN_CommandSetViewport)(void* immCtx, const int32_t* rect, float minDepth, float maxDepth);

static PFN_CommandSetRenderTarget o_CommandSetRenderTarget = nullptr;
static PFN_CommandSetScissorRects o_CommandSetScissorRects = nullptr;
static PFN_CommandSetViewport o_CommandSetViewport = nullptr;
static HookDef kHookGpuSetRt = {"CommandSetRenderTarget", 0, 11, -1, 0, aob::P_GPU_SET_RT, -1};
static HookDef kHookGpuSetVp = {"CommandSetViewport", 0, 11, 7, 11, aob::P_GPU_SET_VP, -1};
static uint32_t g_gpuSetScissorRva = 0;
static uint32_t g_gpuUavLoop8Rva = 0;
static uint32_t g_gpuUavLoop9Rva = 0;
static uint32_t g_gpuUavExitRva = 0;
static bool g_gpuBatchInstalled = false;

static std::atomic<long long> g_gpuBatchRtCalls{0};
static std::atomic<long long> g_gpuBatchSrvUnbinds{0};
static std::atomic<long long> g_gpuBatchUavCalls{0};
static std::atomic<long long> g_gpuBatchUavSaved{0};
static std::atomic<long long> g_gpuBatchVpSaved{0};
static std::atomic<long long> g_gpuBatchScissorSaved{0};

#ifdef VERIFY_EQUIVALENCE
static FStats g_vGpuBatch;
#endif

// Unbind matching SRVs from one shader stage using only the active bitmask, batching contiguous runs.
static inline uint32_t gpu_batch_unbind_stage_srvs(
    uint8_t* immCtx, ID3D11DeviceContext* d3dCtx,
    size_t cacheOff, size_t maskOff, uint32_t maxSlots, int stageKind,
    const uint64_t* targets, uint32_t nTargets)
{
    uint32_t mask = *(uint32_t*)(immCtx + maskOff);
    if (maxSlots < 32u) mask &= ((1u << maxSlots) - 1u);
    if (!mask || nTargets == 0) return 0;

    static ID3D11ShaderResourceView* const kNullSrvs[32] = {};
    uint32_t unbindMask = 0;
    uint32_t scan = mask;
    unsigned long slot = 0;
    while (_BitScanForward(&slot, scan)) {
        scan &= scan - 1u;
        uint64_t* entry = (uint64_t*)(immCtx + cacheOff + (size_t)slot * 24u);
        const uint64_t bound = entry[0];
        if (bound) {
            for (uint32_t t = 0; t < nTargets; ++t) {
                if (bound == targets[t]) {
                    entry[0] = 0;
                    unbindMask |= (1u << slot);
                    break;
                }
            }
        }
    }
    if (!unbindMask) return 0;

    *(uint32_t*)(immCtx + maskOff) &= ~unbindMask;
    uint32_t calls = 0;
    uint32_t pending = unbindMask;
    while (pending) {
        unsigned long first = 0;
        _BitScanForward(&first, pending);
        uint32_t run = 1;
        while ((first + run) < maxSlots && (pending & (1u << (first + run))) != 0) ++run;
        const uint32_t runMask = (run == 32u) ? 0xFFFFFFFFu : (((1u << run) - 1u) << first);
        pending &= ~runMask;
        if (stageKind == 0) d3dCtx->VSSetShaderResources((UINT)first, (UINT)run, kNullSrvs);
        else if (stageKind == 1) d3dCtx->PSSetShaderResources((UINT)first, (UINT)run, kNullSrvs);
        else d3dCtx->CSSetShaderResources((UINT)first, (UINT)run, kNullSrvs);
        ++calls;
    }
    return calls;
}

static uint32_t gpu_batch_ref_srv_mask(const uint8_t* immCtx, size_t cacheOff, uint32_t maxSlots,
                                       const uint64_t* targets, uint32_t nTargets)
{
    uint32_t refMask = 0;
    for (uint32_t t = 0; t < nTargets; ++t) {
        const uint64_t tgt = targets[t];
        for (uint32_t s = 0; s < maxSlots; ++s) {
            const uint64_t bound = *(const uint64_t*)(immCtx + cacheOff + (size_t)s * 24u);
            if (bound == tgt) refMask |= (1u << s);
        }
    }
    return refMask;
}

// G-P2 quick subset: zero-stale-state scissor/viewport dirty filtering using D3D11 user-mode RSGet* reads.
static inline void gpu_apply_scissor_filtered(uint8_t* immCtx, const int32_t raw[4])
{
    if (!immCtx || !raw) return;
    const uint8_t* rtv0 = *(const uint8_t* const*)(immCtx + 0x28);
    ID3D11DeviceContext* d3dCtx = *(ID3D11DeviceContext**)(immCtx + 0x17B8);
    if (!d3dCtx) {
        if (o_CommandSetScissorRects && rtv0) {
            struct ScissorCmd { uint32_t op; int32_t l, t, r, b; } sc = {3u, raw[0], raw[1], raw[2], raw[3]};
            o_CommandSetScissorRects(immCtx, &sc);
        }
        return;
    }
    int32_t maxW = 0;
    int32_t maxH = 0;
    if (rtv0) {
        const uint16_t mip = *(const uint16_t*)(immCtx + 0x90);
        maxW = (int32_t)(*(const uint32_t*)(rtv0 + 0x40) >> mip);
        maxH = (int32_t)(*(const uint32_t*)(rtv0 + 0x44) >> mip);
    }
    D3D11_RECT rc;
    rc.left   = raw[0] > 0 ? raw[0] : 0;
    rc.top    = raw[1] > 0 ? raw[1] : 0;
    rc.right  = raw[2] < maxW ? raw[2] : maxW;
    rc.bottom = raw[3] < maxH ? raw[3] : maxH;
    if (rc.right < rc.left) { rc.left = 0; rc.right = 0; }
    if (rc.bottom < rc.top) { rc.top = 0; rc.bottom = 0; }
    *(D3D11_RECT*)(immCtx + 0x08) = rc;

    UINT nSc = 2;
    D3D11_RECT curSc[2] = {};
    d3dCtx->RSGetScissorRects(&nSc, curSc);
    if (nSc == 1u && memcmp(&curSc[0], &rc, sizeof(D3D11_RECT)) == 0) {
        nt_add(g_gpuBatchScissorSaved, 1);
        return;
    }
    d3dCtx->RSSetScissorRects(1u, &rc);
}

static inline void gpu_apply_viewport_filtered(ID3D11DeviceContext* d3dCtx, const int32_t raw[4],
                                               float minDepth, float maxDepth)
{
    if (!d3dCtx || !raw) return;
    D3D11_VIEWPORT vp;
    vp.TopLeftX = (float)raw[0] + 0.5f;
    vp.TopLeftY = (float)raw[1] + 0.5f;
    vp.Width    = (float)(raw[2] - raw[0]);
    vp.Height   = (float)(raw[3] - raw[1]);
    vp.MinDepth = minDepth;
    vp.MaxDepth = maxDepth;

    UINT nVp = 2;
    D3D11_VIEWPORT curVp[2] = {};
    d3dCtx->RSGetViewports(&nVp, curVp);
    if (nVp == 1u && memcmp(&curVp[0], &vp, sizeof(D3D11_VIEWPORT)) == 0) {
        nt_add(g_gpuBatchVpSaved, 1);
        return;
    }
    d3dCtx->RSSetViewports(1u, &vp);
}

static int64_t __fastcall hk_CommandSetScissorRects(void* immCtxPtr, const void* cmdPtr)
{
    feat_seen(F_GPU_BATCH);
    uint8_t* a1 = (uint8_t*)immCtxPtr;
    const uint8_t* a2 = (const uint8_t*)cmdPtr;
    if (!a1 || !a2) return o_CommandSetScissorRects(immCtxPtr, cmdPtr);
    gpu_apply_scissor_filtered(a1, (const int32_t*)(a2 + 4));
    return 0;
}

static void __fastcall hk_CommandSetViewport(void* immCtxPtr, const int32_t* rect, float minDepth, float maxDepth)
{
    feat_seen(F_GPU_BATCH);
    uint8_t* a1 = (uint8_t*)immCtxPtr;
    if (!a1 || !rect) { o_CommandSetViewport(immCtxPtr, rect, minDepth, maxDepth); return; }
    ID3D11DeviceContext* d3dCtx = *(ID3D11DeviceContext**)(a1 + 0x17B8);
    if (!d3dCtx) { o_CommandSetViewport(immCtxPtr, rect, minDepth, maxDepth); return; }
    gpu_apply_viewport_filtered(d3dCtx, rect, minDepth, maxDepth);
}

static int64_t __fastcall hk_CommandSetRenderTarget(void* immCtxPtr, const void* cmdPtr)
{
    feat_seen(F_GPU_BATCH);
    uint8_t* a1 = (uint8_t*)immCtxPtr;
    const uint8_t* a2 = (const uint8_t*)cmdPtr;
    if (!a1 || !a2 || !o_CommandSetScissorRects) return o_CommandSetRenderTarget(immCtxPtr, cmdPtr);
    nt_add(g_gpuBatchRtCalls, 1);

    const uint16_t cmdRtvMip = *(const uint16_t*)(a2 + 56);
    const uint16_t cmdRtvSlice = *(const uint16_t*)(a2 + 60);
    uint16_t rtvMip = *(uint16_t*)(a1 + 144);
    uint16_t rtvSlice = *(uint16_t*)(a1 + 148);
    bool rtvChanged = false;
    uint64_t rtvTex[5] = {};

    if (rtvMip != cmdRtvMip) {
        rtvMip = cmdRtvMip;
        rtvSlice = cmdRtvSlice;
        *(uint16_t*)(a1 + 144) = rtvMip;
        *(uint16_t*)(a1 + 148) = rtvSlice;
        rtvChanged = true;
    } else if (rtvSlice != cmdRtvSlice) {
        rtvSlice = cmdRtvSlice;
        *(uint16_t*)(a1 + 148) = rtvSlice;
        rtvChanged = true;
    }

    ID3D11RenderTargetView* rtvViews[5] = {};
    for (int i = 0; i < 5; ++i) {
        const uint64_t want = *(const uint64_t*)(a2 + 8 + (size_t)i * 8u);
        uint64_t cur = *(uint64_t*)(a1 + 40 + (size_t)i * 8u);
        if (rtvChanged || cur != want) {
            rtvChanged = true;
            cur = want;
            *(uint64_t*)(a1 + 40 + (size_t)i * 8u) = want;
        }
        rtvTex[i] = cur;
        if (cur) {
            const uint8_t* tex = (const uint8_t*)cur;
            const uint64_t tbl = *(const uint64_t*)(tex + 128);
            const uint64_t stride = *(const uint8_t*)(tex + 96);
            rtvViews[i] = *(ID3D11RenderTargetView* const*)(tbl + 8ull * ((uint64_t)rtvSlice + (uint64_t)rtvMip * stride));
        }
    }

    bool anyChanged = rtvChanged;
    uint64_t dsvTex = *(uint64_t*)(a1 + 80);
    const uint64_t wantDsv = *(const uint64_t*)(a2 + 48);
    uint16_t dsvMip = *(uint16_t*)(a1 + 146);
    uint16_t dsvSlice = *(uint16_t*)(a1 + 150);
    const uint16_t cmdDsvMip = *(const uint16_t*)(a2 + 58);
    const uint16_t cmdDsvSlice = *(const uint16_t*)(a2 + 62);
    if (rtvChanged || dsvTex != wantDsv) {
        anyChanged = true;
        dsvTex = wantDsv;
        *(uint64_t*)(a1 + 80) = wantDsv;
        dsvMip = cmdDsvMip;
        dsvSlice = cmdDsvSlice;
        *(uint16_t*)(a1 + 146) = dsvMip;
        *(uint16_t*)(a1 + 150) = dsvSlice;
    } else if (dsvMip != cmdDsvMip) {
        anyChanged = true;
        dsvMip = cmdDsvMip;
        dsvSlice = cmdDsvSlice;
        *(uint16_t*)(a1 + 146) = dsvMip;
        *(uint16_t*)(a1 + 150) = dsvSlice;
    } else if (dsvSlice != cmdDsvSlice) {
        anyChanged = true;
        dsvSlice = cmdDsvSlice;
        *(uint16_t*)(a1 + 150) = dsvSlice;
    }

    ID3D11DepthStencilView* dsvView = nullptr;
    if (dsvTex) {
        const uint8_t* tex = (const uint8_t*)dsvTex;
        const uint64_t tbl = *(const uint64_t*)(tex + 128);
        const uint64_t stride = *(const uint8_t*)(tex + 96);
        dsvView = *(ID3D11DepthStencilView* const*)(tbl + 8ull * ((uint64_t)dsvSlice + (uint64_t)dsvMip * stride));
    }

    ID3D11DeviceContext* d3dCtx = *(ID3D11DeviceContext**)(a1 + 6072);
    if (anyChanged) {
        uint64_t targets[6] = {};
        uint32_t nTargets = 0;
        for (int i = 0; i < 5; ++i) {
            if (rtvTex[i]) targets[nTargets++] = rtvTex[i];
        }
        if (dsvTex) {
            *(uint8_t*)(a1 + 6066) = (*(uint32_t*)((const uint8_t*)dsvTex + 88) == 33360u) ? 1u : 0u;
            targets[nTargets++] = dsvTex;
        }
#ifdef VERIFY_EQUIVALENCE
        const long long vIdx = g_vGpuBatch.calls.fetch_add(1, std::memory_order_relaxed);
        const bool doVer = fin_verify(g_vGpuBatch, vIdx);
        uint32_t refVs = 0, refPs = 0, refCs = 0;
        uint32_t beforeVs = 0, beforePs = 0, beforeCs = 0;
        if (doVer) {
            beforeVs = *(uint32_t*)(a1 + 992) & 0xFFu;
            beforePs = *(uint32_t*)(a1 + 1768);
            beforeCs = *(uint32_t*)(a1 + 6056);
            refVs = gpu_batch_ref_srv_mask(a1, 808, 8, targets, nTargets);
            refPs = gpu_batch_ref_srv_mask(a1, 1008, 32, targets, nTargets);
            refCs = gpu_batch_ref_srv_mask(a1, 5104, 32, targets, nTargets);
        }
#endif
        uint32_t unbinds = 0;
        if (nTargets > 0) {
            unbinds += gpu_batch_unbind_stage_srvs(a1, d3dCtx, 808, 992, 8, 0, targets, nTargets);
            unbinds += gpu_batch_unbind_stage_srvs(a1, d3dCtx, 1008, 1768, 32, 1, targets, nTargets);
            unbinds += gpu_batch_unbind_stage_srvs(a1, d3dCtx, 5104, 6056, 32, 2, targets, nTargets);
            if (unbinds) nt_add(g_gpuBatchSrvUnbinds, unbinds);
        }
#ifdef VERIFY_EQUIVALENCE
        if (doVer) {
            const uint32_t gotVs = beforeVs & ~(*(uint32_t*)(a1 + 992) & 0xFFu);
            const uint32_t gotPs = beforePs & ~(*(uint32_t*)(a1 + 1768));
            const uint32_t gotCs = beforeCs & ~(*(uint32_t*)(a1 + 6056));
            uint32_t expVs = refVs;
            const uint32_t expPs = refPs;
            const uint32_t expCs = refCs;
#ifdef SWIFTCAST_SELFTEST
            if (g_finTestCorrupt & 524288u) expVs ^= 1u;
#endif
            g_vGpuBatch.verified.fetch_add(1, std::memory_order_relaxed);
            if (gotVs != expVs || gotPs != expPs || gotCs != expCs) {
                if (fin_fail(g_vGpuBatch))
                    logf("VERIFY MISMATCH gpu_cmd_batch SetRT: got(vs=%X ps=%X cs=%X) exp(vs=%X ps=%X cs=%X)",
                         gotVs, gotPs, gotCs, expVs, expPs, expCs);
            } else {
                g_vGpuBatch.ok.fetch_add(1, std::memory_order_relaxed);
            }
        }
#endif
        const UINT numRtv = *(const UINT*)(a2 + 4);
        d3dCtx->OMSetRenderTargets(numRtv, rtvViews, dsvView);
        // Keep immCtx+0x17B0 (all-RT-unbound flag checked by op 8/9) exact when SetRT changes bound views.
        *(uint8_t*)(a1 + 0x17B0) = (numRtv == 0u && dsvView == nullptr && nTargets == 0u) ? 1u : 0u;
    }

    const uint8_t* rtv0 = (const uint8_t*)rtvTex[0];
    const int32_t rawRect[4] = {
        0, 0,
        rtv0 ? (int32_t)(*(const uint32_t*)(rtv0 + 72) >> rtvMip) : 0,
        rtv0 ? (int32_t)(*(const uint32_t*)(rtv0 + 76) >> rtvMip) : 0
    };
    gpu_apply_scissor_filtered(a1, rawRect);
    gpu_apply_viewport_filtered(d3dCtx, rawRect, 0.0f, 1.0f);
    return 0;
}

static void __fastcall hk_GpuBatchUnbindUavs(uint8_t* immCtx)
{
    feat_seen(F_GPU_BATCH);
    uint32_t mask = *(uint32_t*)(immCtx + 0x17AC) & 0xFFu;
    if (!mask) return;
    ID3D11DeviceContext* d3dCtx = *(ID3D11DeviceContext**)(immCtx + 0x17B8);
    if (!d3dCtx) return;

#ifdef VERIFY_EQUIVALENCE
    const long long vIdx = g_vGpuBatch.calls.fetch_add(1, std::memory_order_relaxed);
    const bool doVer = fin_verify(g_vGpuBatch, vIdx);
    const uint32_t origMask = mask;
#endif
    static ID3D11UnorderedAccessView* const kNullUavs[8] = {};
    static const UINT kInitCounts[8] = {~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u, ~0u};

    uint32_t origBits = 0;
    for (uint32_t s = 0; s < 8u; ++s) {
        if (mask & (1u << s)) {
            ++origBits;
            uint64_t* entry = (uint64_t*)(immCtx + 0x16E8 + (size_t)s * 24u);
            entry[0] = 0;
            entry[1] = 0;
        }
    }
    *(uint32_t*)(immCtx + 0x17AC) = 0;

    uint32_t calls = 0;
    uint32_t pending = mask;
    while (pending) {
        unsigned long first = 0;
        _BitScanForward(&first, pending);
        uint32_t run = 1;
        while ((first + run) < 8u && (pending & (1u << (first + run))) != 0) ++run;
        const uint32_t runMask = ((1u << run) - 1u) << first;
        pending &= ~runMask;
        d3dCtx->CSSetUnorderedAccessViews((UINT)first, (UINT)run, kNullUavs, kInitCounts);
        ++calls;
    }
    nt_add(g_gpuBatchUavCalls, calls);
    if (origBits > calls) nt_add(g_gpuBatchUavSaved, origBits - calls);

#ifdef VERIFY_EQUIVALENCE
    if (doVer) {
        bool ok = (*(uint32_t*)(immCtx + 0x17AC) == 0);
        ID3D11UnorderedAccessView* bound[8] = {};
        d3dCtx->CSGetUnorderedAccessViews(0, 8, bound);
        for (uint32_t s = 0; s < 8u; ++s) {
            if (origMask & (1u << s)) {
                const uint64_t* entry = (const uint64_t*)(immCtx + 0x16E8 + (size_t)s * 24u);
                if (entry[0] != 0 || entry[1] != 0 || bound[s] != nullptr) ok = false;
            }
            if (bound[s]) bound[s]->Release();
        }
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 524288u) ok = false;
#endif
        g_vGpuBatch.verified.fetch_add(1, std::memory_order_relaxed);
        if (!ok) {
            if (fin_fail(g_vGpuBatch))
                logf("VERIFY MISMATCH gpu_cmd_batch UAV unbind: origMask=0x%02X left non-null", origMask);
        } else {
            g_vGpuBatch.ok.fetch_add(1, std::memory_order_relaxed);
        }
    }
#endif
}

static bool gpu_batch_install_uav_switch(uint8_t* base, uint32_t siteRva, uint8_t stealLen,
                                         uint32_t loopBodyRva, uint32_t exitRva, void* stubTarget,
                                         uint8_t** outSw, uint8_t** outOg)
{
    uint8_t* og = stub_alloc(base, 32);
    if (!og) return false;
    // Relocated: cmp dword ptr [rbx+0x17AC], 0; jz rel32 exitRva; jmp rel32 loopBodyRva
    og[0] = 0x83; og[1] = 0xBB; og[2] = 0xAC; og[3] = 0x17; og[4] = 0x00; og[5] = 0x00; og[6] = 0x00;
    og[7] = 0x0F; og[8] = 0x84;
    int32_t relExit = 0, relBody = 0;
    if (!rel32(og + 13, base + exitRva, &relExit) || !rel32(og + 18, base + loopBodyRva, &relBody)) return false;
    memcpy(og + 9, &relExit, 4);
    og[13] = 0xE9;
    memcpy(og + 14, &relBody, 4);
    FlushInstructionCache(GetCurrentProcess(), og, 18);

    uint8_t* sw = make_switch(base, stubTarget);
    if (!sw) return false;
    if (!patch_rel32(base + siteRva, 0xE9, sw, stealLen)) return false;
    *outSw = sw;
    *outOg = og;
    return true;
}

static void gpu_batch_bind(const aob::Result& r)
{
    kHookGpuSetRt.rva = r.gpuSetRt;
    kHookGpuSetVp.rva = r.gpuSetVp;
    g_gpuSetScissorRva = r.gpuSetScissor;
    g_gpuUavLoop8Rva = r.gpuUavLoop8;
    g_gpuUavLoop9Rva = r.gpuUavLoop9;
    g_gpuUavExitRva = r.gpuUavExit;
}

static bool gpu_batch_install_inline(uint8_t* base, const HookDef& h, void* detour,
                                     void* volatile** outSlot, void** outTramp, uint8_t** outTarget)
{
    uint8_t* target = base + h.rva;
    if (!h.rva || !prologue_ok(base, h)) return false;
    uint8_t* tramp = stub_alloc(base, 64);
    if (!tramp) return false;
    const uint8_t steal = h.steal;
    memcpy(tramp, target, steal);
    if (h.ripDispOff >= 0) {
        int32_t disp = 0; memcpy(&disp, target + h.ripDispOff, 4);
        const intptr_t abs = (intptr_t)(target + h.ripInsnEnd) + disp;
        const intptr_t nd = abs - (intptr_t)(tramp + h.ripInsnEnd);
        if (nd < INT32_MIN || nd > INT32_MAX) return false;
        const int32_t nd32 = (int32_t)nd;
        memcpy(tramp + h.ripDispOff, &nd32, 4);
    }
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
    *outTarget = target;
    return true;
}

static bool gpu_batch_install_raw(uint8_t* base, uint32_t rva, uint8_t steal, const uint8_t* expBytes,
                                  void* detour, void* volatile** outSlot, void** outTramp, uint8_t** outTarget)
{
    if (!rva) return false;
    uint8_t* target = base + rva;
    if (memcmp(target, expBytes, steal) != 0) return false;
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
    *outTarget = target;
    return true;
}

static bool gpu_batch_install(uint8_t* base, const CpuCaps&)
{
    if (!g_res.ok[aob::T_GPU_BATCH] || !g_res.ok[aob::T_GPU_EXEC] || g_res.im.base != base) {
        logf("gpu_cmd_batch: %s - NOT patched", g_res.why[aob::T_GPU_BATCH]);
        return false;
    }
    static const uint8_t kLoop8[9] = {0x83, 0xBB, 0xAC, 0x17, 0x00, 0x00, 0x00, 0x74, 0x6A};
    static const uint8_t kLoop9[13] = {0x83, 0xBB, 0xAC, 0x17, 0x00, 0x00, 0x00, 0x0F, 0x84, 0x5D, 0xFF, 0xFF, 0xFF};
    if (memcmp(base + g_gpuUavLoop8Rva, kLoop8, sizeof(kLoop8)) != 0 ||
        memcmp(base + g_gpuUavLoop9Rva, kLoop9, sizeof(kLoop9)) != 0) {
        logf("gpu_cmd_batch: ExecuteCommands UAV loop bytes mismatch - NOT patched");
        return false;
    }

    // Build shared UAV unbind stub: sub rsp, 0x20; mov rcx, rbx; mov rax, fn; call rax; add rsp, 0x20; jmp exit
    uint8_t* stUav = stub_alloc(base, 48);
    if (!stUav) { logf("gpu_cmd_batch: no stub memory - NOT patched"); return false; }
    void* fnUav = (void*)&hk_GpuBatchUnbindUavs;
    uint8_t code[28] = {
        0x48, 0x83, 0xEC, 0x20,             // sub rsp, 0x20 (rsp is 0 mod 16 inside ExecuteCommands)
        0x48, 0x89, 0xD9,                   // mov rcx, rbx
        0x48, 0xB8, 0,0,0,0,0,0,0,0,        // mov rax, hk_GpuBatchUnbindUavs
        0xFF, 0xD0,                         // call rax
        0x48, 0x83, 0xC4, 0x20,             // add rsp, 0x20
        0xE9, 0,0,0,0                       // jmp gpuUavExit
    };
    memcpy(code + 9, &fnUav, 8);
    int32_t relEx = 0;
    if (!rel32(stUav + 28, base + g_gpuUavExitRva, &relEx)) {
        logf("gpu_cmd_batch: UAV stub out of range - NOT patched");
        return false;
    }
    memcpy(code + 24, &relEx, 4);
    memcpy(stUav, code, sizeof(code));
    FlushInstructionCache(GetCurrentProcess(), stUav, sizeof(code));

    g_gpuBatchInstalled = false;
    o_CommandSetScissorRects = (PFN_CommandSetScissorRects)(base + g_gpuSetScissorRva);
    void* volatile* rtSlot = nullptr; void* rtTramp = nullptr; uint8_t* rtTarget = nullptr;
    if (!gpu_batch_install_inline(base, kHookGpuSetRt, (void*)&hk_CommandSetRenderTarget, &rtSlot, &rtTramp, &rtTarget)) {
        logf("gpu_cmd_batch: CommandSetRenderTarget signature mismatch - NOT patched");
        return false;
    }
    o_CommandSetRenderTarget = (PFN_CommandSetRenderTarget)rtTramp;

    uint8_t* sw8 = nullptr; uint8_t* og8 = nullptr;
    uint8_t* sw9 = nullptr; uint8_t* og9 = nullptr;
    const bool ok8 = gpu_batch_install_uav_switch(base, g_gpuUavLoop8Rva, 9, g_gpuUavLoop8Rva + 9, g_gpuUavExitRva, stUav, &sw8, &og8);
    const bool ok9 = ok8 && gpu_batch_install_uav_switch(base, g_gpuUavLoop9Rva, 13, g_gpuUavLoop9Rva + 13, g_gpuUavExitRva, stUav, &sw9, &og9);
    if (!ok9) {
        InterlockedExchangePointer((PVOID volatile*)rtSlot, rtTramp);
        if (sw8) InterlockedExchangePointer((PVOID volatile*)(sw8 + 8), og8);
        logf("gpu_cmd_batch: UAV switch patch failed - reverted SetRT relay");
        return false;
    }

    feat_add_slot(F_GPU_BATCH, rtSlot, (void*)&hk_CommandSetRenderTarget, rtTramp);
    feat_add_slot(F_GPU_BATCH, (void* volatile*)(sw8 + 8), stUav, og8);
    feat_add_slot(F_GPU_BATCH, (void* volatile*)(sw9 + 8), stUav, og9);
    feat_add_patch(F_GPU_BATCH, rtTarget, kHookGpuSetRt.steal);
    feat_add_patch(F_GPU_BATCH, base + g_gpuUavLoop8Rva, 9);
    feat_add_patch(F_GPU_BATCH, base + g_gpuUavLoop9Rva, 13);

    // G-P2 quick subset: optional Viewport/Scissor dirty-filter hooks (slots 4 and 5)
    void* volatile* vpSlot = nullptr; void* vpTramp = nullptr; uint8_t* vpTarget = nullptr;
    if (gpu_batch_install_inline(base, kHookGpuSetVp, (void*)&hk_CommandSetViewport, &vpSlot, &vpTramp, &vpTarget)) {
        o_CommandSetViewport = (PFN_CommandSetViewport)vpTramp;
        feat_add_slot(F_GPU_BATCH, vpSlot, (void*)&hk_CommandSetViewport, vpTramp);
        feat_add_patch(F_GPU_BATCH, vpTarget, kHookGpuSetVp.steal);
    }
    static const uint8_t kScisPro[5] = {0x48, 0x89, 0x5C, 0x24, 0x08};
    void* volatile* scSlot = nullptr; void* scTramp = nullptr; uint8_t* scTarget = nullptr;
    if (gpu_batch_install_raw(base, g_gpuSetScissorRva, 5, kScisPro, (void*)&hk_CommandSetScissorRects, &scSlot, &scTramp, &scTarget)) {
        o_CommandSetScissorRects = (PFN_CommandSetScissorRects)scTramp;
        feat_add_slot(F_GPU_BATCH, scSlot, (void*)&hk_CommandSetScissorRects, scTramp);
        feat_add_patch(F_GPU_BATCH, scTarget, 5);
    }

    feat_ready(F_GPU_BATCH, true);
    feat_track(F_GPU_BATCH);
    g_gpuBatchInstalled = true;
    logf("gpu_cmd_batch: installed (SetRT +0x%X, Scissor +0x%X, VP +0x%X, UAV8 +0x%X, UAV9 +0x%X -> exit +0x%X)",
         kHookGpuSetRt.rva, g_gpuSetScissorRva, kHookGpuSetVp.rva, g_gpuUavLoop8Rva, g_gpuUavLoop9Rva, g_gpuUavExitRva);
    return true;
}

static bool gpu_batch_is_installed() { return g_gpuBatchInstalled; }

static int gpu_batch_extra_json(char* dst, size_t cap)
{
    return snprintf(dst, cap,
                    ", \"gpu_batch_rt\": %lld, \"gpu_batch_srv_unbinds\": %lld, \"gpu_batch_uav_calls\": %lld, \"gpu_batch_uav_saved\": %lld, \"gpu_batch_vp_saved\": %lld, \"gpu_batch_scissor_saved\": %lld",
                    g_gpuBatchRtCalls.load(std::memory_order_relaxed),
                    g_gpuBatchSrvUnbinds.load(std::memory_order_relaxed),
                    g_gpuBatchUavCalls.load(std::memory_order_relaxed),
                    g_gpuBatchUavSaved.load(std::memory_order_relaxed),
                    g_gpuBatchVpSaved.load(std::memory_order_relaxed),
                    g_gpuBatchScissorSaved.load(std::memory_order_relaxed));
}

static void gpu_batch_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_GPU_BATCH])
        logf("aob: gpu_batch SetRT +0x%X Scissor +0x%X VP +0x%X UAV8 +0x%X UAV9 +0x%X Exit +0x%X",
             r.gpuSetRt, r.gpuSetScissor, r.gpuSetVp, r.gpuUavLoop8, r.gpuUavLoop9, r.gpuUavExit);
}

#ifdef VERIFY_EQUIVALENCE
static FStats* gpu_batch_fstats() { return &g_vGpuBatch; }
#endif

static const FeatureOps kOps_GpuBatch = {
    gpu_batch_bind, gpu_batch_install, nullptr, nullptr,
    "gpu_cmd_batch", "gpuBatch", gpu_batch_is_installed, gpu_batch_extra_json, gpu_batch_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , gpu_batch_fstats
#endif
};
