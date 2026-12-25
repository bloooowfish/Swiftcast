#pragma once

// ------------------------------------------------------------------------------------------------
// DynBuf/VB/IB Map + UploadDrawBuffers/UploadSRB lock-free SLIST pool (staging_pool)
// ------------------------------------------------------------------------------------------------
static HookDef kHookDynBufMap  = {"DynBuf.Map",               0, 5, -1, 0, aob::P_DYNBUF_MAP,    F_STAGING};
static HookDef kHookDynBufUpload = {"DynBuf.Upload",          0, 6, -1, 0, aob::P_DYNBUF_UPLOAD, F_STAGING};
static HookDef kHookVbMap      = {"VertexBuffer.Map",         0, 5, -1, 0, aob::P_VTXBUF_MAP,    F_STAGING};
static HookDef kHookIbMap      = {"IndexBuffer.Map",          0, 5, -1, 0, aob::P_IDXBUF_MAP,    F_STAGING};
static HookDef kHookUploadDraw = {"ImCtx.UploadDrawBuffers",  0, 6, -1, 0, aob::P_UPLOAD_DRAW,   F_STAGING};
static HookDef kHookUploadSrb  = {"ImCtx.UploadSRB",          0, 9,  5, 9, aob::P_UPLOAD_SRB,    F_STAGING};

typedef void* (*PFN_DynBufMap)(uint8_t*, uint32_t, uint32_t, uint8_t);
typedef void  (*PFN_DynBufUpload)(uint8_t*, void*);
typedef void  (*PFN_UploadDraw)(uint8_t*, uint8_t*);
typedef void  (*PFN_UploadSrb)(uint8_t*, uint8_t*, uint32_t);
typedef void  (*PFN_TexUpload)(uint8_t*, void*);
static PFN_DynBufMap    o_DynBufMap, o_VbMap, o_IbMap;
static PFN_DynBufUpload o_DynBufUpload;
static PFN_UploadDraw   o_UploadDraw;
static PFN_UploadSrb    o_UploadSrb;
static PFN_TexUpload    g_texUpload;

static staging::StagingPool g_stagingPool;
static const uint32_t* g_mapFrameIdx;
static const uint32_t* g_uploadFrameIdx;
static uint8_t* const* g_allocMgr;
static uint32_t g_stagingOff, g_d3dBufOff, g_mappedPtrOff;

static void staging_pool_drain()
{
    uint8_t* mgr = (g_allocMgr && *g_allocMgr) ? *g_allocMgr : nullptr;
    void* alloc = mgr ? *(void**)(mgr + 0x10) : nullptr;
    g_stagingPool.drain(alloc);
}

static void* buf_map_impl(uint8_t* a1, uint32_t off, uint32_t sz, uint8_t mapFlags, uint32_t flagsOff, uint32_t d3dOff,
                          uint32_t stOff, uint32_t mpOff, bool isIb, PFN_DynBufMap orig,
                          void** allocOut, uint32_t* reqSzOut, bool* pooledPathOut)
{
    if (allocOut) *allocOut = nullptr;
    if (reqSzOut) *reqSzOut = 0;
    if (pooledPathOut) *pooledPathOut = false;
    const uint32_t v5 = *(const uint32_t*)(a1 + 0x38);
    if (off > v5) return nullptr;
    const uint32_t v6 = sz ? sz : (v5 - off);
    if ((uint64_t)off + (uint64_t)v6 > (uint64_t)v5) return nullptr;
    const uint32_t v7 = *(const uint32_t*)(a1 + flagsOff);
    if ((v7 & 3u) != 0 && (mapFlags & 1u) != 0) return nullptr;
    void* const d3d = *(void* const*)(a1 + 8ull * (*g_mapFrameIdx) + d3dOff);
    if (!d3d && (!isIb || !*(void* const*)(a1 + stOff))) return nullptr;
    if ((v7 & 0x11u) != 0) {
        if (isIb && (v7 & 0x40u) != 0) return *(void* const*)(a1 + stOff);
        return *(void* const*)(a1 + mpOff);
    }
    uint8_t* mgr = (g_allocMgr && *g_allocMgr) ? *g_allocMgr : nullptr;
    void* alloc = mgr ? *(void**)(mgr + 0x10) : nullptr;
    if (!alloc) return orig(a1, off, sz, mapFlags);
    if (allocOut) *allocOut = alloc;
    if (reqSzOut) *reqSzOut = v6;
    if (pooledPathOut) *pooledPathOut = true;
    void** stSlot = (void**)(a1 + stOff);
    void* cur = *stSlot;
    if (cur) {
        const size_t cap = g_stagingPool.fast_getsize((const uint8_t*)alloc, cur);
        if (cap >= (size_t)v6 && cap > 0) {
            g_stagingPool.record_reused();
            return cur;
        }
        if (!g_feat[F_STAGING].on.load(std::memory_order_acquire) || !g_stagingPool.try_push((const uint8_t*)alloc, cur))
            g_stagingPool.free_block(alloc, cur);
        *stSlot = nullptr;
    }
    void* p = g_stagingPool.alloc_block(alloc, (size_t)v6);
    *stSlot = p;
    return p;
}

