// v04_selftest.cpp - offline tests for v0.4.0 standalone Retail-City optimizations:
//   1) alloc_lock (AllocatorPool / AllocatorHeap CS scope reduction, ON/OFF interop, 8-thread stress, VERIFY checks)
//   2) posttick_skip_idle (Notifier.Link/Unlink active list, 5-family + 0xC3 classification, reentrant Link/Unlink,
//      audit-mismatch auto-fallback to lossless prefetch walk, ON/OFF toggle, VERIFY checks)
//   3) status_json (21 resolved, alloc_lock, posttick_skip_idle)
// Argument: bench (default) | retail
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include <vector>
#include <mutex>
#include <unordered_map>
#include <thread>
#include <atomic>
#include <algorithm>
#include <random>

__declspec(thread) static char g_tlsPad[0x40000];

static int g_fail;
static void check(bool ok, const char* fmt, ...)
{
    char b[600];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    printf("  %-114s %s\n", b, ok ? "ok" : "FAIL");
    if (!ok) ++g_fail;
}

static bool patch_iat_slot(uint8_t* base, uint32_t rva, void* fn)
{
    if (!rva) return false;
    void** slot = (void**)(base + rva);
    DWORD oldp = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &oldp)) return false;
    *slot = fn;
    VirtualProtect(slot, sizeof(void*), oldp, &oldp);
    return true;
}

static bool cs_held_by_me(const CRITICAL_SECTION* cs)
{
    return cs && cs->OwningThread == (HANDLE)(uintptr_t)GetCurrentThreadId() && cs->RecursionCount > 0;
}

// ---------------------------------------------------------------- Test 1: alloc_lock
struct TestParent {
    void** vt;
    std::mutex mu;
    std::unordered_map<void*, size_t> live;
    std::atomic<long long> allocCalls{0}, freeCalls{0};
    std::atomic<long long> allocWhileCsHeld{0}, freeWhileCsHeld{0};
};

__declspec(thread) static const CRITICAL_SECTION* g_watchCs = nullptr;
__declspec(thread) static bool g_recordCsCheck = false;

static void* tp_alloc(void* self, size_t size, size_t align)
{
    auto* tp = (TestParent*)self;
    tp->allocCalls.fetch_add(1, std::memory_order_relaxed);
    if (g_recordCsCheck && cs_held_by_me(g_watchCs)) tp->allocWhileCsHeld.fetch_add(1, std::memory_order_relaxed);
    const size_t a = align < 0x400 ? 0x400 : align;
    void* p = _aligned_malloc(size ? size : 16, a);
    if (p) {
        std::lock_guard<std::mutex> lk(tp->mu);
        tp->live[p] = size;
    }
    return p;
}
static void tp_free(void* self, void* ptr)
{
    if (!ptr) return;
    auto* tp = (TestParent*)self;
    tp->freeCalls.fetch_add(1, std::memory_order_relaxed);
    if (g_recordCsCheck && cs_held_by_me(g_watchCs)) tp->freeWhileCsHeld.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(tp->mu);
        tp->live.erase(ptr);
    }
    _aligned_free(ptr);
}
static size_t tp_getsize(void* self, const void* ptr)
{
    auto* tp = (TestParent*)self;
    std::lock_guard<std::mutex> lk(tp->mu);
    auto it = tp->live.find((void*)ptr);
    return it == tp->live.end() ? 0 : it->second;
}
static void* g_tpVt[10] = {nullptr, nullptr, (void*)&tp_alloc, nullptr, (void*)&tp_free, nullptr, nullptr, nullptr, nullptr, (void*)&tp_getsize};

struct AllocHeapObj {
    void** vt;              // +0
    void* parent;           // +8
    void* slabs;            // +16
    void* freeSlabs;        // +24
    void* order;            // +32
    uint32_t maxSlabs;      // +40
    uint32_t pad44;
    uint64_t totalSlab;     // +48
    uint64_t used;          // +56
    uint64_t peakUsed;      // +64
    uint32_t allocCount;    // +72
    uint32_t pad76;
    size_t initSlab;        // +80
    size_t growSlab;        // +88
    CRITICAL_SECTION cs;    // +96 (40 bytes)
    uint8_t tail[32];
};
static_assert(offsetof(AllocHeapObj, parent) == 8 && offsetof(AllocHeapObj, maxSlabs) == 40 &&
              offsetof(AllocHeapObj, used) == 56 && offsetof(AllocHeapObj, allocCount) == 72 &&
              offsetof(AllocHeapObj, initSlab) == 80 && offsetof(AllocHeapObj, cs) == 96, "heap layout");

struct AllocPoolObj {
    void** vt;              // +0
    uint64_t bins[16][2];   // +8 .. +263 (binOff in 1..31 indexes a1 + 8*binOff + 8)
    void* parent;           // +264
    void* chunks;           // +272
    void* activeChunks;     // +280
    void* freeChunks;       // +288
    void* unallocChunks;    // +296
    uint32_t maxChunks;     // +304
    uint32_t pad308;
    uint64_t totalChunk;    // +312
    uint64_t used;          // +320
    uint64_t peakUsed;      // +328
    uint64_t activePages;   // +336
    CRITICAL_SECTION cs;    // +344 (40 bytes)
    uint8_t tail[32];
};
static_assert(offsetof(AllocPoolObj, parent) == 264 && offsetof(AllocPoolObj, chunks) == 272 &&
              offsetof(AllocPoolObj, activeChunks) == 280 && offsetof(AllocPoolObj, unallocChunks) == 296 &&
              offsetof(AllocPoolObj, maxChunks) == 304 && offsetof(AllocPoolObj, used) == 320 &&
              offsetof(AllocPoolObj, cs) == 344, "pool layout");

static size_t synth_heap_getsize(void*, const void* p)
{
    if (!p) return 0;
    return *(const size_t*)((const uint8_t*)p - 32) - *(const size_t*)((const uint8_t*)p - 24);
}
static AllocHeapObj g_heap;
static AllocPoolObj g_pool;
static TestParent g_tpHeap, g_tpPool;
static uint8_t* g_base;

static void* heap_vt_alloc(void* a1, size_t sz, size_t al) { return ((PFN_AllocAlloc)(g_base + kHookAllocHeapAlloc.rva))(a1, sz, al); }
static void* heap_vt_realloc(void* a1, void* p, size_t sz, size_t al) { return ((PFN_AllocRealloc)(g_base + kHookAllocHeapRealloc.rva))(a1, p, sz, al); }
static void  heap_vt_free(void* a1, void* p) { ((PFN_AllocFree)(g_base + kHookAllocHeapFree.rva))(a1, p); }
static void* g_heapVt[10] = {nullptr, nullptr, (void*)&heap_vt_alloc, (void*)&heap_vt_realloc, (void*)&heap_vt_free, nullptr, nullptr, nullptr, nullptr, (void*)&synth_heap_getsize};

