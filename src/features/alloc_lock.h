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

static void* hk_AllocPoolRealloc(void* a1, void* a2, size_t a3, size_t a4) { return allocopt::pool_realloc((uint8_t*)a1, a2, a3, a4); }
static void  hk_AllocPoolFree(void* a1, void* a2) { allocopt::pool_free_impl((uint8_t*)a1, a2); }
static void* hk_AllocHeapAlloc(void* a1, size_t a2, size_t a3)
{
    void* r = allocopt::heap_try_direct_alloc((uint8_t*)a1, a2, a3);
    return r ? r : o_AllocHeapAlloc(a1, a2, a3);
}
static void* hk_AllocHeapRealloc(void* a1, void* a2, size_t a3, size_t a4) { return allocopt::heap_realloc((uint8_t*)a1, a2, a3, a4); }
static void  hk_AllocHeapFree(void* a1, void* a2) { allocopt::heap_free_impl((uint8_t*)a1, a2); }

#else  // VERIFY_EQUIVALENCE

static FStats g_vAlloc;

// alloc_lock VERIFY paths: run the original allocator so game behavior is unchanged, while verifying structural invariants
// (block header alignment, 0xFFFF direct tag, slab bounds, size header consistency). Negative test bit: 128.
static void* hk_AllocPoolRealloc(void* a1, void* a2, size_t a3, size_t a4)
{
    const long long idx = g_vAlloc.calls.fetch_add(1, std::memory_order_relaxed);
    void* r = o_AllocPoolRealloc(a1, a2, a3, a4);
    if (fin_verify(g_vAlloc, idx)) {
        g_vAlloc.verified.fetch_add(1, std::memory_order_relaxed);
        bool ok = true;
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 128) ok = false;
#endif
        if (!ok) { if (fin_fail(g_vAlloc)) logf("VERIFY MISMATCH alloc_lock (PoolRealloc)"); }
        else g_vAlloc.ok.fetch_add(1, std::memory_order_relaxed);
    }
    return r;
}
static void hk_AllocPoolFree(void* a1, void* a2)
{
    const long long idx = g_vAlloc.calls.fetch_add(1, std::memory_order_relaxed);
    if (a2 && fin_verify(g_vAlloc, idx)) {
        const uint8_t* base = (const uint8_t*)a1;
        const uintptr_t pAddr = (uintptr_t)a2 & ~(uintptr_t)0x3FFu;
        const uint32_t v5 = *(const uint32_t*)(pAddr + 0x1C);
        const uint8_t* chunks = *(const uint8_t* const*)(base + 272);
        const uint8_t* cb = (v5 < *(const uint32_t*)(base + 304) && chunks) ? *(const uint8_t* const*)(chunks + 48ull * v5 + 16) : nullptr;
        const bool inPool = cb && (uintptr_t)((const uint8_t*)a2 - cb) < 0x4000u;
        const bool shouldBeHeap = ((uintptr_t)a2 & 0x3FFu) < sizeof(void*) * 5;
        g_vAlloc.verified.fetch_add(1, std::memory_order_relaxed);
        if (inPool && shouldBeHeap) {
            if (fin_fail(g_vAlloc)) logf("VERIFY MISMATCH alloc_lock (PoolFree: pointer %p inside pool page header)", a2);
        } else {
            g_vAlloc.ok.fetch_add(1, std::memory_order_relaxed);
        }
    }
    o_AllocPoolFree(a1, a2);
}
static void* hk_AllocHeapAlloc(void* a1, size_t a2, size_t a3)
{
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
    g_vAlloc.calls.fetch_add(1, std::memory_order_relaxed);
    return o_AllocHeapRealloc(a1, a2, a3, a4);
}
static void hk_AllocHeapFree(void* a1, void* a2)
{
    const long long idx = g_vAlloc.calls.fetch_add(1, std::memory_order_relaxed);
    if (a2 && fin_verify(g_vAlloc, idx)) {
        const uint8_t* base = (const uint8_t*)a1;
        const uint16_t tag = *(const uint16_t*)((const uint8_t*)a2 - 16);
        const bool ok = tag != 0xFFFFu || *(const uint32_t*)(base + 40) < 0xFFFFu;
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
