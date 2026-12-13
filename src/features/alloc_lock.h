#pragma once

// ------------------------------------------------------------------------------------------------
// alloc_lock: 5 hooks on AllocatorPool and AllocatorHeap (one feature, all switched together)
// ------------------------------------------------------------------------------------------------
static HookDef kHookAllocPoolRealloc = {"AllocatorPool.Reallocate", 0, 5, -1, 0, aob::P_ALLOC_POOL_REALLOC, F_ALLOC};
static HookDef kHookAllocPoolFree    = {"AllocatorPool.Free",       0, 9,  5, 9, aob::P_ALLOC_POOL_FREE,    F_ALLOC};
static HookDef kHookAllocHeapAlloc   = {"AllocatorHeap.Allocate",   0, 5, -1, 0, aob::P_ALLOC_HEAP_ALLOC,   F_ALLOC};
static HookDef kHookAllocHeapRealloc = {"AllocatorHeap.Reallocate", 0, 5, -1, 0, aob::P_ALLOC_HEAP_REALLOC, F_ALLOC};
static HookDef kHookAllocHeapFree    = {"AllocatorHeap.Free",       0, 9,  5, 9, aob::P_ALLOC_HEAP_FREE,    F_ALLOC};

typedef void* (*PFN_AllocRealloc)(void*, void*, size_t, size_t);
typedef void* (*PFN_AllocAlloc)(void*, size_t, size_t);
typedef void  (*PFN_AllocFree)(void*, void*);
static PFN_AllocRealloc o_AllocPoolRealloc, o_AllocHeapRealloc;
static PFN_AllocAlloc   o_AllocHeapAlloc;
static PFN_AllocFree    o_AllocPoolFree, o_AllocHeapFree;

#ifndef VERIFY_EQUIVALENCE

static void* hk_AllocPoolRealloc(void* a1, void* a2, size_t a3, size_t a4) { feat_seen(F_ALLOC); return allocopt::pool_realloc((uint8_t*)a1, a2, a3, a4); }
static void  hk_AllocPoolFree(void* a1, void* a2) { feat_seen(F_ALLOC); allocopt::pool_free_impl((uint8_t*)a1, a2); }
static void* hk_AllocHeapAlloc(void* a1, size_t a2, size_t a3)
{
    feat_seen(F_ALLOC);
    void* r = allocopt::heap_try_direct_alloc((uint8_t*)a1, a2, a3);
    return r ? r : o_AllocHeapAlloc(a1, a2, a3);
}
static void* hk_AllocHeapRealloc(void* a1, void* a2, size_t a3, size_t a4) { feat_seen(F_ALLOC); return allocopt::heap_realloc((uint8_t*)a1, a2, a3, a4); }
static void  hk_AllocHeapFree(void* a1, void* a2) { feat_seen(F_ALLOC); allocopt::heap_free_impl((uint8_t*)a1, a2); }

#else  // VERIFY_EQUIVALENCE

static FStats g_vAlloc;