// Synthetic pool Alloc / GetSize forwarding to pool parent for non-pool blocks or carving test pool blocks
static size_t synth_pool_getsize(void* a1, const void* p)
{
    if (!p) return 0;
    const uint8_t* b = (const uint8_t*)a1;
    const uintptr_t pAddr = (uintptr_t)p & ~(uintptr_t)0x3FFu;
    const uint32_t v5 = *(const uint32_t*)(pAddr + 0x1C);
    const uint8_t* chunks = *(const uint8_t* const*)(b + 272);
    const uint8_t* cb = (v5 < *(const uint32_t*)(b + 304) && chunks) ? *(const uint8_t* const*)(chunks + 48ull * v5 + 16) : nullptr;
    if (cb && (uintptr_t)((const uint8_t*)p - cb) < 0x4000u) return *(const uint32_t*)(pAddr + 0x10);
    return tp_getsize(*(void**)(b + 264), p);
}
static void* synth_pool_alloc(void* a1, size_t sz, size_t al) { return tp_alloc(((AllocPoolObj*)a1)->parent, sz, al); }
static void* pool_vt_realloc(void* a1, void* p, size_t sz, size_t al) { return ((PFN_AllocRealloc)(g_base + kHookAllocPoolRealloc.rva))(a1, p, sz, al); }
static void  pool_vt_free(void* a1, void* p) { ((PFN_AllocFree)(g_base + kHookAllocPoolFree.rva))(a1, p); }
static void* g_poolVt[10] = {nullptr, nullptr, (void*)&synth_pool_alloc, (void*)&pool_vt_realloc, (void*)&pool_vt_free, nullptr, nullptr, nullptr, nullptr, (void*)&synth_pool_getsize};

struct ChunkDesc { uint64_t next, prev, cBase, freePages; uint64_t pad32; int freePageCount, pad44; };
static_assert(sizeof(ChunkDesc) == 48, "chunk desc 48B");