static void* upload_slot_impl(uint8_t* bufObj, uint32_t d3dOff, uint32_t stOff, void* dxCtx, void* alloc)
{
    void** stSlot = (void**)(bufObj + stOff);
    void* p = *stSlot;
    if (!p) return nullptr;
    void* d3d = *(void**)(bufObj + 8ull * (*g_uploadFrameIdx) + d3dOff);
    ((void(*)(void*, void*, uint32_t, const void*, const void*, uint32_t, uint32_t))(*(void***)dxCtx)[48])(dxCtx, d3d, 0, nullptr, p, 0, 0);
    p = *stSlot;
    if (!p) return nullptr;
    if (!alloc || !g_feat[F_STAGING].on.load(std::memory_order_acquire) || !g_stagingPool.try_push((const uint8_t*)alloc, p)) {
        if (alloc) g_stagingPool.free_block(alloc, p);
    }
    *stSlot = nullptr;
    return p;
}

#ifndef VERIFY_EQUIVALENCE

static void* hk_DynBufMap(uint8_t* a1, uint32_t off, uint32_t sz, uint8_t mapFlags)
{
    feat_seen(F_STAGING);
    return buf_map_impl(a1, off, sz, mapFlags, 0x3Cu, g_d3dBufOff, g_stagingOff, g_mappedPtrOff, false, o_DynBufMap, nullptr, nullptr, nullptr);
}
static void* hk_VbMap(uint8_t* a1, uint32_t off, uint32_t sz, uint8_t mapFlags)
{
    feat_seen(F_STAGING);
    return buf_map_impl(a1, off, sz, mapFlags, 0x3Cu, 0x40u, 0x58u, 0x60u, false, o_VbMap, nullptr, nullptr, nullptr);
}
static void* hk_IbMap(uint8_t* a1, uint32_t off, uint32_t sz, uint8_t mapFlags)
{
    feat_seen(F_STAGING);
    return buf_map_impl(a1, off, sz, mapFlags, 0x40u, 0x48u, 0x60u, 0x68u, true, o_IbMap, nullptr, nullptr, nullptr);
}
static void hk_DynBufUpload(uint8_t* a1, void* dxCtx)
{
    feat_seen(F_STAGING);
    uint8_t* mgr = (g_allocMgr && *g_allocMgr) ? *g_allocMgr : nullptr;
    void* alloc = mgr ? *(void**)(mgr + 0x10) : nullptr;
    upload_slot_impl(a1, g_d3dBufOff, g_stagingOff, dxCtx, alloc);
}
static void hk_UploadSrb(uint8_t* a1, uint8_t* slots, uint32_t count)
{
    feat_seen(F_STAGING);
    if (!count) return;
    uint8_t* mgr = (g_allocMgr && *g_allocMgr) ? *g_allocMgr : nullptr;
    void* alloc = mgr ? *(void**)(mgr + 0x10) : nullptr;
    if (!alloc) { o_UploadSrb(a1, slots, count); return; }
    void* dxCtx = *(void**)(a1 + 0x17B8);
    for (uint32_t i = 0; i < count; ++i, slots += 0x18) {
        uint8_t* dyn = *(uint8_t* const*)(slots + 0);
        if (dyn) {
            upload_slot_impl(dyn, g_d3dBufOff, g_stagingOff, dxCtx, alloc);
        } else {
            uint8_t* tex = *(uint8_t* const*)(slots + 8);
            if (tex && *(uint64_t*)(tex + 0xA0) != 0) g_texUpload(tex, dxCtx);
        }
    }
}
static void hk_UploadDraw(uint8_t* a1, uint8_t* desc)
{
    feat_seen(F_STAGING);
    uint8_t* mgr = (g_allocMgr && *g_allocMgr) ? *g_allocMgr : nullptr;
    void* alloc = mgr ? *(void**)(mgr + 0x10) : nullptr;
    if (!alloc) { o_UploadDraw(a1, desc); return; }
    void* dxCtx = *(void**)(a1 + 0x17B8);
    uint8_t* ib = *(uint8_t**)(desc + 0x30);
    if (ib) upload_slot_impl(ib, 0x48u, 0x60u, dxCtx, alloc);
    const uint8_t* vbLayout = *(const uint8_t* const*)(desc + 0x38);
    const uint32_t numVb = *(const uint32_t*)(desc + 0x50);
    if (numVb) {
        const uint8_t* vbSlot = *(const uint8_t* const*)(desc + 0x58);
        const uint32_t activeMask = *(const uint32_t*)(vbLayout + 0x30);
        uint32_t bit = 1;
        for (uint32_t i = 0; i < numVb; ++i, vbSlot += 16) {
            if (activeMask & bit) upload_slot_impl(*(uint8_t* const*)vbSlot, 0x40u, 0x58u, dxCtx, alloc);
            bit = (bit << 1) | (bit >> 31);
        }
    }
    const uint8_t* a20 = *(const uint8_t* const*)(desc + 0x20);
    hk_UploadSrb(a1, *(uint8_t**)(desc + 0x68), *(const uint32_t*)(a20 + 0x44));
    const uint8_t* a28 = *(const uint8_t* const*)(desc + 0x28);
    hk_UploadSrb(a1, *(uint8_t**)(desc + 0x78), *(const uint32_t*)(a28 + 0x44));
    const uint8_t* p80 = *(const uint8_t* const*)(desc + 0x80);
    if (p80) hk_UploadSrb(a1, *(uint8_t**)(p80 + 0x10), *(const uint32_t*)(*(const uint8_t* const*)p80 + 0x44));
    const uint8_t* p88 = *(const uint8_t* const*)(desc + 0x88);
    if (p88) {
        hk_UploadSrb(a1, *(uint8_t**)(p88 + 0x20), *(const uint32_t*)(*(const uint8_t* const*)p88 + 0x44));
        p88 = *(const uint8_t* const*)(desc + 0x88);
        hk_UploadSrb(a1, *(uint8_t**)(p88 + 0x28), *(const uint32_t*)(*(const uint8_t* const*)(p88 + 8) + 0x44));
    }
}