// alloc_lock VERIFY paths: run the original allocator so game behavior is unchanged, while verifying structural invariants
// (block header alignment, 0xFFFF direct tag, slab bounds, size header consistency). Negative test bit: 128.
static void* hk_AllocPoolRealloc(void* a1, void* a2, size_t a3, size_t a4)
{
    feat_seen(F_ALLOC);
    const long long idx = g_vAlloc.calls.fetch_add(1, std::memory_order_relaxed);
    void* r = o_AllocPoolRealloc(a1, a2, a3, a4);
    if (r && fin_verify(g_vAlloc, idx)) {
        const uint8_t* base = (const uint8_t*)a1;
        bool alignOk = ((uintptr_t)r & 7) == 0;
        if (a4 >= 8 && (a4 & (a4 - 1)) == 0) alignOk = alignOk && (((uintptr_t)r & (a4 - 1)) == 0);
        bool poolOk = true;
        if (base) {
            EnterCriticalSection((CRITICAL_SECTION*)(base + 344));
            const uint8_t* chunks = *(const uint8_t* const*)(base + 272);
            const uint32_t maxChunks = *(const uint32_t*)(base + 304);
            for (uint32_t i = 0; i < maxChunks && chunks; ++i) {
                const uint8_t* cb = *(const uint8_t* const*)(chunks + 48ull * i + 16);
                if (cb && (uintptr_t)((const uint8_t*)r - cb) < 0x4000u) {
                    const uintptr_t pAddr = (uintptr_t)r & ~(uintptr_t)0x3FFu;
                    const uint32_t blkSz = *(const uint32_t*)(pAddr + 0x10);
                    const uint32_t v5 = *(const uint32_t*)(pAddr + 0x1C);
                    poolOk = (v5 == i) && (((uintptr_t)r & 0x3FFu) >= sizeof(void*) * 5) && (blkSz >= a3);
                    break;
                }
            }
            LeaveCriticalSection((CRITICAL_SECTION*)(base + 344));
        }
        bool ok = alignOk && poolOk;
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 128) ok = false;
#endif
        g_vAlloc.verified.fetch_add(1, std::memory_order_relaxed);
        if (!ok) { if (fin_fail(g_vAlloc)) logf("VERIFY MISMATCH alloc_lock (PoolRealloc: ptr=%p req=%zu align=%zu)", r, a3, a4); }
        else g_vAlloc.ok.fetch_add(1, std::memory_order_relaxed);
    }
    return r;
}
static void hk_AllocPoolFree(void* a1, void* a2)
{
    feat_seen(F_ALLOC);
    const long long idx = g_vAlloc.calls.fetch_add(1, std::memory_order_relaxed);
    if (a1 && a2 && fin_verify(g_vAlloc, idx)) {
        const uint8_t* base = (const uint8_t*)a1;
        bool inPool = false, ok = true;
        EnterCriticalSection((CRITICAL_SECTION*)(base + 344));
        const uint8_t* chunks = *(const uint8_t* const*)(base + 272);
        const uint32_t maxChunks = *(const uint32_t*)(base + 304);
        for (uint32_t i = 0; i < maxChunks && chunks; ++i) {
            const uint8_t* cb = *(const uint8_t* const*)(chunks + 48ull * i + 16);
            if (cb && (uintptr_t)((const uint8_t*)a2 - cb) < 0x4000u) {
                inPool = true;
                const uintptr_t pAddr = (uintptr_t)a2 & ~(uintptr_t)0x3FFu;
                const uint32_t v5 = *(const uint32_t*)(pAddr + 0x1C);
                const bool shouldBeHeap = ((uintptr_t)a2 & 0x3FFu) < sizeof(void*) * 5;
                ok = (v5 == i) && !shouldBeHeap;
                break;
            }
        }
        LeaveCriticalSection((CRITICAL_SECTION*)(base + 344));
        (void)inPool;
        g_vAlloc.verified.fetch_add(1, std::memory_order_relaxed);
        if (!ok) {
            if (fin_fail(g_vAlloc)) logf("VERIFY MISMATCH alloc_lock (PoolFree: pointer %p invalid pool block)", a2);
        } else {
            g_vAlloc.ok.fetch_add(1, std::memory_order_relaxed);
        }
    }
    o_AllocPoolFree(a1, a2);
}
static void* hk_AllocHeapAlloc(void* a1, size_t a2, size_t a3)
{
    feat_seen(F_ALLOC);
    const long long idx = g_vAlloc.calls.fetch_add(1, std::memory_order_relaxed);
    void* r = o_AllocHeapAlloc(a1, a2, a3);
    if (r && fin_verify(g_vAlloc, idx)) {
        const uint8_t* base = (const uint8_t*)a1;
        const size_t v3 = a2 < a3 ? a3 : a2, v6 = (v3 + 7) & ~(size_t)7;
        const size_t s0 = *(const size_t*)(base + 80), s1 = *(const size_t*)(base + 88);
        const size_t maxSlab = s0 > s1 ? s0 : s1;
        const uint16_t tag = *(const uint16_t*)((const uint8_t*)r - 16);
        bool ok = !(maxSlab > 0 && v6 + 1024 > maxSlab && tag != 0xFFFFu);
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 128) ok = false;
#endif
        g_vAlloc.verified.fetch_add(1, std::memory_order_relaxed);
        if (!ok) { if (fin_fail(g_vAlloc)) logf("VERIFY MISMATCH alloc_lock (HeapAlloc: large req %zu did not get 0xFFFF tag, got %04X)", v6, tag); }
        else g_vAlloc.ok.fetch_add(1, std::memory_order_relaxed);
    }
    return r;
}
static void* hk_AllocHeapRealloc(void* a1, void* a2, size_t a3, size_t a4)
{
    feat_seen(F_ALLOC);
    const long long idx = g_vAlloc.calls.fetch_add(1, std::memory_order_relaxed);
    void* r = o_AllocHeapRealloc(a1, a2, a3, a4);
    if (r && fin_verify(g_vAlloc, idx)) {
        const uint8_t* base = (const uint8_t*)a1;
        const uint16_t tag = *(const uint16_t*)((const uint8_t*)r - 16);
        const size_t endOff = *(const size_t*)((const uint8_t*)r - 32);
        const size_t usedOff = *(const size_t*)((const uint8_t*)r - 24);
        const size_t blkSz = endOff >= usedOff ? (endOff - usedOff) : 0;
        bool alignOk = ((uintptr_t)r & 7) == 0;
        if (a4 >= 8 && (a4 & (a4 - 1)) == 0) alignOk = alignOk && (((uintptr_t)r & (a4 - 1)) == 0);
        bool tagOk = (tag == 0xFFFFu);
        if (!tagOk && base) {
            EnterCriticalSection((CRITICAL_SECTION*)(base + 96));
            tagOk = (tag < *(const uint32_t*)(base + 40));
            LeaveCriticalSection((CRITICAL_SECTION*)(base + 96));
        }
        const bool sizeOk = (tag == 0xFFFFu) ? (*(const uintptr_t*)((const uint8_t*)r - 64) != 0) : (blkSz >= a3);
        bool ok = alignOk && tagOk && sizeOk;
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 128) ok = false;
#endif
        g_vAlloc.verified.fetch_add(1, std::memory_order_relaxed);
        if (!ok) { if (fin_fail(g_vAlloc)) logf("VERIFY MISMATCH alloc_lock (HeapRealloc: ptr=%p req=%zu blk=%zu tag=%04X)", r, a3, blkSz, tag); }
        else g_vAlloc.ok.fetch_add(1, std::memory_order_relaxed);
    }
    return r;
}
static void hk_AllocHeapFree(void* a1, void* a2)
{
    feat_seen(F_ALLOC);
    const long long idx = g_vAlloc.calls.fetch_add(1, std::memory_order_relaxed);
    if (a1 && a2 && fin_verify(g_vAlloc, idx)) {
        const uint8_t* base = (const uint8_t*)a1;
        const uint16_t tag = *(const uint16_t*)((const uint8_t*)a2 - 16);
        bool ok = true;
        if (tag == 0xFFFFu) {
            EnterCriticalSection((CRITICAL_SECTION*)(base + 96));
            ok = *(const uint32_t*)(base + 40) < 0xFFFFu;
            LeaveCriticalSection((CRITICAL_SECTION*)(base + 96));
        }
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 128) ok = false;
#endif
        g_vAlloc.verified.fetch_add(1, std::memory_order_relaxed);
        if (!ok) { if (fin_fail(g_vAlloc)) logf("VERIFY MISMATCH alloc_lock (HeapFree: >=65535 slabs)"); }
        else g_vAlloc.ok.fetch_add(1, std::memory_order_relaxed);
    }
    o_AllocHeapFree(a1, a2);
}