static void test_alloc_lock(uint8_t* base)
{
    printf("\n== alloc_lock (AllocatorPool / AllocatorHeap)\n");
    g_cfg.allocLock = 1;
    g_feat[F_ALLOC].requested = 1;
    g_base = base;
    g_tpHeap.vt = g_tpVt;
    g_tpPool.vt = g_tpVt;
    memset(&g_heap, 0, sizeof(g_heap));
    g_heap.vt = g_heapVt;
    g_heap.parent = &g_tpHeap;
    g_heap.initSlab = 65536;
    g_heap.growSlab = 65536;
    InitializeCriticalSection(&g_heap.cs);

    memset(&g_pool, 0, sizeof(g_pool));
    g_pool.vt = g_poolVt;
    g_pool.parent = &g_tpPool;
    for (int i = 0; i < 16; ++i) { g_pool.bins[i][0] = g_pool.bins[i][1] = (uint64_t)&g_pool.bins[i][0]; }
    uint64_t activeHead[2] = {(uint64_t)activeHead, (uint64_t)activeHead};
    ChunkDesc chunks[4] = {};
    g_pool.chunks = chunks;
    g_pool.activeChunks = activeHead;
    g_pool.maxChunks = 4;
    InitializeCriticalSection(&g_pool.cs);

    const bool okSetup = alloc_setup(base);
    check(okSetup && g_feat[F_ALLOC].installed && g_feat[F_ALLOC].runtime && g_feat[F_ALLOC].on.load() == 1,
          "alloc_setup(base): 5 hooks installed, runtime=true, on=1");

    // SIZE_MAX wraparound guard in heap_try_direct_alloc
    {
        const long long allocs0 = g_tpHeap.allocCalls.load();
        void* w1 = allocopt::heap_try_direct_alloc((uint8_t*)&g_heap, SIZE_MAX, 16);
        void* w2 = allocopt::heap_try_direct_alloc((uint8_t*)&g_heap, SIZE_MAX - 8, 16);
        check(w1 == nullptr && w2 == nullptr && g_tpHeap.allocCalls.load() == allocs0,
              "heap_try_direct_alloc rejects SIZE_MAX wraparound without calling parent Alloc");
    }
    g_watchCs = &g_heap.cs;
    g_recordCsCheck = true;
    const long long beforeLive = (long long)g_tpHeap.live.size();
    void* big = heap_vt_alloc(&g_heap, 70000, 64);
    const bool bigAligned = big && (((uintptr_t)big & 63) == 0);
    const uint16_t bigTag = big ? *(const uint16_t*)((const uint8_t*)big - 16) : 0;
#ifndef VERIFY_EQUIVALENCE
    const size_t bigSz = synth_heap_getsize(&g_heap, big);
    check(big && bigAligned && bigTag == 0xFFFFu && bigSz == 70000,
          "HeapAlloc direct path (>maxSlab-1024): aligned=%d tag=0x%04X sz=%zu", bigAligned, bigTag, bigSz);
#else
    check(big && bigAligned && bigTag == 0xFFFFu,
          "HeapAlloc direct path (>maxSlab-1024, verify runs original): aligned=%d tag=0x%04X", bigAligned, bigTag);
#endif
    if (big) memset(big, 0xA5, 4096);
    void* big2 = heap_vt_realloc(&g_heap, big, 90000, 64);
    bool keepPattern = big2 != nullptr;
#ifndef VERIFY_EQUIVALENCE
    for (size_t i = 0; keepPattern && i < 4096; ++i) keepPattern = ((uint8_t*)big2)[i] == 0xA5;
#endif
    void* shrink = heap_vt_realloc(&g_heap, big2, 66000, 32);
#ifndef VERIFY_EQUIVALENCE
    for (size_t i = 0; keepPattern && i < 4096; ++i) keepPattern = ((uint8_t*)shrink)[i] == 0xA5;
#endif
    void* zeroR = heap_vt_realloc(&g_heap, shrink, 0, 16);
    check(keepPattern && zeroR == nullptr && (long long)g_tpHeap.live.size() == beforeLive,
          "HeapRealloc direct grow->shrink->0 freed all direct blocks cleanly (live=%zu)", g_tpHeap.live.size());
#ifndef VERIFY_EQUIVALENCE
    check(g_tpHeap.allocWhileCsHeld.load() == 0 && g_tpHeap.freeWhileCsHeld.load() == 0,
          "perf build: parent Alloc/Free called outside Heap CS (allocCs=%lld freeCs=%lld)",
          g_tpHeap.allocWhileCsHeld.load(), g_tpHeap.freeWhileCsHeld.load());
#endif
    // Slab -> slab realloc preserves payload under BOTH perf & verify (original SlabAlloc sets [p-32])
    g_recordCsCheck = false;
    void* slab1 = heap_vt_alloc(&g_heap, 4096, 32);
    if (slab1) memset(slab1, 0x7B, 1024);
    void* slab2 = heap_vt_realloc(&g_heap, slab1, 1024, 32);
    bool keepSm = slab2 != nullptr;
    for (size_t i = 0; keepSm && i < 1024; ++i) keepSm = ((uint8_t*)slab2)[i] == 0x7B;
    heap_vt_free(&g_heap, slab2);
    check(keepSm && g_heap.used == 0, "HeapRealloc slab->slab shrink preserved bytes and freed cleanly");

    // 2) Cross-toggle interop (ON -> OFF, OFF -> ON) + slab free outside CS
    g_recordCsCheck = false;
    void* onDirect = heap_vt_alloc(&g_heap, 72000, 32);
    void* onSlab1  = heap_vt_alloc(&g_heap, 40000, 16);   // forces slab 0 creation
    void* onSlab2  = heap_vt_alloc(&g_heap, 40000, 16);   // forces slab 1 creation (since 40000*2 > 65536)
    if (onDirect) memset(onDirect, 0x3C, 512);
    if (onSlab1)  memset(onSlab1, 0x5A, 512);
    check(feature_set(F_ALLOC, false) == 1 && g_feat[F_ALLOC].on.load() == 0, "runtime OFF: alloc_lock disabled");
    heap_vt_free(&g_heap, onDirect);
    heap_vt_free(&g_heap, onSlab1);
    void* offDirect = heap_vt_alloc(&g_heap, 72000, 32);
    void* offSlab   = heap_vt_alloc(&g_heap, 2048, 16);
    check(feature_set(F_ALLOC, true) == 1 && g_feat[F_ALLOC].on.load() == 1, "runtime ON: alloc_lock re-enabled");
    g_tpHeap.freeWhileCsHeld.store(0);
    g_recordCsCheck = true;
    heap_vt_free(&g_heap, onSlab2);
    heap_vt_free(&g_heap, offDirect);
    heap_vt_free(&g_heap, offSlab);
    g_recordCsCheck = false;
    check(g_heap.used == 0, "cross-toggle ON<->OFF alloc/free: heap.used == 0 (%llu)", (unsigned long long)g_heap.used);
#ifndef VERIFY_EQUIVALENCE
    check(g_tpHeap.freeWhileCsHeld.load() == 0, "perf build: deferred slab/direct frees ran outside Heap CS (held=%lld)",
          g_tpHeap.freeWhileCsHeld.load());
#endif

    // 3) Pool Reallocate (grow/shrink/0) + synthetic 16KB chunk empty reclaim outside Pool CS
    g_watchCs = &g_pool.cs;
    g_tpPool.allocWhileCsHeld.store(0);
    g_tpPool.freeWhileCsHeld.store(0);
    g_recordCsCheck = true;
    void* np = synth_pool_alloc(&g_pool, 256, 16);
    memset(np, 0x7E, 256);
    void* np2 = pool_vt_realloc(&g_pool, np, 512, 16);
    bool poolOk = np2 != nullptr;
    for (int i = 0; poolOk && i < 256; ++i) poolOk = ((uint8_t*)np2)[i] == 0x7E;
    pool_vt_free(&g_pool, np2);

    // Build synthetic 16 KB pool chunk (index 0, 15 empty pages + 1 active page with 1 live 64B block)
    uint8_t* chunkMem = (uint8_t*)tp_alloc(&g_tpPool, 0x4000, 0x400);
    memset(chunkMem, 0, 0x4000);
    uint8_t* page = chunkMem;   // 0x400-aligned
    uint64_t binHead[2] = {(uint64_t)page, (uint64_t)page};
    *(uint64_t*)(page + 0x00) = (uint64_t)binHead;
    *(uint64_t*)(page + 0x08) = (uint64_t)binHead;
    *(uint32_t*)(page + 0x10) = 64;     // blkSize
    *(int*)(page + 0x14) = 14;          // freeCount (14 of 15 free -> 1 free makes page empty)
    *(int*)(page + 0x18) = 15;          // maxBlocks
    *(uint32_t*)(page + 0x1C) = 0;      // chunk index 0
    void* blk = page + 0x40;
    chunks[0].next = activeHead[0]; chunks[0].prev = (uint64_t)activeHead;
    *(uint64_t*)(activeHead[0] + 8) = (uint64_t)&chunks[0];
    activeHead[0] = (uint64_t)&chunks[0];
    chunks[0].cBase = (uint64_t)chunkMem;
    chunks[0].freePageCount = 15;       // 1 more empty page -> 16 -> entire chunk reclaimed
    g_pool.totalChunk = 0x4000;
    g_pool.used = 64;
    const long long freesBeforeChunk = g_tpPool.freeCalls.load();
    pool_vt_free(&g_pool, blk);
    g_recordCsCheck = false;
    check(poolOk && g_pool.used == 0 && g_pool.totalChunk == 0 && g_tpPool.freeCalls.load() == freesBeforeChunk + 1 && g_tpPool.live.empty(),
          "Pool Realloc + synthetic 16KB chunk empty reclaim freed parent outside lock (live=%zu)", g_tpPool.live.size());
#ifndef VERIFY_EQUIVALENCE
    check(g_tpPool.allocWhileCsHeld.load() == 0 && g_tpPool.freeWhileCsHeld.load() == 0,
          "perf build: Pool parent calls outside Pool CS (allocCs=%lld freeCs=%lld)",
          g_tpPool.allocWhileCsHeld.load(), g_tpPool.freeWhileCsHeld.load());
#endif

    // 3b) Normal AllocatorPool bin alloc/free (non-reclaim page reuse) + 8-thread Pool + live toggle stress
    {
        struct RealPoolEnv {
            AllocPoolObj pool;
            TestParent tp;
            uint64_t binHeads[32][2];
            uint64_t activeHead[2];
            ChunkDesc chunks[4];
            uint8_t* chunkMem[4];
        };
        static RealPoolEnv* s_rp = nullptr;
        auto rp_init_chunk = [](RealPoolEnv* e, uint32_t ci) {
            uint8_t* mem = (uint8_t*)_aligned_malloc(0x4000, 0x400);
            memset(mem, 0, 0x4000);
            e->chunkMem[ci] = mem;
            e->chunks[ci] = {};
            e->chunks[ci].cBase = (uint64_t)mem;
            e->chunks[ci].freePageCount = 15;   // page 0 pinned so normal page empties never reclaim chunk mid-stress
            uint64_t prevPage = 0;
            for (int p = 15; p >= 1; --p) {
                uint8_t* pg = mem + 0x400 * p;
                *(uint64_t*)(pg + 0x08) = prevPage;
                prevPage = (uint64_t)pg;
            }
            e->chunks[ci].freePages = prevPage;
            e->chunks[ci].next = e->activeHead[0];
            e->chunks[ci].prev = (uint64_t)e->activeHead;
            *(uint64_t*)(e->activeHead[0] + 8) = (uint64_t)&e->chunks[ci];
            e->activeHead[0] = (uint64_t)&e->chunks[ci];
            e->pool.totalChunk += 0x4000;
        };
        auto rp_alloc = +[](void* a1, size_t sz, size_t al) -> void* {
            auto* e = s_rp;
            if (sz == 0) sz = 1;
            if (sz > 128 || al > 64) return tp_alloc(e->pool.parent, sz, al);
            EnterCriticalSection(&e->pool.cs);
            const uint32_t blkSz = 64;
            const uint32_t binOff = 15;   // (((64 - 1) >> 2) & ~1u) + 1
            uint64_t* head = (uint64_t*)(uintptr_t)e->binHeads[binOff];
            if ((uint64_t*)head[0] == head) {
                uint8_t* pg = nullptr;
                for (uint32_t ci = 0; ci < 4; ++ci) {
                    if (e->chunks[ci].cBase && e->chunks[ci].freePages) {
                        pg = (uint8_t*)(uintptr_t)e->chunks[ci].freePages;
                        e->chunks[ci].freePages = *(uint64_t*)(pg + 0x08);
                        e->chunks[ci].freePageCount--;
                        *(uint32_t*)(pg + 0x10) = blkSz;
                        *(int*)(pg + 0x14) = 15;
                        *(int*)(pg + 0x18) = 15;
                        *(uint32_t*)(pg + 0x1C) = ci;
                        uint64_t fl = 0;
                        for (int b = 14; b >= 0; --b) {
                            uint8_t* blk = pg + 0x40 + b * 64;
                            *(uint64_t*)blk = fl;
                            fl = (uint64_t)blk;
                        }
                        *(uint64_t*)(pg + 0x20) = fl;
                        *(uint64_t*)(pg + 0x00) = (uint64_t)head;
                        *(uint64_t*)(pg + 0x08) = head[1];
                        *(uint64_t*)head[1] = (uint64_t)pg;
                        head[1] = (uint64_t)pg;
                        break;
                    }
                }
                if (!pg) {
                    LeaveCriticalSection(&e->pool.cs);
                    return tp_alloc(e->pool.parent, sz, al);
                }
            }
            uint8_t* pg = (uint8_t*)(uintptr_t)head[0];
            uint8_t* blk = (uint8_t*)(uintptr_t)*(uint64_t*)(pg + 0x20);
            *(uint64_t*)(pg + 0x20) = *(uint64_t*)blk;
            const int rem = --(*(int*)(pg + 0x14));
            e->pool.used += blkSz;
            if (rem == 0) {
                uint64_t* v4 = (uint64_t*)pg;
                *(uint64_t*)(v4[0] + 8) = v4[1];
                *(uint64_t*)v4[1] = v4[0];
                v4[0] = v4[1] = (uint64_t)pg;
            }
            LeaveCriticalSection(&e->pool.cs);
            return blk;
        };
        auto rp_getsize = +[](void* a1, const void* p) -> size_t {
            if (!p) return 0;
            auto* e = s_rp;
            const uintptr_t pAddr = (uintptr_t)p & ~(uintptr_t)0x3FFu;
            for (uint32_t ci = 0; ci < 4; ++ci) {
                const uint8_t* cb = (const uint8_t*)(uintptr_t)e->chunks[ci].cBase;
                if (cb && (uintptr_t)((const uint8_t*)p - cb) < 0x4000u) return *(const uint32_t*)(pAddr + 0x10);
            }
            return tp_getsize(((AllocPoolObj*)a1)->parent, p);
        };
        static void* s_rpVt[10] = {nullptr, nullptr, (void*)rp_alloc, (void*)&pool_vt_realloc, (void*)&pool_vt_free, nullptr, nullptr, nullptr, nullptr, (void*)rp_getsize};

        RealPoolEnv rp = {};
        s_rp = &rp;
        rp.tp.vt = g_tpVt;
        rp.pool.vt = s_rpVt;
        rp.pool.parent = &rp.tp;
        for (int i = 0; i < 32; ++i) {
            rp.binHeads[i][0] = rp.binHeads[i][1] = (uint64_t)&rp.binHeads[i][0];
            *(uint64_t*)((uint8_t*)&rp.pool + 8 + 8 * i) = (uint64_t)&rp.binHeads[i][0];
        }
        rp.activeHead[0] = rp.activeHead[1] = (uint64_t)rp.activeHead;
        rp.pool.chunks = rp.chunks;
        rp.pool.activeChunks = rp.activeHead;
        rp.pool.maxChunks = 4;
        InitializeCriticalSection(&rp.pool.cs);
        for (uint32_t ci = 0; ci < 4; ++ci) rp_init_chunk(&rp, ci);

        // Allocate all 15 blocks on page 1 (unlinks page from bin), free 1 (re-links page into bin, chunk NOT reclaimed),
        // then free remaining 14 (page becomes empty, freePageCount=15 < 16 -> chunk NOT reclaimed).
        void* blks[15] = {};
        for (int i = 0; i < 15; ++i) blks[i] = rp_alloc(&rp.pool, 64, 16);
        const uint64_t tcBefore = rp.pool.totalChunk;
        pool_vt_free(&rp.pool, blks[0]);   // v7 == 0 -> re-links page into binHeads[15]
        const bool relinked = (uint64_t*)rp.binHeads[15][0] != rp.binHeads[15] && rp.pool.used == 14 * 64 && rp.pool.totalChunk == tcBefore;
        for (int i = 1; i < 15; ++i) pool_vt_free(&rp.pool, blks[i]);
        const bool pageEmptied = (uint64_t*)rp.binHeads[15][0] == rp.binHeads[15] && rp.pool.used == 0 && rp.chunks[0].freePageCount == 15 && rp.pool.totalChunk == tcBefore;
        check(relinked && pageEmptied, "AllocatorPool normal bin free (re-link on v7==0 + page empty without chunk reclaim) ok");

        // 8-thread Pool alloc/realloc/free + live ON/OFF stress (mix of 64B pool blocks and >128B parent blocks)
        std::atomic<bool> stopPoolTog{false}, badPoolPat{false};
        std::thread poolToggler([&] {
            bool st = true;
            for (int i = 0; !stopPoolTog.load(std::memory_order_relaxed); ++i) {
                st = !st; feature_set(F_ALLOC, st);
                if ((i & 7) == 0) Sleep(1);
            }
            feature_set(F_ALLOC, true);
        });
        std::vector<std::thread> pWorkers;
        for (int tid = 0; tid < 8; ++tid) {
            pWorkers.emplace_back([&, tid] {
                std::mt19937 rng(2000 + tid);
                std::vector<std::pair<void*, uint8_t>> held;
                for (int it = 0; it < 300; ++it) {
                    if (held.size() < 5 && (rng() & 3) != 0) {
                        const size_t sz = (rng() & 1) ? 64u : (200u + (rng() % 512u));
                        const uint8_t tag = (uint8_t)((tid * 13 + it) & 0xFF);
                        void* p = rp_alloc(&rp.pool, sz, 16);
                        if (p) { memset(p, tag, 32); held.push_back({p, tag}); }
                    } else if (!held.empty()) {
                        size_t idx = rng() % held.size();
                        void* p = held[idx].first; uint8_t tag = held[idx].second;
                        for (int k = 0; k < 32; ++k) if (((uint8_t*)p)[k] != tag) badPoolPat.store(true);
                        if ((rng() & 3) == 0) {
                            void* q = pool_vt_realloc(&rp.pool, p, (rng() & 1) ? 64u : 256u, 16);
                            if (q) { for (int k = 0; k < 32; ++k) if (((uint8_t*)q)[k] != tag) badPoolPat.store(true); held[idx].first = q; }
                        } else {
                            pool_vt_free(&rp.pool, p);
                            held.erase(held.begin() + idx);
                        }
                    }
                }
                for (auto& kv : held) pool_vt_free(&rp.pool, kv.first);
            });
        }
        for (auto& w : pWorkers) w.join();
        stopPoolTog.store(true);
        poolToggler.join();
        check(!badPoolPat.load() && rp.pool.used == 0 && rp.tp.live.empty(),
              "8-thread AllocatorPool + concurrent ON/OFF stress (2400 ops): 0 corruption, pool.used == 0, parent live == 0");
        for (uint32_t ci = 0; ci < 4; ++ci) if (rp.chunks[ci].cBase) _aligned_free((void*)(uintptr_t)rp.chunks[ci].cBase);
        DeleteCriticalSection(&rp.pool.cs);
        s_rp = nullptr;
    }

    // 4) 8-thread concurrency + live toggle stress on AllocatorHeap
    std::atomic<bool> stopToggle{false}, badPattern{false};
    std::thread toggler([&] {
        bool state = true;
        for (int i = 0; !stopToggle.load(std::memory_order_relaxed); ++i) {
            state = !state;
            feature_set(F_ALLOC, state);
            if ((i & 7) == 0) Sleep(1);
        }
        feature_set(F_ALLOC, true);
    });
    std::vector<std::thread> workers;
    for (int tid = 0; tid < 8; ++tid) {
        workers.emplace_back([&, tid] {
            std::mt19937 rng(1000 + tid);
            std::vector<std::pair<void*, uint8_t>> held;
            for (int iter = 0; iter < 400; ++iter) {
                if (held.size() < 6 && (rng() & 3) != 0) {
                    const size_t sz = (rng() & 1) ? (66000 + (rng() % 20000)) : (128 + (rng() % 8192));
                    const uint8_t tag = (uint8_t)((tid + iter) & 0xFF);
                    void* p = heap_vt_alloc(&g_heap, sz, 16);
                    if (p) { memset(p, tag, 64); held.push_back({p, tag}); }
                } else if (!held.empty()) {
                    size_t idx = rng() % held.size();
                    void* p = held[idx].first;
                    uint8_t tag = held[idx].second;
                    for (int k = 0; k < 64; ++k) if (((uint8_t*)p)[k] != tag) badPattern.store(true);
                    if ((rng() & 3) == 0 && *(const uint16_t*)((const uint8_t*)p - 16) != 0xFFFFu) {
                        void* q = heap_vt_realloc(&g_heap, p, 70000 + (rng() % 4096), 16);
                        if (q) { for (int k = 0; k < 64; ++k) if (((uint8_t*)q)[k] != tag) badPattern.store(true); held[idx].first = q; }
                    } else {
                        heap_vt_free(&g_heap, p);
                        held.erase(held.begin() + idx);
                    }
                }
            }
            for (auto& kv : held) heap_vt_free(&g_heap, kv.first);
        });
    }
    for (auto& w : workers) w.join();
    stopToggle.store(true);
    toggler.join();
    check(!badPattern.load() && g_heap.used == 0, "8-thread + concurrent ON/OFF stress (3200 ops): no corruption, heap.used == 0");

    // 5) Hook integrity check
    uint8_t* pAt = g_feat[F_ALLOC].patchAt[4];   // HeapFree
    const uint8_t saved = *pAt;
    DWORD oldp = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &oldp); *pAt ^= 0x55;
    const bool detected = !feat_intact(F_ALLOC) && strcmp(feat_state(F_ALLOC), "OVERWRITTEN") == 0;
    *pAt = saved;
    VirtualProtect(pAt, 1, oldp, &oldp);
    check(detected && feat_intact(F_ALLOC), "alloc_lock hook integrity detects overwrite -> OVERWRITTEN, restores");