#else  // VERIFY_EQUIVALENCE

static FStats g_vStaging;

static void* map_verify_common(const char* kind, uint8_t* a1, uint32_t off, uint32_t sz, uint8_t mapFlags,
                               uint32_t flagsOff, uint32_t d3dOff, uint32_t stOff, uint32_t mpOff, bool isIb, PFN_DynBufMap orig)
{
    const long long idx = g_vStaging.calls.fetch_add(1, std::memory_order_relaxed);
    void* alloc = nullptr; uint32_t reqSz = 0; bool pooledPath = false;
    void* r = buf_map_impl(a1, off, sz, mapFlags, flagsOff, d3dOff, stOff, mpOff, isIb, orig, &alloc, &reqSz, &pooledPath);
    if (pooledPath && r && fin_verify(g_vStaging, idx)) {
        const size_t safeCap = staging::hybrid_safe_getsize((const uint8_t*)alloc, r);
        const size_t cap = safeCap ? safeCap : allocopt::vt_getsize(alloc, r);
        const size_t fastCap = g_stagingPool.reg_lookup(r);
        bool ok = (((uintptr_t)r & 15) == 0) && cap >= (size_t)reqSz && (fastCap == 0 || fastCap <= cap);
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 1024) ok = false;
#endif
        g_vStaging.verified.fetch_add(1, std::memory_order_relaxed);
        if (!ok) { if (fin_fail(g_vStaging)) logf("VERIFY MISMATCH staging_pool %sMap (ptr=%p cap=%zu fast=%zu req=%u)", kind, r, cap, fastCap, reqSz); }
        else g_vStaging.ok.fetch_add(1, std::memory_order_relaxed);
    }
    return r;
}
static void upload_verify_slot(const char* kind, uint8_t* bufObj, uint32_t d3dOff, uint32_t stOff, void* dxCtx, void* alloc)
{
    const long long idx = g_vStaging.calls.fetch_add(1, std::memory_order_relaxed);
    void* p = upload_slot_impl(bufObj, d3dOff, stOff, dxCtx, alloc);
    if (p && fin_verify(g_vStaging, idx)) {
        bool ok = (((uintptr_t)p & 15) == 0);
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 1024) ok = false;
#endif
        g_vStaging.verified.fetch_add(1, std::memory_order_relaxed);
        if (!ok) { if (fin_fail(g_vStaging)) logf("VERIFY MISMATCH staging_pool %s (ptr=%p alignment)", kind, p); }
        else g_vStaging.ok.fetch_add(1, std::memory_order_relaxed);
    }
}