#endif  // VERIFY_EQUIVALENCE

static bool alloc_setup(uint8_t* base)
{
    if (!g_res.ok[aob::T_ALLOC] || g_res.im.base != base) { logf("alloc_lock: %s - NOT hooked", g_res.why[aob::T_ALLOC]); return false; }
    HookDef* defs[5] = {&kHookAllocPoolRealloc, &kHookAllocPoolFree, &kHookAllocHeapAlloc, &kHookAllocHeapRealloc, &kHookAllocHeapFree};
    void* dets[5] = {(void*)&hk_AllocPoolRealloc, (void*)&hk_AllocPoolFree, (void*)&hk_AllocHeapAlloc, (void*)&hk_AllocHeapRealloc, (void*)&hk_AllocHeapFree};
    for (int i = 0; i < 5; ++i)
        if (!prologue_ok(base, *defs[i])) { logf("alloc_lock: %s no longer matches its signature - NOT hooked", defs[i]->name); return false; }
    void* tr[5] = {};
    for (int i = 0; i < 5; ++i) {
        tr[i] = install_hook(base, *defs[i], dets[i]);
        if (!tr[i]) {
            feature_set(F_ALLOC, false);
            g_feat[F_ALLOC].installed = g_feat[F_ALLOC].runtime = false;
            return false;
        }
    }
    o_AllocPoolRealloc = (PFN_AllocRealloc)tr[0];
    o_AllocPoolFree    = (PFN_AllocFree)tr[1];
    o_AllocHeapAlloc   = (PFN_AllocAlloc)tr[2];
    o_AllocHeapRealloc = (PFN_AllocRealloc)tr[3];
    o_AllocHeapFree    = (PFN_AllocFree)tr[4];
    feat_track(F_ALLOC);
    logf("alloc_lock: 5 hooks installed (Pool Realloc/Free + Heap Alloc/Realloc/Free CS scope shortened)");
    return true;
}

static void alloc_bind(const aob::Result& r)
{
    kHookAllocPoolRealloc.rva = r.ok[aob::T_ALLOC] ? r.allocPoolRealloc : 0u;
    kHookAllocPoolFree.rva    = r.ok[aob::T_ALLOC] ? r.allocPoolFree : 0u;
    kHookAllocHeapAlloc.rva   = r.ok[aob::T_ALLOC] ? r.allocHeapAlloc : 0u;
    kHookAllocHeapRealloc.rva = r.ok[aob::T_ALLOC] ? r.allocHeapRealloc : 0u;
    kHookAllocHeapFree.rva    = r.ok[aob::T_ALLOC] ? r.allocHeapFree : 0u;
}
static bool alloc_install(uint8_t* base, const CpuCaps&) { return alloc_setup(base); }
static bool alloc_installed() { return o_AllocHeapFree != nullptr; }
#ifdef VERIFY_EQUIVALENCE
static FStats* alloc_fstats() { return &g_vAlloc; }
#endif
static void alloc_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_ALLOC]) logf("aob: alloc_lock Pool(+0x%X / +0x%X) Heap(+0x%X / +0x%X / +0x%X)",
                                 r.allocPoolRealloc, r.allocPoolFree, r.allocHeapAlloc, r.allocHeapRealloc, r.allocHeapFree);
}
static const FeatureOps kOps_Alloc = {alloc_bind, alloc_install, nullptr, nullptr, "alloc_lock", "allocLock", alloc_installed, nullptr, alloc_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , alloc_fstats
#endif
};