#ifdef VERIFY_EQUIVALENCE
    const long long mm = g_vAlloc.mismatches.load();
    const long long okC = g_vAlloc.ok.load();
    g_finTestCorrupt = 128;
    void* badV = heap_vt_alloc(&g_heap, 70000, 16);
    const long long mmAfter = g_vAlloc.mismatches.load();
    g_finTestCorrupt = 0;
    heap_vt_free(&g_heap, badV);
    check(mm == 0 && okC > 0 && mmAfter > mm, "VERIFY alloc_lock: clean ok=%lld mismatches=%lld, negative corrupt caught (%lld)",
          okC, mm, mmAfter);
    g_vAlloc.mismatches.store(0);
    g_verifyFail.store(false);
#endif
}

// ---------------------------------------------------------------- Test 2: posttick_skip_idle
struct FakeNotifBlock {
    uint8_t pre[32];    // pre[12] = node - 20 (ConstantBuffer upload flag 0x4000)
    void** vtbl;        // node + 0
    void* prev;         // node + 8
    void* next;         // node + 16
    uint32_t id;        // node + 24
    uint32_t fl28;      // node + 28 (DynBuf / VB flag 0x11)
    uint32_t fl32;      // node + 32 (IB flag 0x11, exclude 0x40)
    uint8_t pad[24];
    uint32_t fl60;      // node + 60 (Texture flag 0x100010 / 0x2000)
    uint8_t tail[32];