static void* hk_DynBufMap(uint8_t* a1, uint32_t off, uint32_t sz, uint8_t mapFlags)
{
    feat_seen(F_STAGING);
    return map_verify_common("DynBuf.", a1, off, sz, mapFlags, 0x3Cu, g_d3dBufOff, g_stagingOff, g_mappedPtrOff, false, o_DynBufMap);
}
static void* hk_VbMap(uint8_t* a1, uint32_t off, uint32_t sz, uint8_t mapFlags)
{
    feat_seen(F_STAGING);
    return map_verify_common("VB.", a1, off, sz, mapFlags, 0x3Cu, 0x40u, 0x58u, 0x60u, false, o_VbMap);
}
static void* hk_IbMap(uint8_t* a1, uint32_t off, uint32_t sz, uint8_t mapFlags)
{
    feat_seen(F_STAGING);
    return map_verify_common("IB.", a1, off, sz, mapFlags, 0x40u, 0x48u, 0x60u, 0x68u, true, o_IbMap);
}
static void hk_DynBufUpload(uint8_t* a1, void* dxCtx)
{
    feat_seen(F_STAGING);
    uint8_t* mgr = (g_allocMgr && *g_allocMgr) ? *g_allocMgr : nullptr;
    void* alloc = mgr ? *(void**)(mgr + 0x10) : nullptr;
    upload_verify_slot("DynBufUpload", a1, g_d3dBufOff, g_stagingOff, dxCtx, alloc);
}
static void hk_UploadSrb(uint8_t* a1, uint8_t* slots, uint32_t count)
{
    feat_seen(F_STAGING);
    if (!count) return;
    uint8_t* mgr = (g_allocMgr && *g_allocMgr) ? *g_allocMgr : nullptr;
    void* alloc = mgr ? *(void**)(mgr + 0x10) : nullptr;
    if (!alloc) { o_UploadSrb(a1, slots, count); return; }
    void* dxCtx = *(void**)(a1 + 0x17B8);
    for (uint32_t i = 0; i < count; ++i, slots += 0x18) {
        uint8_t* dyn = *(uint8_t* const*)(slots + 0);
        if (dyn) {
            upload_verify_slot("UploadSRB", dyn, g_d3dBufOff, g_stagingOff, dxCtx, alloc);
        } else {
            uint8_t* tex = *(uint8_t* const*)(slots + 8);
            if (tex && *(uint64_t*)(tex + 0xA0) != 0) g_texUpload(tex, dxCtx);
        }
    }
}
static void hk_UploadDraw(uint8_t* a1, uint8_t* desc)
{
    feat_seen(F_STAGING);
    uint8_t* mgr = (g_allocMgr && *g_allocMgr) ? *g_allocMgr : nullptr;
    void* alloc = mgr ? *(void**)(mgr + 0x10) : nullptr;
    if (!alloc) { o_UploadDraw(a1, desc); return; }
    void* dxCtx = *(void**)(a1 + 0x17B8);
    uint8_t* ib = *(uint8_t**)(desc + 0x30);
    if (ib) upload_verify_slot("UploadDrawIB", ib, 0x48u, 0x60u, dxCtx, alloc);
    const uint8_t* vbLayout = *(const uint8_t* const*)(desc + 0x38);
    const uint32_t numVb = *(const uint32_t*)(desc + 0x50);
    if (numVb) {
        const uint8_t* vbSlot = *(const uint8_t* const*)(desc + 0x58);
        const uint32_t activeMask = *(const uint32_t*)(vbLayout + 0x30);
        uint32_t bit = 1;
        for (uint32_t i = 0; i < numVb; ++i, vbSlot += 16) {
            if (activeMask & bit) upload_verify_slot("UploadDrawVB", *(uint8_t* const*)vbSlot, 0x40u, 0x58u, dxCtx, alloc);
            bit = (bit << 1) | (bit >> 31);
        }
    }
    const uint8_t* a20 = *(const uint8_t* const*)(desc + 0x20);
    hk_UploadSrb(a1, *(uint8_t**)(desc + 0x68), *(const uint32_t*)(a20 + 0x44));
    const uint8_t* a28 = *(const uint8_t* const*)(desc + 0x28);
    hk_UploadSrb(a1, *(uint8_t**)(desc + 0x78), *(const uint32_t*)(a28 + 0x44));
    const uint8_t* p80 = *(const uint8_t* const*)(desc + 0x80);
    if (p80) hk_UploadSrb(a1, *(uint8_t**)(p80 + 0x10), *(const uint32_t*)(*(const uint8_t* const*)p80 + 0x44));
    const uint8_t* p88 = *(const uint8_t* const*)(desc + 0x88);
    if (p88) {
        hk_UploadSrb(a1, *(uint8_t**)(p88 + 0x20), *(const uint32_t*)(*(const uint8_t* const*)p88 + 0x44));
        p88 = *(const uint8_t* const*)(desc + 0x88);
        hk_UploadSrb(a1, *(uint8_t**)(p88 + 0x28), *(const uint32_t*)(*(const uint8_t* const*)(p88 + 8) + 0x44));
    }
}