    uint8_t* node() { return (uint8_t*)&vtbl; }
    void set_cb_flag(uint32_t v) { *(uint32_t*)(node() - 20) = v; }
};

static std::vector<std::pair<int, uint32_t>> g_ptCalls;
static uint8_t* g_unlinkMe = nullptr;
static FakeNotifBlock* g_linkMe = nullptr;
static bool g_toggleOffInWalk = false;
static PFN_NotifMut g_realHookedLink, g_realHookedUnlink;

__declspec(noinline) static void cb_tex_1(void* p) { g_ptCalls.push_back({1, *(uint32_t*)((uint8_t*)p + 24)}); }
__declspec(noinline) static void cb_tex_2(void* p) { g_ptCalls.push_back({2, *(uint32_t*)((uint8_t*)p + 24)}); }
__declspec(noinline) static void cb_buf_1(void* p) { g_ptCalls.push_back({1, *(uint32_t*)((uint8_t*)p + 24)}); }
__declspec(noinline) static void cb_vb_1(void* p)  { g_ptCalls.push_back({1, *(uint32_t*)((uint8_t*)p + 24)}); }
__declspec(noinline) static void cb_ib_1(void* p)  { g_ptCalls.push_back({1, *(uint32_t*)((uint8_t*)p + 24)}); }
__declspec(noinline) static void cb_cb_2(void* p)  { g_ptCalls.push_back({2, *(uint32_t*)((uint8_t*)p + 24)}); }
__declspec(noinline) static void cb_unk_1(void* p) { g_ptCalls.push_back({1, *(uint32_t*)((uint8_t*)p + 24)}); }
__declspec(noinline) static void cb_unk_2(void* p)
{
    uint8_t* nd = (uint8_t*)p;
    g_ptCalls.push_back({2, *(uint32_t*)(nd + 24)});
    if (g_toggleOffInWalk) { g_toggleOffInWalk = false; feature_set(F_PTSKIP, false); }
    if (g_unlinkMe) { uint8_t* u = g_unlinkMe; g_unlinkMe = nullptr; g_realHookedUnlink(u); }
    if (g_linkMe)   { uint8_t* l = g_linkMe->node(); g_linkMe = nullptr; g_realHookedLink(l); }
}

// Executable 1-byte RET (0xC3) on an executable page so *(uint8_t*)fn == 0xC3 matches regardless of debug/thunk build
static uint8_t* g_codePage;
static uint8_t* g_retStub;

typedef uint64_t (*PFN_Thunk)();
static uint8_t* emit(uint8_t* p, std::initializer_list<uint8_t> b) { for (uint8_t x : b) *p++ = x; return p; }
static uint8_t* emit64(uint8_t* p, uint64_t v) { memcpy(p, &v, 8); return p + 8; }
static uint8_t* build_landing(uint8_t* p)
{
    p = emit(p, {0x48, 0xB8}); p = emit64(p, 0x2222222222222222ull);
    p = emit(p, {0x48, 0x31, 0xE8, 0x48, 0x09, 0xD8});
    p = emit(p, {0x48, 0x83, 0xC4, 0x28, 0x5D, 0x5B, 0xC3});
    return p;
}
static uint8_t* build_entry(uint8_t* p, const void* site)
{
    p = emit(p, {0x53, 0x55, 0x48, 0x83, 0xEC, 0x28});
    p = emit(p, {0x48, 0xBB}); p = emit64(p, 0x1111111111111111ull);
    p = emit(p, {0x48, 0xBD}); p = emit64(p, 0x2222222222222222ull);
    p = emit(p, {0xFF, 0x25, 0, 0, 0, 0}); p = emit64(p, (uint64_t)site);
    return p;
}

static bool pt_need_case(void* f1, void* f2, uint32_t fl28, uint32_t fl32, uint32_t fl60, uint32_t flCb, bool expA, bool expB)
{
    void* vt[3] = {nullptr, f1, f2};
    FakeNotifBlock b = {};
    b.vtbl = vt; b.fl28 = fl28; b.fl32 = fl32; b.fl60 = fl60; b.set_cb_flag(flCb);
    bool gotA = false, gotB = false;
    pt_node_need(b.node(), &gotA, &gotB);
    return gotA == expA && gotB == expB;
}