#endif  // VERIFY_EQUIVALENCE

static bool staging_setup(uint8_t* base)
{
    if (!g_res.ok[aob::T_STAGING] || g_res.im.base != base) { logf("staging_pool: %s - NOT hooked", g_res.why[aob::T_STAGING]); return false; }
    if (!prologue_ok(base, kHookDynBufMap) || !prologue_ok(base, kHookDynBufUpload) ||
        !prologue_ok(base, kHookVbMap) || !prologue_ok(base, kHookIbMap) ||
        !prologue_ok(base, kHookUploadDraw) || !prologue_ok(base, kHookUploadSrb)) {
        logf("staging_pool: Map/Upload signatures no longer match - NOT hooked");
        return false;
    }
    g_stagingPool.init();
    g_mapFrameIdx = (const uint32_t*)(base + g_res.mapFrameIdx);
    g_uploadFrameIdx = (const uint32_t*)(base + g_res.uploadFrameIdx);
    g_allocMgr = (uint8_t* const*)(base + g_res.allocMgr);
    g_stagingOff = g_res.stagingOff;
    g_d3dBufOff = g_res.d3dBufOff;
    g_mappedPtrOff = g_res.mappedPtrOff;
    g_texUpload = (PFN_TexUpload)(base + g_res.texUpload);

    o_DynBufMap = (PFN_DynBufMap)install_hook(base, kHookDynBufMap, (void*)&hk_DynBufMap);
    o_DynBufUpload = o_DynBufMap ? (PFN_DynBufUpload)install_hook(base, kHookDynBufUpload, (void*)&hk_DynBufUpload) : nullptr;
    o_VbMap = o_DynBufUpload ? (PFN_DynBufMap)install_hook(base, kHookVbMap, (void*)&hk_VbMap) : nullptr;
    o_IbMap = o_VbMap ? (PFN_DynBufMap)install_hook(base, kHookIbMap, (void*)&hk_IbMap) : nullptr;
    o_UploadDraw = o_IbMap ? (PFN_UploadDraw)install_hook(base, kHookUploadDraw, (void*)&hk_UploadDraw) : nullptr;
    o_UploadSrb = o_UploadDraw ? (PFN_UploadSrb)install_hook(base, kHookUploadSrb, (void*)&hk_UploadSrb) : nullptr;
    if (!o_UploadSrb) {
        if (o_DynBufMap) {
            feature_set(F_STAGING, false);
            g_feat[F_STAGING].installed = g_feat[F_STAGING].runtime = false;
        }
        return false;
    }
    feat_track(F_STAGING);
    logf("staging_pool: 6 hooks installed (DynBuf/VB/IB Map +0x%X/+0x%X/+0x%X, Upload +0x%X, Draw +0x%X, SRB +0x%X, TexUp +0x%X, "
         "staging+0x%X d3d+0x%X mapped+0x%X, padded 64B SLIST)",
         kHookDynBufMap.rva, kHookVbMap.rva, kHookIbMap.rva, kHookDynBufUpload.rva, kHookUploadDraw.rva, kHookUploadSrb.rva,
         g_res.texUpload, g_stagingOff, g_d3dBufOff, g_mappedPtrOff);
    return true;
}