static void test_pt_skip(uint8_t* base)
{
    printf("\n== posttick_skip_idle (Notifier.Link/Unlink active list)\n");
    g_cfg.posttick = 1; g_cfg.ptDist = 4; g_cfg.ptLines = 2; g_cfg.ptSkipIdle = 1;
    g_feat[F_POSTTICK].requested = 1; g_feat[F_PTSKIP].requested = 1;
    g_codePage = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    g_retStub = g_codePage;
    *g_retStub = 0xC3;
    uint8_t* landing = g_codePage + 16;
    uint8_t* p = build_landing(landing);
    check(posttick_setup(base, landing) == 3, "posttick_setup(base): 3 loop sites patched");
    PFN_Thunk thA = (PFN_Thunk)p; p = build_entry(p, base + kSiteA.rva);
    PFN_Thunk thC = (PFN_Thunk)p; p = build_entry(p, base + kSiteC.rva);
    PFN_Thunk thB = (PFN_Thunk)p; p = build_entry(p, base + kSiteB.rva);
    FlushInstructionCache(GetCurrentProcess(), g_codePage, 4096);

    // Regression: base + g_res.notifCs is zeroed/uninitialized at DllMain; pt_skip_setup & early feature_set must NOT touch it.
    memset(base + g_res.notifCs, 0, sizeof(CRITICAL_SECTION));
    const bool okPtSetup = pt_skip_setup(base) && g_feat[F_PTSKIP].installed && g_feat[F_PTSKIP].on.load() == 1;
    const bool okEarlyToggle = feature_set(F_PTSKIP, false) == 1 && g_feat[F_PTSKIP].on.load() == 0 &&
                               feature_set(F_PTSKIP, true) == 1 && g_feat[F_PTSKIP].on.load() == 1;
    check(okPtSetup && okEarlyToggle,
          "pt_skip_setup + early feature_set safe while g_notifCs is all-zero (DllMain pre-CRT regression)");
    InitializeCriticalSection((CRITICAL_SECTION*)(base + g_res.notifCs));

    // 2a) Unit matrix for pt_node_need against resolved target RVAs on the mapped exe
    bool mat = true;
    mat &= pt_need_case(base + g_res.fnTexMap, (void*)&cb_tex_2, 0, 0, 0,          0, false, false);
    mat &= pt_need_case(base + g_res.fnTexMap, (void*)&cb_tex_2, 0, 0, 0x100010u,  0, true,  true);
    mat &= pt_need_case(base + g_res.fnTexMap, (void*)&cb_tex_2, 0, 0, 0x2000u,    0, true,  false);
    mat &= pt_need_case(base + g_res.fnTexMap, g_retStub,        0, 0, 0x100010u,  0, false, true);
    mat &= pt_need_case(base + g_res.fnBufMap[0], g_retStub,     0,    0, 0, 0, false, false);
    mat &= pt_need_case(base + g_res.fnBufMap[0], g_retStub,     0x01, 0, 0, 0, false, true);
    mat &= pt_need_case(base + g_res.fnBufMap[1], (void*)&cb_tex_2, 0x10, 0, 0, 0, true, true);
    mat &= pt_need_case(base + g_res.fnIbMap, g_retStub,         0, 0,    0, 0, false, false);
    mat &= pt_need_case(base + g_res.fnIbMap, g_retStub,         0, 0x11, 0, 0, false, true);
    mat &= pt_need_case(base + g_res.fnIbMap, g_retStub,         0, 0x51, 0, 0, false, false);   // bit 0x40 excludes IB
    mat &= pt_need_case(g_retStub, base + g_res.fnCbUpload,      0, 0, 0, 0,      false, false);
    mat &= pt_need_case(g_retStub, base + g_res.fnCbUpload,      0, 0, 0, 0x4000, true,  false);
    mat &= pt_need_case(g_retStub, g_retStub,                    0, 0, 0, 0,      false, false);
    mat &= pt_need_case((void*)&cb_unk_1, (void*)&cb_unk_2,      0, 0, 0, 0,      true,  true);    // unknown kept active
    check(mat, "pt_node_need(): Texture/DynBuf/VB/IB/CB/0xC3/unknown truth table matches 14/14");

    // 2b) End-to-end Link/Unlink + walk with safe test callbacks (none starts with 0xC3)
    void *svTex = g_ptFnTexMap, *svB0 = g_ptFnBufMap[0], *svB1 = g_ptFnBufMap[1], *svIb = g_ptFnIbMap, *svCb = g_ptFnCbUpload;
    g_ptFnTexMap    = (void*)&cb_tex_1;
    g_ptFnBufMap[0] = (void*)&cb_buf_1;
    g_ptFnBufMap[1] = (void*)&cb_vb_1;
    g_ptFnIbMap     = (void*)&cb_ib_1;
    g_ptFnCbUpload  = (void*)&cb_cb_2;

    void* vtTex[3] = {nullptr, (void*)&cb_tex_1, (void*)&cb_tex_2};
    void* vtBuf[3] = {nullptr, (void*)&cb_buf_1, g_retStub};
    void* vtVb[3]  = {nullptr, (void*)&cb_vb_1,  g_retStub};
    void* vtIb[3]  = {nullptr, (void*)&cb_ib_1,  g_retStub};
    void* vtCb[3]  = {nullptr, g_retStub,        (void*)&cb_cb_2};
    void* vtUnk[3] = {nullptr, (void*)&cb_unk_1, (void*)&cb_unk_2};
    void* vtNul[3] = {nullptr, g_retStub,        g_retStub};

    g_realHookedLink   = (PFN_NotifMut)(base + g_res.notifLink);
    g_realHookedUnlink = (PFN_NotifMut)(base + g_res.notifUnlink);
    *g_ntHead = nullptr;

    std::vector<FakeNotifBlock> nodes(200);
    std::vector<uint32_t> expA, expB;
    for (uint32_t i = 0; i < 200; ++i) {
        FakeNotifBlock& n = nodes[i];
        memset(&n, 0, sizeof(n));
        n.id = i;
        if (i == 5) { n.vtbl = vtUnk; expA.push_back(i); expB.push_back(i); }
        else if (i == 17 || i == 42) { n.vtbl = vtTex; n.fl60 = 0x100010u; expA.push_back(i); expB.push_back(i); }
        else if (i == 29) { n.vtbl = vtTex; n.fl60 = 0x2000u; expA.push_back(i); }
        else if (i == 63) { n.vtbl = vtBuf; n.fl28 = 0x01u; expB.push_back(i); }
        else if (i == 81) { n.vtbl = vtVb;  n.fl28 = 0x10u; expB.push_back(i); }
        else if (i == 95) { n.vtbl = vtIb;  n.fl32 = 0x11u; expB.push_back(i); }
        else if (i == 99) { n.vtbl = vtIb;  n.fl32 = 0x51u; }   // IB bit 0x40 idle -> skipped
        else if (i == 120) { n.vtbl = vtCb; n.set_cb_flag(0x4000u); expA.push_back(i); }
        else if ((i % 3) == 0) { n.vtbl = vtTex; }
        else if ((i % 3) == 1) { n.vtbl = vtIb; }
        else { n.vtbl = vtNul; }
        g_realHookedLink(n.node());
    }

    auto run_walk = [&](PFN_Thunk th) {
        EnterCriticalSection(g_notifCs);
        const uint64_t r = th();
        LeaveCriticalSection(g_notifCs);
        return r;
    };
    g_ptCalls.clear(); const uint64_t rA = run_walk(thA);
    std::vector<uint32_t> gotA; for (auto& c : g_ptCalls) if (c.first == 2) gotA.push_back(c.second);
    g_ptCalls.clear(); const uint64_t rB = run_walk(thB);
    std::vector<uint32_t> gotB; for (auto& c : g_ptCalls) if (c.first == 1) gotB.push_back(c.second);
    g_ptCalls.clear(); const uint64_t rC = run_walk(thC);
    std::vector<uint32_t> gotC; for (auto& c : g_ptCalls) if (c.first == 2) gotC.push_back(c.second);
    std::sort(gotA.begin(), gotA.end()); std::sort(gotB.begin(), gotB.end()); std::sort(gotC.begin(), gotC.end());
#ifdef VERIFY_EQUIVALENCE
    // VERIFY build runs lossless_walk over all non-nullsub callbacks while auditing active lists
    check(rA == 0 && rB == 0 && rC == 0 && g_vPtSkip.ok.load() >= 3 && g_vPtSkip.mismatches.load() == 0,
          "VERIFY walks A/B/C: regs ok, active-list audits=%lld mismatches=%lld", g_vPtSkip.ok.load(), g_vPtSkip.mismatches.load());
#else
    check(rA == 0 && rB == 0 && rC == 0 && gotA == expA && gotB == expB && gotC == expA && g_nt.skipWalks.load() == 3,
          "perf walks A/B/C: skipped %zu idle, called exact active sets (A=%zu B=%zu, walks=%lld)",
          nodes.size() - expA.size(), gotA.size(), gotB.size(), g_nt.skipWalks.load());
#endif

    // Test Unlink removing 2 active nodes
    g_realHookedUnlink(nodes[42].node());
    g_realHookedUnlink(nodes[63].node());
    expA.erase(std::find(expA.begin(), expA.end(), 42u));
    expB.erase(std::find(expB.begin(), expB.end(), 63u));
    g_ptCalls.clear(); run_walk(thA);
    gotA.clear(); for (auto& c : g_ptCalls) gotA.push_back(c.second);
    std::sort(gotA.begin(), gotA.end());
#ifndef VERIFY_EQUIVALENCE
    check(gotA == expA, "perf walk after Unlink(42,63): unlinked active nodes no longer called (A=%zu)", gotA.size());
#else
    check(g_vPtSkip.mismatches.load() == 0, "VERIFY walk after Unlink(42,63): audit intact (mismatches=0)");
#endif

    // Test reentrant Unlink(17) and Link(newNode) triggered by callback during walk A
    FakeNotifBlock reentNode = {};
    reentNode.id = 200; reentNode.vtbl = vtCb; reentNode.set_cb_flag(0x4000u);
    g_unlinkMe = nodes[17].node();
    g_linkMe = &reentNode;
    g_ptCalls.clear(); run_walk(thA);
    g_unlinkMe = nullptr; g_linkMe = nullptr;
    expA.erase(std::find(expA.begin(), expA.end(), 17u));
    expA.push_back(200u);
    g_ptCalls.clear(); run_walk(thA);
    gotA.clear(); for (auto& c : g_ptCalls) gotA.push_back(c.second);
    std::sort(gotA.begin(), gotA.end());
#ifndef VERIFY_EQUIVALENCE
    check(gotA == expA, "reentrant Link/Unlink inside callback: no UAF, next walk matches A=%zu", gotA.size());
#else
    check(g_vPtSkip.mismatches.load() == 0, "VERIFY reentrant Link/Unlink inside callback: audit intact (mismatches=0)");
#endif

    // Test OFF/ON runtime toggle
    check(feature_set(F_PTSKIP, false) == 1 && g_feat[F_PTSKIP].on.load() == 0, "runtime OFF: posttick_skip_idle disabled");
    g_ptCalls.clear(); run_walk(thB);
    const size_t fullBCalls = g_ptCalls.size();
    check(fullBCalls > expB.size(), "runtime OFF runs full lossless walk (%zu calls > %zu active)", fullBCalls, expB.size());
    check(feature_set(F_PTSKIP, true) == 1 && g_feat[F_PTSKIP].on.load() == 1, "runtime ON: posttick_skip_idle re-enabled");
    g_ptCalls.clear(); run_walk(thA);
    gotA.clear(); for (auto& c : g_ptCalls) if (c.first == 2) gotA.push_back(c.second);
    std::sort(gotA.begin(), gotA.end());
#ifndef VERIFY_EQUIVALENCE
    check(gotA == expA, "runtime ON: posttick_skip_idle active walk A matches exact set (%zu nodes)", gotA.size());
#else
    check(g_vPtSkip.mismatches.load() == 0, "VERIFY runtime ON: posttick_skip_idle audit clean (mismatches=0)");
#endif

    // Live OFF toggle + Unlink mid-walk: Unlink must still remove from activeA/B so re-enabling ON keeps audit clean
    {
        g_toggleOffInWalk = true;
        g_unlinkMe = nodes[29].node();
        g_ptCalls.clear(); run_walk(thA);
        g_toggleOffInWalk = false; g_unlinkMe = nullptr;
        expA.erase(std::find(expA.begin(), expA.end(), 29u));
        check(feature_set(F_PTSKIP, true) == 1, "re-enabled posttick_skip_idle after mid-walk OFF + Unlink(29)");
        g_ptSkipForceAudit = true;
        g_ptCalls.clear(); run_walk(thA);
        gotA.clear(); for (auto& c : g_ptCalls) if (c.first == 2) gotA.push_back(c.second);
        std::sort(gotA.begin(), gotA.end());
#ifndef VERIFY_EQUIVALENCE
        check(gotA == expA && g_nt.skipAuditFails.load() == 0, "mid-walk OFF + Unlink(29): node 29 removed, audit passes");
#else
        check(g_vPtSkip.mismatches.load() == 0 && g_nt.skipAuditFails.load() == 0, "VERIFY mid-walk OFF + Unlink(29): audit passes");
#endif
    }

    // Integrity check on Notifier.Link patch bytes
    {
        uint8_t* pAt = g_feat[F_PTSKIP].patchAt[0];
        const uint8_t saved = *pAt;
        DWORD oldp = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &oldp); *pAt ^= 0x5A;
        const bool det = !feat_intact(F_PTSKIP) && strcmp(feat_state(F_PTSKIP), "OVERWRITTEN") == 0;
        *pAt = saved;
        VirtualProtect(pAt, 1, oldp, &oldp);
        check(det && feat_intact(F_PTSKIP), "posttick_skip_idle hook integrity detects overwrite -> OVERWRITTEN, restores");
    }

    // Test stealth flag mutation caught by audit -> auto-fallback to lossless + 0 missed callbacks
    nodes[3].fl60 = 0x100010u;   // idle Texture becomes active without Notifier.Link!
    g_ptSkipForceAudit = true;
    g_ptCalls.clear(); run_walk(thA);
    bool calledStealth3 = false;
    for (auto& c : g_ptCalls) if (c.second == 3u) calledStealth3 = true;
    check(calledStealth3 && g_nt.skipAuditFails.load() >= 1 && g_skipFallback && g_feat[F_PTSKIP].on.load() == 0,
          "audit mismatch auto-fallback: node 3 not missed, skipAuditFails=%lld, fallback=%d, on=%d",
          g_nt.skipAuditFails.load(), (int)g_skipFallback, (int)g_feat[F_PTSKIP].on.load());