static void staging_bind(const aob::Result& r)
{
    kHookDynBufMap.rva    = r.ok[aob::T_STAGING] ? r.dynBufMap : 0u;
    kHookDynBufUpload.rva = r.ok[aob::T_STAGING] ? r.dynBufUpload : 0u;
    kHookVbMap.rva        = r.ok[aob::T_STAGING] ? r.vbMap : 0u;
    kHookIbMap.rva        = r.ok[aob::T_STAGING] ? r.ibMap : 0u;
    kHookUploadDraw.rva   = r.ok[aob::T_STAGING] ? r.uploadDraw : 0u;
    kHookUploadSrb.rva    = r.ok[aob::T_STAGING] ? r.uploadSrb : 0u;
}
static bool staging_install(uint8_t* base, const CpuCaps&) { return staging_setup(base); }
static void staging_on_toggle(bool) { staging_pool_drain(); }
static bool staging_installed() { return o_UploadSrb != nullptr; }
#ifdef VERIFY_EQUIVALENCE
static FStats* staging_fstats() { return &g_vStaging; }
#endif
static void staging_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_STAGING]) logf("aob: staging Map +0x%X VB +0x%X IB +0x%X Upload +0x%X Draw +0x%X SRB +0x%X TexUp +0x%X mfIdx +0x%X ufIdx +0x%X allocMgr +0x%X off(st=+0x%X d3d=+0x%X map=+0x%X)",
                                   r.dynBufMap, r.vbMap, r.ibMap, r.dynBufUpload, r.uploadDraw, r.uploadSrb, r.texUpload, r.mapFrameIdx,
                                   r.uploadFrameIdx, r.allocMgr, r.stagingOff, r.d3dBufOff, r.mappedPtrOff);
}
static const FeatureOps kOps_Staging = {staging_bind, staging_install, nullptr, staging_on_toggle, "staging_pool", "staging", staging_installed, nullptr, staging_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , staging_fstats
#endif
};