#ifdef VERIFY_EQUIVALENCE
    const long long ptMm = g_vPtSkip.mismatches.load();
    check(ptMm >= 1, "VERIFY caught stealth audit mismatch (mismatches=%lld)", ptMm);
    g_vPtSkip.mismatches.store(0);
    g_verifyFail.store(false);
#endif

    *g_ntHead = nullptr;
    g_ptFnTexMap = svTex; g_ptFnBufMap[0] = svB0; g_ptFnBufMap[1] = svB1; g_ptFnIbMap = svIb; g_ptFnCbUpload = svCb;
    VirtualFree(g_codePage, 0, MEM_RELEASE);
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    const wchar_t* path = argc > 1 && _stricmp(argv[1], "retail") == 0 ? swiftcast_retail_exe() : swiftcast_bench_exe();
    uint8_t* base = test_map_and_resolve(path, false, g_tlsPad, sizeof(g_tlsPad));
    if (!base) return 2;

    // Patch kernel32 EnterCriticalSection / LeaveCriticalSection IAT entries on the private CoW mapped exe
    const uint32_t enterIat = aob::rip_target(g_res.im, g_res.notifLink + 0x10, 2, 6);
    const uint32_t leaveIat = aob::rip_target(g_res.im, g_res.notifLink + 0x50, 3, 7);
    check(patch_iat_slot(base, enterIat, (void*)&EnterCriticalSection) &&
          patch_iat_slot(base, leaveIat, (void*)&LeaveCriticalSection),
          "patched Enter/LeaveCriticalSection IAT slots (+0x%X, +0x%X)", enterIat, leaveIat);

    test_alloc_lock(base);
    test_pt_skip(base);

    char js[12288]; status_json(js, sizeof(js));
    char wantRes[32]; snprintf(wantRes, sizeof(wantRes), "\"resolved\": %d", (int)aob::T_COUNT);
    check(strstr(js, wantRes) && strstr(js, "alloc_lock") && strstr(js, "posttick_skip_idle"),
          "status_json reports resolved=%d, alloc_lock, posttick_skip_idle", (int)aob::T_COUNT);

    printf("\nv04_selftest (%s %s): %s (%d failed checks)\n",
           argc > 1 && _stricmp(argv[1], "retail") == 0 ? "retail" : "bench", BUILD_KIND, g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
