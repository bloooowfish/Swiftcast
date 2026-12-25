// v05_selftest.cpp - offline tests for v0.5.0 optimizations:
//   1) worker_chain_wake (WakeAllThreads 1-wake + InnerThread.Run binary chain fan-out, Main SetEvent <= 1/batch,
//      8 worker threads over 100 x 64 batches, runtime OFF/ON, clean shutdown, hook integrity, VERIFY checks)
//   2) staging_pool (DynBuf.Map/Upload in-place reuse + lock-free SLIST_HEADER pool, multi-size + >64KB bypass,
//      8-thread concurrent Map + render Upload + live ON/OFF drain stress, hook integrity, VERIFY checks)
//   3) status_json (21 resolved, worker_chain_wake, staging_pool)
// Argument: bench (default) | retail
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <random>
#include <limits>
#include <array>
#include <cmath>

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

// ---------------------------------------------------------------- Test 1: worker_chain_wake
static std::atomic<long long> g_mockSetEvents{0};
static BOOL WINAPI mock_set_event(HANDLE h)
{
    g_mockSetEvents.fetch_add(1, std::memory_order_relaxed);
    return ::SetEvent(h);
}

struct TaskVtbl { void* pad0; void* runSingle; void* runList; };
struct TestJobList {
    std::atomic<int> cursor{0};
    int count = 0;
    uint64_t* items = nullptr;
};
struct TestPool {
    uint8_t data[128];
    void set_threads(uint8_t** arr, uint32_t n, HANDLE waitEv)
    {
        memset(data, 0, sizeof(data));
        *(uint8_t***)(data + 0x08) = arr;
        *(uint32_t*)(data + 0x10) = n;
        *(HANDLE*)(data + 0x40) = waitEv;
    }
};
struct TestWorker {
    uint8_t data[128];
    void init(uint8_t* poolPtr, HANDLE ev)
    {
        memset(data, 0, sizeof(data));
        *(uint8_t**)(data + 0x28) = poolPtr;
        *(volatile uint8_t*)(data + 0x34) = 0;
        *(volatile uint8_t*)(data + 0x35) = 0;
        *(volatile LONG*)(data + 0x38) = 1;
        *(HANDLE*)(data + 0x40) = ev;
    }
};

static std::atomic<long long> g_jobsDone{0};
static void task_run_single(void* self, void* ctx)
{
    (void)ctx;
    uint64_t* slot = (uint64_t*)self;
    if (slot[1] != 0) *(std::atomic<long long>*)(uintptr_t)slot[1] += 1;
    g_jobsDone.fetch_add(1, std::memory_order_relaxed);
}
static void task_run_list_item(void* item, void* ctx, uint64_t val)
{
    (void)item; (void)ctx; (void)val;
    g_jobsDone.fetch_add(1, std::memory_order_relaxed);
}
static TaskVtbl g_taskVt = {nullptr, (void*)&task_run_single, (void*)&task_run_list_item};

static void* next_job_fn(uint64_t obj, uint64_t* cursor, uint64_t** itemOut, int* hasMore)
{
    (void)cursor;
    auto* jl = (TestJobList*)(uintptr_t)obj;
    int idx = jl->cursor.fetch_add(1, std::memory_order_relaxed);
    if (idx >= jl->count) { *hasMore = 0; *itemOut = nullptr; return nullptr; }
    *hasMore = (idx + 1 < jl->count) ? 1 : 0;
    static void* listDummyObj = &g_taskVt;
    *itemOut = &jl->items[idx];
    return &listDummyObj;
}

typedef void (*PFN_EnterInner)(uint8_t* worker);
static PFN_EnterInner make_inner_launcher(uint8_t* innerPlus56)
{
    uint8_t* p = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!p) return nullptr;
    // push rsi ; sub rsp, 0x40 ; mov rsi, rcx ; mov rax, innerPlus56 ; jmp rax
    p[0] = 0x56;
    p[1] = 0x48; p[2] = 0x83; p[3] = 0xEC; p[4] = 0x40;
    p[5] = 0x48; p[6] = 0x89; p[7] = 0xCE;
    p[8] = 0x48; p[9] = 0xB8; memcpy(p + 10, &innerPlus56, 8);
    p[18] = 0xFF; p[19] = 0xE0;
    FlushInstructionCache(GetCurrentProcess(), p, 20);
    return (PFN_EnterInner)p;
}

static void test_chainwake(uint8_t* base)
{
    printf("\n== worker_chain_wake (JobPool.WakeAllThreads + InnerThread.Run fan-out)\n");
    g_cfg.chainWake = 1;
    g_feat[F_CHAINWAKE].requested = 1;

    // Patch WakeAllThreads' SetEvent IAT slot on the private CoW mapped exe so runtime OFF calls mock_set_event cleanly.
    const uint32_t setEvIat = aob::rip_target(g_res.im, g_res.wakeAll + 0x4E, 2, 6);
    check(patch_iat_slot(base, setEvIat, (void*)&mock_set_event), "patched WakeAllThreads SetEvent IAT (+0x%X)", setEvIat);

    const bool okSetup = chainwake_setup(base);
    check(okSetup && g_feat[F_CHAINWAKE].installed && g_feat[F_CHAINWAKE].runtime && g_feat[F_CHAINWAKE].on.load() == 1,
          "chainwake_setup(base): WakeAll + InnerRun loop patched, runtime=true, on=1");

    // Patch InnerThread.Run tail jump (+0x22C) to RET (0xC3) after chainwake_setup checked the untouched signature.
    uint8_t* tailAt = base + g_res.innerRun + 0x22C;
    const uint8_t retOp = 0xC3;
    check(patch_code(tailAt, &retOp, 1), "patched InnerThread.Run epilogue exit to RET (+0x22C)");

    PFN_EnterInner enterFn = make_inner_launcher(base + g_res.innerRun + 0x60);
    check(enterFn != nullptr, "allocated InnerThread.Run launcher stub");

    InitializeCriticalSection(g_ringCs);
    uint32_t* const rwTail = const_cast<uint32_t*>(g_ringTail);
    *g_ringHead = 0;
    *rwTail = 0;
    memset(g_ringBuf, 0, 152ull * 128ull);

    HANDLE poolEv = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    const int kWorkers = 8;
    TestWorker workers[kWorkers];
    uint8_t* workerPtrs[kWorkers];
    TestPool pool;
    pool.set_threads(workerPtrs, kWorkers, poolEv);
    for (int i = 0; i < kWorkers; ++i) {
        workers[i].init(pool.data, CreateEventW(nullptr, FALSE, FALSE, nullptr));
        workerPtrs[i] = workers[i].data;
    }

    std::thread th[kWorkers];
    for (int i = 0; i < kWorkers; ++i) th[i] = std::thread([&, i] { enterFn(workers[i].data); });

    // Wait until all 8 workers have parked in WaitForSingleObject (wakeCount == 0).
    for (int t = 0; t < 500; ++t) {
        int sleeping = 0;
        for (int i = 0; i < kWorkers; ++i) if (*(volatile LONG*)(workers[i].data + 0x38) == 0) ++sleeping;
        if (sleeping == kWorkers) break;
        Sleep(5);
    }

    auto wakeAll = (PFN_WakeAll)(base + g_res.wakeAll);
    HANDLE doneEv = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    auto run_batches = [&](int numBatches, bool waitIdleBetween, long long* outMainEv, long long* outChainEv, long long* outMockEv) {
        g_jobsDone.store(0);
        const long long m0 = g_chainMainEvents.load();
        const long long c0 = g_chainWorkerEvents.load();
        const long long k0 = g_mockSetEvents.load();
        uint64_t itemsBuf[64];
        for (int b = 0; b < numBatches; ++b) {
            if (waitIdleBetween) {
                for (int w = 0; w < 200; ++w) {
                    int slp = 0;
                    for (int i = 0; i < kWorkers; ++i) if (*(volatile LONG*)(workers[i].data + 0x38) == 0) ++slp;
                    if (slp == kWorkers) break;
                    Sleep(1);
                }
            }
            const long long doneBefore = g_jobsDone.load();
            ResetEvent(doneEv);
            if ((b & 1) == 0) {
                // JobList with 64 items
                TestJobList jl;
                jl.cursor.store(0); jl.count = 64; jl.items = itemsBuf;
                for (int i = 0; i < 64; ++i) itemsBuf[i] = (uint64_t)i;
                EnterCriticalSection(g_ringCs);
                uint32_t tail = *rwTail;
                uint64_t* slot = (uint64_t*)(g_ringBuf + 152ull * tail);
                memset(slot, 0, 152);
                slot[7] = (uint64_t)(uintptr_t)&next_job_fn;
                slot[8] = (uint64_t)(uintptr_t)&jl;
                slot[17] = (uint64_t)(uintptr_t)&doneEv;
                *rwTail = (tail + 1u) & 0x7Fu;
                LeaveCriticalSection(g_ringCs);
                wakeAll(pool.data);
                WaitForSingleObject(doneEv, 5000);
                while (g_jobsDone.load() < doneBefore + 64) Sleep(0);
            } else {
                // 64 individual inline task slots
                for (int i = 0; i < 64; ++i) {
                    EnterCriticalSection(g_ringCs);
                    while (((*rwTail + 1u) & 0x7Fu) == *g_ringHead) {
                        LeaveCriticalSection(g_ringCs);
                        wakeAll(pool.data);
                        Sleep(0);
                        EnterCriticalSection(g_ringCs);
                    }
                    uint32_t tail = *rwTail;
                    uint64_t* slot = (uint64_t*)(g_ringBuf + 152ull * tail);
                    memset(slot, 0, 152);
                    slot[0] = (uint64_t)(uintptr_t)&g_taskVt;
                    slot[1] = 0;
                    if (i == 63) slot[17] = (uint64_t)(uintptr_t)&doneEv;
                    *rwTail = (tail + 1u) & 0x7Fu;
                    LeaveCriticalSection(g_ringCs);
                }
                wakeAll(pool.data);
                WaitForSingleObject(doneEv, 5000);
                while (g_jobsDone.load() < doneBefore + 64) Sleep(0);
            }
        }
        *outMainEv = g_chainMainEvents.load() - m0;
        *outChainEv = g_chainWorkerEvents.load() - c0;
        *outMockEv = g_mockSetEvents.load() - k0;
    };

    // 1) 100 batches x 64 jobs with chain_wake ON
    long long mEv = 0, cEv = 0, kEv = 0;
    const long long sk0 = g_chainSkipScans.load();
    run_batches(100, true, &mEv, &cEv, &kEv);
    const long long skDelta = g_chainSkipScans.load() - sk0;
    check(g_jobsDone.load() == 6400 && mEv <= 100 && kEv == 0 && cEv > 0,
          "ON (100 batches x 64 jobs): done=%lld/6400 mainEv=%lld (<=1/batch) chainWakes=%lld skipScans=%lld origMock=%lld",
          g_jobsDone.load(), mEv, cEv, skDelta, kEv);

    // 1b) Rapid burst deadlock stress tests (2-thread & 16-thread pools)
    auto stress_pool = [&](int nThr, int nBatches, bool* outTimedOut, long long* outDone, long long* outSkip) {
        *outTimedOut = false;
        *outDone = 0;
        const long long s0 = g_chainSkipScans.load();
        std::vector<TestWorker> ws(nThr);
        std::vector<uint8_t*> wps(nThr);
        TestPool tp;
        HANDLE pEv = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        HANDLE dEv = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        tp.set_threads(wps.data(), (uint32_t)nThr, pEv);
        for (int i = 0; i < nThr; ++i) {
            ws[i].init(tp.data, CreateEventW(nullptr, FALSE, FALSE, nullptr));
            wps[i] = ws[i].data;
        }
        *g_ringHead = 0; *rwTail = 0;
        g_jobsDone.store(0);
        std::vector<std::thread> ths;
        for (int i = 0; i < nThr; ++i) ths.emplace_back([&, i] { enterFn(ws[i].data); });
        for (int t = 0; t < 200; ++t) {
            int slp = 0;
            for (int i = 0; i < nThr; ++i) if (*(volatile LONG*)(ws[i].data + 0x38) == 0) ++slp;
            if (slp == nThr) break;
            Sleep(1);
        }
        uint64_t itemsBuf[64];
        for (int b = 0; b < nBatches; ++b) {
            const long long db = g_jobsDone.load();
            ResetEvent(dEv);
            TestJobList jl;
            jl.cursor.store(0); jl.count = 64; jl.items = itemsBuf;
            for (int i = 0; i < 64; ++i) itemsBuf[i] = (uint64_t)i;
            EnterCriticalSection(g_ringCs);
            uint32_t tail = *rwTail;
            uint64_t* slot = (uint64_t*)(g_ringBuf + 152ull * tail);
            memset(slot, 0, 152);
            slot[7] = (uint64_t)(uintptr_t)&next_job_fn;
            slot[8] = (uint64_t)(uintptr_t)&jl;
            slot[17] = (uint64_t)(uintptr_t)&dEv;
            *rwTail = (tail + 1u) & 0x7Fu;
            LeaveCriticalSection(g_ringCs);
            wakeAll(tp.data);
            if (WaitForSingleObject(dEv, 5000) != WAIT_OBJECT_0) { *outTimedOut = true; break; }
            DWORD t0 = GetTickCount();
            while (g_jobsDone.load() < db + 64) {
                if (GetTickCount() - t0 > 5000) { *outTimedOut = true; break; }
                Sleep(0);
            }
            if (*outTimedOut) break;
        }
        for (int i = 0; i < nThr; ++i) *(volatile uint8_t*)(ws[i].data + 0x34) = 1;
        for (int i = 0; i < nThr; ++i) {
            InterlockedExchangeAdd((volatile LONG*)(ws[i].data + 0x38), 1);
            ::SetEvent(*(HANDLE*)(ws[i].data + 0x40));
        }
        for (auto& tt : ths) tt.join();
        for (int i = 0; i < nThr; ++i) CloseHandle(*(HANDLE*)(ws[i].data + 0x40));
        CloseHandle(dEv);
        CloseHandle(pEv);
        *outDone = g_jobsDone.load();
        *outSkip = g_chainSkipScans.load() - s0;
    };
    bool to2 = false, to16 = false;
    long long d2 = 0, d16 = 0, sk2 = 0, sk16 = 0;
    stress_pool(2, 60, &to2, &d2, &sk2);
    stress_pool(16, 60, &to16, &d16, &sk16);
    check(!to2 && d2 == 60 * 64 && !to16 && d16 == 60 * 64 && (skDelta + sk2 + sk16) > 0,
          "C-C2 stress 2-thr(%lld/%d) & 16-thr(%lld/%d) deadlock-free, skipScans total=%lld",
          d2, 60 * 64, d16, 60 * 64, skDelta + sk2 + sk16);
    // Reset ring before continuing on 8-worker pool
    *g_ringHead = 0; *rwTail = 0;

    // 2) Runtime OFF -> original WakeAllThreads runs, mock_set_event fires, no chain wakes
    check(feature_set(F_CHAINWAKE, false) == 1 && g_feat[F_CHAINWAKE].on.load() == 0, "runtime OFF: worker_chain_wake disabled");
    run_batches(20, true, &mEv, &cEv, &kEv);
    check(g_jobsDone.load() == 1280 && mEv == 0 && cEv == 0 && kEv > 20,
          "OFF (20 batches x 64 jobs): done=%lld/1280 origMock=%lld mainEv=%lld chainWakes=%lld",
          g_jobsDone.load(), kEv, mEv, cEv);

    // 3) Live runtime ON/OFF toggle while batches are executing
    std::atomic<bool> stopTog{false};
    std::thread tog([&] {
        bool on = true;
        while (!stopTog.load(std::memory_order_relaxed)) {
            feature_set(F_CHAINWAKE, on);
            on = !on;
            Sleep(2);
        }
    });
    run_batches(40, false, &mEv, &cEv, &kEv);
    stopTog.store(true);
    tog.join();
    feature_set(F_CHAINWAKE, true);
    check(g_jobsDone.load() == 2560, "concurrent live toggle (40 batches x 64 jobs): done=%lld/2560", g_jobsDone.load());

#ifdef VERIFY_EQUIVALENCE
    const long long cwCalls = g_vChainWake.calls.load();
    const long long cwOk = g_vChainWake.ok.load();
    const long long cwMm0 = g_vChainWake.mismatches.load();
    g_finTestCorrupt = 512;
    wakeAll(pool.data);
    g_finTestCorrupt = 0;
    const long long cwMm1 = g_vChainWake.mismatches.load();
    check(cwCalls > 0 && cwOk == cwCalls && cwMm0 == 0 && cwMm1 > cwMm0,
          "VERIFY worker_chain_wake: clean ok=%lld/%lld mm=%lld, negative corrupt caught (%lld)",
          cwOk, cwCalls, cwMm0, cwMm1);
    g_vChainWake.mismatches.store(0);
    g_verifyFail.store(false);
#endif

    // Clean worker shutdown (all 8 threads exit InnerThread.Run cleanly via real epilogue)
    for (int i = 0; i < kWorkers; ++i) *(volatile uint8_t*)(workers[i].data + 0x34) = 1;
    // Wake every sleeping worker explicitly (same as game shutdown loop)
    for (int i = 0; i < kWorkers; ++i) {
        InterlockedExchangeAdd((volatile LONG*)(workers[i].data + 0x38), 1);
        ::SetEvent(*(HANDLE*)(workers[i].data + 0x40));
    }
    for (int i = 0; i < kWorkers; ++i) th[i].join();
    check(true, "all 8 worker threads exited InnerThread.Run epilogue cleanly");

    CloseHandle(doneEv);
    CloseHandle(poolEv);
    for (int i = 0; i < kWorkers; ++i) CloseHandle(*(HANDLE*)(workers[i].data + 0x40));
    VirtualFree((void*)enterFn, 0, MEM_RELEASE);
    DeleteCriticalSection(g_ringCs);

    // Hook integrity check on InnerRun loop patch
    uint8_t* pAt = g_feat[F_CHAINWAKE].patchAt[1];
    const uint8_t saved = *pAt;
    DWORD oldp = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &oldp); *pAt ^= 0x5A;
    const bool det = !feat_intact(F_CHAINWAKE) && strcmp(feat_state(F_CHAINWAKE), "OVERWRITTEN") == 0;
    *pAt = saved;
    VirtualProtect(pAt, 1, oldp, &oldp);
    check(det && feat_intact(F_CHAINWAKE), "worker_chain_wake hook integrity detects overwrite -> OVERWRITTEN, restores");
}

// ---------------------------------------------------------------- Test 2: staging_pool
struct FakeHybridAlloc {
    void** vt;
    uint8_t pad8[0x88];
    uint8_t poolArea[360];   // at +0x90: +272 chunks, +304 maxChunks = 0 (forces slab/direct header path in hybrid_safe_getsize)
    std::mutex mu;
    std::unordered_map<void*, size_t> blocks;
    std::atomic<long long> liveAllocs{0}, totalAllocs{0}, totalFrees{0};
};
static FakeHybridAlloc g_hybrid;

static void* hybrid_alloc(void* self, size_t sz, size_t align)
{
    (void)align;
    auto* h = (FakeHybridAlloc*)self;
    h->totalAllocs.fetch_add(1, std::memory_order_relaxed);
    h->liveAllocs.fetch_add(1, std::memory_order_relaxed);
    const size_t cap = sz < 64 ? 64 : ((sz + 15) & ~(size_t)15);
    uint8_t* raw = (uint8_t*)_aligned_malloc(64 + cap, 16);
    if (!raw) return nullptr;
    uint8_t* user = raw + 64;
    *(uint64_t*)(user - 32) = (uint64_t)cap;
    *(uint64_t*)(user - 24) = 0;
    *(uint16_t*)(user - 16) = (cap > 65536u) ? 0xFFFFu : 0x0001u;
    *(void**)(user - 48) = raw;
    {
        std::lock_guard<std::mutex> lk(h->mu);
        h->blocks[user] = cap;
    }
    return user;
}
static void hybrid_free(void* self, void* ptr)
{
    if (!ptr) return;
    auto* h = (FakeHybridAlloc*)self;
    h->totalFrees.fetch_add(1, std::memory_order_relaxed);
    h->liveAllocs.fetch_sub(1, std::memory_order_relaxed);
    void* raw = *(void**)((const uint8_t*)ptr - 48);
    {
        std::lock_guard<std::mutex> lk(h->mu);
        h->blocks.erase(ptr);
    }
    _aligned_free(raw);
}
static size_t hybrid_getsize(void* self, const void* ptr)
{
    if (!ptr) return 0;
    auto* h = (FakeHybridAlloc*)self;
    std::lock_guard<std::mutex> lk(h->mu);
    auto it = h->blocks.find((void*)ptr);
    return it == h->blocks.end() ? 0 : it->second;
}
static void* g_hybridVt[10] = {nullptr, nullptr, (void*)&hybrid_alloc, nullptr, (void*)&hybrid_free, nullptr, nullptr, nullptr, nullptr, (void*)&hybrid_getsize};

struct FakeAllocMgr { uint8_t pad[0x10]; void* alloc; };
static FakeAllocMgr g_fakeMgr;

static std::atomic<long long> g_uploads{0}, g_uploadBadAlign{0}, g_texUploads{0};
static void mock_update_subresource(void* ctx, void* res, uint32_t sub, const void* box, const void* data, uint32_t rp, uint32_t dp)
{
    (void)ctx; (void)res; (void)sub; (void)box; (void)rp; (void)dp;
    if (((uintptr_t)data & 15) != 0) g_uploadBadAlign.fetch_add(1, std::memory_order_relaxed);
    g_uploads.fetch_add(1, std::memory_order_relaxed);
}
static void mock_tex_upload(uint8_t* tex, void* dxCtx)
{
    (void)tex; (void)dxCtx;
    g_texUploads.fetch_add(1, std::memory_order_relaxed);
}
struct FakeDxCtx { void** vt; };

static void test_staging_pool(uint8_t* base)
{
    printf("\n== staging_pool (6 hooks: DynBuf/VB/IB Map + Upload/Draw/SRB + 64B padded SLIST)\n");
    g_cfg.stagingPool = 1;
    g_feat[F_STAGING].requested = 1;
    g_uploads = 0; g_uploadBadAlign = 0; g_texUploads = 0;

    g_hybrid.vt = g_hybridVt;
    memset(g_hybrid.poolArea, 0, sizeof(g_hybrid.poolArea));
    g_hybrid.blocks.clear();
    g_hybrid.liveAllocs = 0; g_hybrid.totalAllocs = 0; g_hybrid.totalFrees = 0;
    memset(&g_fakeMgr, 0, sizeof(g_fakeMgr));
    g_fakeMgr.alloc = &g_hybrid;

    const bool okSetup = staging_setup(base);
    check(okSetup && g_feat[F_STAGING].installed && g_feat[F_STAGING].runtime &&
          g_feat[F_STAGING].nslot == 6 && g_feat[F_STAGING].npatch == 6 && g_feat[F_STAGING].on.load() == 1,
          "staging_setup(base): all 6 hooks installed, runtime=true, on=1");

    // Verify 64-byte cache-line spacing of buckets & stats
    const uintptr_t b0 = (uintptr_t)&g_stagingPool.buckets[0].head;
    const uintptr_t b1 = (uintptr_t)&g_stagingPool.buckets[1].head;
    const uintptr_t s0 = (uintptr_t)&g_stagingPool.reused;
    const uintptr_t s1 = (uintptr_t)&g_stagingPool.poolHits;
    check((b1 - b0) >= 64 && (b0 & 63) == 0 && (s1 - s0) >= 64 && (s0 & 63) == 0,
          "SLIST buckets & stats 64B cache-line isolated (bucket delta=%llu, stat delta=%llu)",
          (unsigned long long)(b1 - b0), (unsigned long long)(s1 - s0));

    *(FakeAllocMgr**)(base + g_res.allocMgr) = &g_fakeMgr;
    *(uint32_t*)(base + g_res.mapFrameIdx) = 0;
    *(uint32_t*)(base + g_res.uploadFrameIdx) = 0;

    void* dxVt[50] = {};
    dxVt[48] = (void*)&mock_update_subresource;
    FakeDxCtx dxCtx = {dxVt};
    int fakeD3d = 1;
    uint8_t persistBuf[64] = {};

    auto mapFn = (PFN_DynBufMap)(base + g_res.dynBufMap);
    auto upFn = (PFN_DynBufUpload)(base + g_res.dynBufUpload);
    auto vbMapFn = (PFN_DynBufMap)(base + g_res.vbMap);
    auto ibMapFn = (PFN_DynBufMap)(base + g_res.ibMap);
    auto upDrawFn = (PFN_UploadDraw)(base + g_res.uploadDraw);
    auto upSrbFn = (PFN_UploadSrb)(base + g_res.uploadSrb);

    alignas(16) uint8_t db[0x100] = {};
    auto init_db = [&](uint8_t* b, uint32_t sz, uint32_t fl) {
        memset(b, 0, 0x100);
        *(uint32_t*)(b + 0x38) = sz;
        *(uint32_t*)(b + 0x3C) = fl;
        *(void**)(b + g_stagingOff) = nullptr;
        *(void**)(b + g_d3dBufOff) = &fakeD3d;
        *(void**)(b + g_mappedPtrOff) = persistBuf;
    };
    alignas(16) uint8_t vb0[0x80] = {}, vb1[0x80] = {};
    auto init_vb = [&](uint8_t* b, uint32_t sz, uint32_t fl) {
        memset(b, 0, 0x80);
        *(uint32_t*)(b + 0x38) = sz;
        *(uint32_t*)(b + 0x3C) = fl;
        *(void**)(b + 0x40) = &fakeD3d;
        *(void**)(b + 0x58) = nullptr;
        *(void**)(b + 0x60) = persistBuf;
    };
    alignas(16) uint8_t ib0[0x80] = {};
    uint8_t ibStagingMock[64] = {};
    auto init_ib = [&](uint8_t* b, uint32_t sz, uint32_t fl) {
        memset(b, 0, 0x80);
        *(uint32_t*)(b + 0x38) = sz;
        *(uint32_t*)(b + 0x40) = fl;
        *(void**)(b + 0x48) = &fakeD3d;
        *(void**)(b + 0x60) = nullptr;
        *(void**)(b + 0x68) = persistBuf;
    };

    // 1) Guard & persistent flags paths (DynBuf + IB)
    init_db(db, 256, 0);
    check(mapFn(db, 200, 100, 0) == nullptr, "bounds check: off+sz > size returns nullptr");
    check(mapFn(db, 300, 0, 0) == nullptr, "bounds check: sz==0 && off>size underflow returns nullptr");
    init_db(db, 256, 2);
    check(mapFn(db, 0, 64, 1) == nullptr, "flag guard: (flags&3)!=0 && (mapFlags&1)!=0 returns nullptr");
    init_db(db, 256, 0); *(void**)(db + g_d3dBufOff) = nullptr;
    check(mapFn(db, 0, 64, 0) == nullptr, "null d3dBuf returns nullptr");
    init_db(db, 256, 0x10);
    check(mapFn(db, 0, 64, 0) == persistBuf, "persistent mapped flag (0x11) returns mappedPtr");
    init_ib(ib0, 256, 0); *(void**)(ib0 + 0x48) = nullptr; *(void**)(ib0 + 0x60) = nullptr;
    check(ibMapFn(ib0, 0, 64, 0) == nullptr, "IB null d3d & null staging returns nullptr");
    init_ib(ib0, 256, 0x50); *(void**)(ib0 + 0x60) = ibStagingMock;
    check(ibMapFn(ib0, 0, 64, 0) == ibStagingMock, "IB flag 0x40|0x10 returns staging ptr");
    init_ib(ib0, 256, 0x10); *(void**)(ib0 + 0x60) = ibStagingMock;
    check(ibMapFn(ib0, 0, 64, 0) == persistBuf, "IB flag 0x10 returns mappedPtr");

    // 2) In-place reuse + Upload -> Map SLIST pool hit (DynBuf)
    init_db(db, 512, 0);
    const long long rh0 = g_stagingPool.regHits.load();
    void* p0 = mapFn(db, 0, 256, 0);
    void* p1 = mapFn(db, 0, 256, 0);
    void* p2 = mapFn(db, 0, 200, 0);
    check(p0 != nullptr && p1 == p0 && p2 == p0 && g_stagingPool.reused.load() >= 2 &&
          g_stagingPool.regHits.load() - rh0 >= 2 && g_hybrid.liveAllocs.load() == 1,
          "in-place reuse: 3 Maps -> same ptr %p, reused=%lld, regHits+%lld, liveAllocs=%lld",
          p0, g_stagingPool.reused.load(), g_stagingPool.regHits.load() - rh0, g_hybrid.liveAllocs.load());

    upFn(db, &dxCtx);
    check(*(void**)(db + g_stagingOff) == nullptr && g_stagingPool.poolPushes.load() >= 1 && g_hybrid.liveAllocs.load() == 1,
          "DynBuf.Upload pushes buffer to SLIST pool without Free (pushes=%lld, liveAllocs=%lld)",
          g_stagingPool.poolPushes.load(), g_hybrid.liveAllocs.load());

    const long long allocsBefore = g_hybrid.totalAllocs.load();
    void* p3 = mapFn(db, 0, 256, 0);
    check(p3 == p0 && g_stagingPool.poolHits.load() >= 1 && g_hybrid.totalAllocs.load() == allocsBefore,
          "second Map hits SLIST pool with 0 AllocatorHybrid::Allocate calls (hits=%lld)", g_stagingPool.poolHits.load());

#ifndef VERIFY_EQUIVALENCE
    // C-C1 CS-bypass proof: hold poolArea+344 CS on a helper thread while reusing & uploading a registered block.
    {
        CRITICAL_SECTION* poolCs = (CRITICAL_SECTION*)(g_hybrid.poolArea + 344);
        InitializeCriticalSection(poolCs);
        static uint8_t fakeChunkTable[64] = {};
        void* pChunks = fakeChunkTable;
        const uint32_t maxCh = 1u;
        memcpy(g_hybrid.poolArea + 272, &pChunks, 8);
        memcpy(g_hybrid.poolArea + 304, &maxCh, 4);
        HANDLE evLocked = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        HANDLE evRelease = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        std::thread holder([&] {
            EnterCriticalSection(poolCs);
            SetEvent(evLocked);
            WaitForSingleObject(evRelease, 5000);
            LeaveCriticalSection(poolCs);
        });
        WaitForSingleObject(evLocked, 5000);
        const long long rhCs0 = g_stagingPool.regHits.load();
        void* pReuseCs = mapFn(db, 0, 200, 0);
        upFn(db, &dxCtx);
        const bool csBypassed = (pReuseCs == p0 && g_stagingPool.regHits.load() >= rhCs0 + 2);
        SetEvent(evRelease);
        holder.join();
        CloseHandle(evLocked);
        CloseHandle(evRelease);
        memset(g_hybrid.poolArea + 272, 0, 8);
        memset(g_hybrid.poolArea + 304, 0, 4);
        DeleteCriticalSection(poolCs);
        check(csBypassed, "C-C1 CS-bypass proof: reuse+upload completed while pool CS held (regHits+%lld)",
              g_stagingPool.regHits.load() - rhCs0);
    }
#else
    upFn(db, &dxCtx);
#endif

    // C-C1 epoch safety: OFF -> free -> realloc smaller -> ON must NOT return stale registered capacity
    {
        init_db(db, 1024, 0);
        void* pEp = mapFn(db, 0, 1024, 0);
        const size_t capBefore = g_stagingPool.reg_lookup(pEp);
        upFn(db, &dxCtx);
        feature_set(F_STAGING, false);
        const size_t capAfterOff = g_stagingPool.reg_lookup(pEp);
        // Simulate realloc smaller at same 16B-aligned address while OFF
        feature_set(F_STAGING, true);
        alignas(16) uint8_t fakeRaw[128] = {};
        uint8_t* fakeSmall = fakeRaw + 64;
        *(uint64_t*)(fakeSmall - 32) = 64ull;
        *(uint64_t*)(fakeSmall - 24) = 0ull;
        *(uint16_t*)(fakeSmall - 16) = 1u;
        g_stagingPool.reg_insert(fakeSmall, 1024);
        feature_set(F_STAGING, false); // bumps epoch even if pool empty
        feature_set(F_STAGING, true);
        const size_t regSmall = g_stagingPool.reg_lookup(fakeSmall);
        const size_t fastSmall = g_stagingPool.fast_getsize((const uint8_t*)&g_hybrid, fakeSmall);
        check(capBefore == 1024 && capAfterOff == 0 && regSmall == 0 && fastSmall == 64,
              "C-C1 epoch safety: drain invalidated stale entry (before=%zu afterOff=%zu regSmall=%zu fastSmall=%zu)",
              capBefore, capAfterOff, regSmall, fastSmall);
    }

    // 2b) Real production path: VB.Map + IB.Map + UploadDrawBuffers + UploadSRB + Texture::Upload -> SLIST pool reuse
    const PFN_TexUpload savedTexUp = g_texUpload;
    g_texUpload = &mock_tex_upload;

    alignas(16) uint8_t imCtx[0x1800] = {};
    *(void**)(imCtx + 0x17B8) = &dxCtx;
    alignas(16) uint8_t dbA[0x100] = {}, dbB[0x100] = {};
    alignas(16) uint8_t texReady[0xB0] = {}, texIdle[0xB0] = {};
    *(uint64_t*)(texReady + 0xA0) = 0x1234ull;
    *(uint64_t*)(texIdle + 0xA0) = 0;

    init_db(dbA, 512, 0); init_db(dbB, 1024, 0);
    init_vb(vb0, 1024, 0); init_vb(vb1, 512, 0);
    init_ib(ib0, 512, 0);

    void* pVb0 = vbMapFn(vb0, 0, 512, 0);
    void* pVb1 = vbMapFn(vb1, 0, 512, 0);
    void* pIb0 = ibMapFn(ib0, 0, 512, 0);
    void* pDbA = mapFn(dbA, 0, 256, 0);
    void* pDbB = mapFn(dbB, 0, 1024, 0);
    check(pVb0 && pVb1 && pIb0 && pDbA && pDbB, "VB/IB/DynBuf Map allocated staging blocks");

    struct VbEntry { void* vb; uint64_t pad; } vbArr[2] = {{vb0, 0}, {vb1, 0}};
    struct SrbSlot { void* dyn; void* tex; uint64_t pad; };
    SrbSlot slots0[3] = {{dbA, nullptr, 0}, {nullptr, texReady, 0}, {nullptr, texIdle, 0}};
    SrbSlot slots1[1] = {{dbB, nullptr, 0}};
    SrbSlot slots2[1] = {{nullptr, texReady, 0}};
    alignas(16) uint8_t vbLayout[0x40] = {}; *(uint32_t*)(vbLayout + 0x30) = 0x3u;
    alignas(16) uint8_t a20[0x50] = {}, a28[0x50] = {}, b80_0[0x50] = {}, b88_0[0x50] = {}, b88_1[0x50] = {};
    *(uint32_t*)(a20 + 0x44) = 3; *(uint32_t*)(a28 + 0x44) = 1;
    *(uint32_t*)(b80_0 + 0x44) = 1; *(uint32_t*)(b88_0 + 0x44) = 0; *(uint32_t*)(b88_1 + 0x44) = 0;
    struct P80 { void* info; uint64_t p08; void* slots; } p80 = {b80_0, 0, slots2};
    struct P88 { void* info0; void* info1; uint64_t p10, p18; void* slots0; void* slots1; } p88 = {b88_0, b88_1, 0, 0, slots0, slots0};
    alignas(16) uint8_t drawDesc[0x98] = {};
    *(void**)(drawDesc + 0x20) = a20; *(void**)(drawDesc + 0x28) = a28;
    *(void**)(drawDesc + 0x30) = ib0; *(void**)(drawDesc + 0x38) = vbLayout;
    *(uint32_t*)(drawDesc + 0x50) = 2; *(void**)(drawDesc + 0x58) = vbArr;
    *(void**)(drawDesc + 0x68) = slots0; *(void**)(drawDesc + 0x78) = slots1;
    *(void**)(drawDesc + 0x80) = &p80; *(void**)(drawDesc + 0x88) = &p88;

    const long long upBefore = g_uploads.load(), pushBefore = g_stagingPool.poolPushes.load();
    upDrawFn(imCtx, drawDesc);
    const bool drawClearsAndPushes = *(void**)(ib0 + 0x60) == nullptr && *(void**)(vb0 + 0x58) == nullptr &&
        *(void**)(vb1 + 0x58) == nullptr && *(void**)(dbA + g_stagingOff) == nullptr && *(void**)(dbB + g_stagingOff) == nullptr &&
        (g_uploads.load() - upBefore) == 5 && (g_stagingPool.poolPushes.load() - pushBefore) == 5 &&
        g_texUploads.load() == 2;
    check(drawClearsAndPushes, "UploadDrawBuffers uploads IB+2VB+2DynBuf + 2 TexUpload and pushes 5 blocks to SLIST (pushes+%lld)",
          g_stagingPool.poolPushes.load() - pushBefore);

    const long long hitsBefore = g_stagingPool.poolHits.load(), allocsBefore2 = g_hybrid.totalAllocs.load();
    void* pVb0_2 = vbMapFn(vb0, 0, 512, 0);
    void* pIb0_2 = ibMapFn(ib0, 0, 512, 0);
    void* pDbB_2 = mapFn(dbB, 0, 1024, 0);
    SrbSlot directSlots[2] = {{dbB, nullptr, 0}, {nullptr, texReady, 0}};
    upSrbFn(imCtx, (uint8_t*)directSlots, 2);
    // Test empty UploadSRB and IB+VB cleanup via UploadDrawBuffers (no SRB)
    upSrbFn(imCtx, (uint8_t*)directSlots, 0);
    *(uint32_t*)(drawDesc + 0x50) = 1;
    *(uint32_t*)(a20 + 0x44) = 0; *(uint32_t*)(a28 + 0x44) = 0; *(void**)(drawDesc + 0x80) = nullptr; *(void**)(drawDesc + 0x88) = nullptr;
    upDrawFn(imCtx, drawDesc);
    check(pVb0_2 != nullptr && pIb0_2 != nullptr && pDbB_2 != nullptr &&
          g_stagingPool.poolHits.load() - hitsBefore >= 3 && g_hybrid.totalAllocs.load() == allocsBefore2 &&
          g_texUploads.load() == 3,
          "VB/IB/DynBuf second Map hits SLIST with 0 AllocatorHybrid::Allocate calls + direct UploadSRB works");

    // 2c) Verify UploadSRB runtime OFF uses relocated trampoline (0F 84 rel32 je both count=0 and count=1)
    feature_set(F_STAGING, false);
    upSrbFn(imCtx, nullptr, 0);   // exercises je rel32 taken inside relocated trampoline!
    SrbSlot noopSlot = {nullptr, nullptr, 0};
    upSrbFn(imCtx, (uint8_t*)&noopSlot, 1);   // exercises je rel32 NOT taken inside relocated trampoline!
    feature_set(F_STAGING, true);
    g_texUpload = savedTexUp;
    check(true, "UploadSRB runtime OFF relocated je rel32 trampoline executes cleanly (count=0 & count=1)");

    // 3) Multi-size (64..32768) + >64KB direct heap bypass
    const uint32_t kSizes[] = {64, 128, 512, 4096, 32768};
    for (uint32_t sz : kSizes) {
        init_db(db, sz, 0);
        void* q = mapFn(db, 0, sz, 0);
        if (q) memset(q, 0x5A, sz);
        upFn(db, &dxCtx);
    }
    const long long freesBefore = g_hybrid.totalFrees.load();
    init_db(db, 70000, 0);
    void* big = mapFn(db, 0, 70000, 0);
    upFn(db, &dxCtx);
    check(big != nullptr && g_hybrid.totalFrees.load() == freesBefore + 1,
          "multi-size (64..32768) pooled + >64KB (70000B) bypassed SLIST to Free");

    // 3b) Graduated bucket cap: push 200 distinct 64B blocks (> old 64 cap) -> 0 overflows, all 200 hit pool
    {
        bool badCap = false;
        const long long ov0 = g_stagingPool.poolOverflows.load(), pu0 = g_stagingPool.poolPushes.load();
        std::vector<std::vector<uint8_t>> dbs(200, std::vector<uint8_t>(0x100, 0));
        for (int i = 0; i < 200; ++i) {
            init_db(dbs[i].data(), 64, 0);
            void* p = mapFn(dbs[i].data(), 0, 64, 0);
            if (!p) badCap = true;
        }
        for (int i = 0; i < 200; ++i) upFn(dbs[i].data(), &dxCtx);
        const long long allocsBeforeCap = g_hybrid.totalAllocs.load(), hitsBeforeCap = g_stagingPool.poolHits.load();
        for (int i = 0; i < 200; ++i) mapFn(dbs[i].data(), 0, 64, 0);
        for (int i = 0; i < 200; ++i) upFn(dbs[i].data(), &dxCtx);
        check(!badCap && g_stagingPool.poolOverflows.load() == ov0 && (g_stagingPool.poolPushes.load() - pu0) >= 400 &&
              (g_stagingPool.poolHits.load() - hitsBeforeCap) == 200 && g_hybrid.totalAllocs.load() == allocsBeforeCap,
              "graduated bucket cap (64B cap=1024): 200 blocks pooled with 0 overflows and 200 pool hits (0 allocs)");
    }

    // 4) 8-thread Map + Upload + live ON/OFF drain stress
    const int kThr = 8;
    std::atomic<bool> badPtr{false}, stopStress{false};
    std::vector<std::thread> workers;
    for (int t = 0; t < kThr; ++t) {
        workers.emplace_back([&, t] {
            std::mt19937 rng(0x50500u + t);
            alignas(16) uint8_t localDb[0x100];
            for (int iter = 0; iter < 400; ++iter) {
                const uint32_t sz = (iter % 15 == 0) ? 70000u : kSizes[rng() % ARRAYSIZE(kSizes)];
                init_db(localDb, sz, 0);
                uint8_t* ptr = (uint8_t*)mapFn(localDb, 0, sz, 0);
                if (!ptr || (((uintptr_t)ptr & 15) != 0)) { badPtr.store(true); continue; }
                const uint8_t tag = (uint8_t)(t * 17 + iter);
                memset(ptr, tag, sz < 256 ? sz : 256);
                if ((iter & 3) == 0) {
                    // second map without upload to exercise in-place reuse & oversize replacement
                    uint8_t* ptr2 = (uint8_t*)mapFn(localDb, 0, sz, 0);
                    if (!ptr2 || (((uintptr_t)ptr2 & 15) != 0)) { badPtr.store(true); continue; }
                    memset(ptr2, tag, sz < 256 ? sz : 256);
                }
                upFn(localDb, &dxCtx);
            }
        });
    }
    std::thread toggler([&] {
        bool on = false;
        while (!stopStress.load(std::memory_order_relaxed)) {
            feature_set(F_STAGING, on);
            on = !on;
            Sleep(1);
        }
    });
    for (auto& w : workers) w.join();
    stopStress.store(true);
    toggler.join();
    feature_set(F_STAGING, false);   // drains all buckets via staging_pool_drain()
    check(!badPtr.load() && g_uploadBadAlign.load() == 0 && g_hybrid.liveAllocs.load() == 0,
          "8-thread Map/Upload + concurrent ON/OFF drain (3200 ops): 0 corruption, liveAllocs=%lld",
          g_hybrid.liveAllocs.load());
    feature_set(F_STAGING, true);

#ifdef VERIFY_EQUIVALENCE
    init_db(db, 1024, 0);
    mapFn(db, 0, 1024, 0);
    upFn(db, &dxCtx);
    const long long stVer = g_vStaging.verified.load();
    const long long stOk = g_vStaging.ok.load();
    const long long stMm0 = g_vStaging.mismatches.load();
    g_finTestCorrupt = 1024;
    void* pBad = mapFn(db, 0, 512, 0);
    (void)pBad;
    g_finTestCorrupt = 0;
    upFn(db, &dxCtx);
    const long long stMm1 = g_vStaging.mismatches.load();
    staging_pool_drain();
    check(stVer > 0 && stOk == stVer && stMm0 == 0 && stMm1 > stMm0 && g_hybrid.liveAllocs.load() == 0,
          "VERIFY staging_pool: clean ok=%lld/%lld mm=%lld, negative corrupt caught (%lld), drained clean",
          stOk, stVer, stMm0, stMm1);
    g_vStaging.mismatches.store(0);
    g_verifyFail.store(false);
#endif

    // 5) Hook integrity check (UploadSRB, 6th patch)
    uint8_t* pAt = g_feat[F_STAGING].patchAt[5];
    const uint8_t saved = *pAt;
    DWORD oldp = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &oldp); *pAt ^= 0x5A;
    const bool det = !feat_intact(F_STAGING) && strcmp(feat_state(F_STAGING), "OVERWRITTEN") == 0;
    *pAt = saved;
    VirtualProtect(pAt, 1, oldp, &oldp);
    check(det && feat_intact(F_STAGING), "staging_pool hook integrity detects overwrite -> OVERWRITTEN, restores");
}

static void test_frustum(uint8_t* base)
{
    printf("\n== frustum_avx2 (FrustumBatch + FrustumSphereSingle + FrustumAABBSingle bit-exact AVX2)\n");
    g_cfg.frustum = 1;
    g_feat[F_FRUSTUM].requested = 1;
    const bool okSetup = frustum_setup(base, true);
    check(okSetup && g_feat[F_FRUSTUM].installed && g_feat[F_FRUSTUM].runtime &&
          g_feat[F_FRUSTUM].nslot == 4 && g_feat[F_FRUSTUM].npatch == 4 && g_feat[F_FRUSTUM].on.load() == 1,
          "frustum_setup(base, true): all 4 Frustum hooks installed, runtime=true, on=1");

    auto fn = (PFN_Frustum)(base + g_res.rva[aob::T_FRUSTUM]);
    auto fnSph = (PFN_FrustumSph)(base + g_res.frustumSphere);
    auto fnAabb = (PFN_FrustumAabb)(base + g_res.frustumAabb);
    std::mt19937 rng(0xF80570u);
    auto rf = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(rng); };

    alignas(32) float planes[256 * 32];
    uint8_t flA[256], ixA[256], flB[256], ixB[256];
    int cases = 0, bad = 0, sphBad = 0, aabbBad = 0;
    const unsigned mxModes[2] = {_mm_getcsr(), _mm_getcsr() | 0x8040u};
    const uint32_t counts[] = {0, 1, 7, 64, 255};

    for (unsigned mx : mxModes) {
        _mm_setcsr(mx);
        for (uint32_t cnt : counts) {
            for (int trial = 0; trial < 20; ++trial) {
                float sp[4] = {rf(-50, 50), rf(-50, 50), rf(-50, 50), (trial == 0) ? 0.0f : (trial == 1) ? -0.0f : rf(0.1f, 30.0f)};
                for (uint32_t i = 0; i < cnt; ++i) {
                    float* p = planes + i * 32;
                    for (int k = 0; k < 32; ++k) p[k] = rf(-2.0f, 2.0f);
                    if ((i % 3) == 0) {
                        for (int k = 0; k < 4; ++k) {
                            p[k] = p[8 + k] = p[12 + k] = p[16 + k] = p[24 + k] = p[28 + k] = 0.0f;
                            p[4 + k] = p[20 + k] = -(sp[3] + 2.0f);
                        }
                    } else if ((i % 3) == 1) {
                        for (int k = 0; k < 4; ++k) {
                            p[k] = p[8 + k] = p[12 + k] = 0.0f;
                            p[4 + k] = -sp[3] * 0.5f;
                        }
                    }
                    if (trial == 2 && i == 0) {
                        p[4] = std::numeric_limits<float>::quiet_NaN();
                    } else if (trial == 3 && i == 0) {
                        p[20] = -std::numeric_limits<float>::infinity();
                    }
                }
                memset(flA, 0xCC, sizeof(flA)); memset(ixA, 0xCC, sizeof(ixA));
                memset(flB, 0xCC, sizeof(flB)); memset(ixB, 0xCC, sizeof(ixB));
                const uint32_t rHook = fn(nullptr, flA, ixA, planes, cnt, sp);
                const uint32_t rOrig = o_Frustum(nullptr, flB, ixB, planes, cnt, sp);
                const uint32_t rKern = kern::frustum_cull_avx2(nullptr, flB, ixB, planes, cnt, sp);
                ++cases;
                if (rHook != rOrig || rKern != rOrig ||
                    (rOrig && (memcmp(flA, flB, rOrig) != 0 || memcmp(ixA, ixB, rOrig) != 0)))
                    ++bad;
            }
        }
        // Single sphere + single AABB trials (inside, intersect, outside, -0.0, NaN, +/-Inf)
        for (int t = 0; t < 100; ++t) {
            alignas(16) float p8[32];
            for (int k = 0; k < 32; ++k) p8[k] = rf(-2.0f, 2.0f);
            float sp[4] = {rf(-50, 50), rf(-50, 50), rf(-50, 50), (t == 0) ? 0.0f : (t == 1) ? -0.0f : rf(0.1f, 30.0f)};
            float ctr[4] = {sp[0], sp[1], sp[2], 0.0f};
            float ext[4] = {(t == 1) ? -0.0f : rf(0.0f, 15.0f), rf(0.0f, 15.0f), rf(0.0f, 15.0f), 0.0f};
            if (t % 3 == 0) {
                for (int k = 0; k < 4; ++k) {
                    p8[k] = p8[8 + k] = p8[12 + k] = p8[16 + k] = p8[24 + k] = p8[28 + k] = 0.0f;
                    p8[4 + k] = p8[20 + k] = -(sp[3] + ext[0] + ext[1] + ext[2] + 5.0f);
                }
            } else if (t % 3 == 1) {
                for (int k = 0; k < 4; ++k) {
                    p8[k] = p8[8 + k] = p8[12 + k] = 0.0f;
                    p8[4 + k] = -sp[3] * 0.5f;
                }
            }
            if (t == 2) p8[4] = std::numeric_limits<float>::quiet_NaN();
            else if (t == 3) p8[20] = -std::numeric_limits<float>::infinity();
            const uint32_t sH = fnSph(nullptr, p8, sp), sO = o_FrustumSph(nullptr, p8, sp);
            const uint32_t sK = kern::frustum_sphere_avx2(nullptr, p8, sp);
            if (sH != sO || sK != sO) ++sphBad;
            const uint32_t aH = fnAabb(nullptr, p8, ctr, ext), aO = o_FrustumAabb(nullptr, p8, ctr, ext);
            const uint32_t aK = kern::frustum_aabb_avx2(nullptr, p8, ctr, ext);
            if (aH != aO || aK != aO) ++aabbBad;
        }
    }
    _mm_setcsr(mxModes[0]);
    check(bad == 0 && cases == 200 && sphBad == 0 && aabbBad == 0,
          "frustum Batch(200)/Sphere(200)/AABB(200) bit-exact vs SSE (def + FTZ|DAZ, -0.0/NaN/Inf)");

    // Runtime toggle OFF -> calls originals directly; ON -> AVX2 detours
    static const float kUnitSphere[4] = {0, 0, 0, 1};
    static const float kZero[4] = {0, 0, 0, 0};
#ifdef VERIFY_EQUIVALENCE
    const long long frCalls0 = g_vFrustum.calls.load();
#endif
    feature_set(F_FRUSTUM, false);
    const uint32_t rOff = fn(nullptr, flA, ixA, planes, 7, kUnitSphere);
    const uint32_t sOff = fnSph(nullptr, planes, kUnitSphere);
    const uint32_t aOff = fnAabb(nullptr, planes, kZero, kUnitSphere);
    const bool offBypassOk = rOff == o_Frustum(nullptr, flB, ixB, planes, 7, kUnitSphere) &&
                             sOff == o_FrustumSph(nullptr, planes, kUnitSphere) &&
                             aOff == o_FrustumAabb(nullptr, planes, kZero, kUnitSphere)
#ifdef VERIFY_EQUIVALENCE
                             && g_vFrustum.calls.load() == frCalls0
#endif
        ;
    feature_set(F_FRUSTUM, true);
    const uint32_t rOn = fn(nullptr, flB, ixB, planes, 7, kUnitSphere);
    const uint32_t sOn = fnSph(nullptr, planes, kUnitSphere);
    const uint32_t aOn = fnAabb(nullptr, planes, kZero, kUnitSphere);
    check(offBypassOk && rOff == rOn && sOff == sOn && aOff == aOn && memcmp(flA, flB, rOff) == 0 && memcmp(ixA, ixB, rOff) == 0
#ifdef VERIFY_EQUIVALENCE
          && g_vFrustum.calls.load() == frCalls0 + 3
#endif
          , "runtime OFF/ON switch agrees cleanly and bypasses detour while OFF (batch=%u sph=%u aabb=%u)", rOn, sOn, aOn);

    // FrustumCullChunk frustumCount > 64 fallback to original
    {
        auto fnChunk = (PFN_FrustumChunk)(base + g_res.frustumChunk);
        alignas(16) uint8_t ch65[2048] = {};
        const uint16_t no = 2; memcpy(ch65 + 2040, &no, 2);
        for (int i = 0; i < 2; ++i) {
            float* sp = (float*)(ch65 + 16 * i); sp[3] = 2.0f;
            float* ex = (float*)(ch65 + 16 * (i + 60)); ex[0] = ex[1] = ex[2] = 1.0f;
            uint16_t sl = (uint16_t)i; memcpy(ch65 + 2 * i + 1920, &sl, 2);
        }
        // 16B-aligned planes for o_FrustumChunk (SSE mulps) and non-hitting frustums 0..63 so
        // the original function's 64-entry hitIdx/hitFlag stack buffers do not clobber its GS cookie.
        alignas(16) float pl65[65 * 32] = {};
        for (uint32_t f = 0; f < 64; ++f) {
            for (int k = 0; k < 4; ++k) { pl65[f * 32 + k] = 1.0f; pl65[f * 32 + 4 + k] = 100.0f; }
        }
        std::vector<uint8_t> a3_65(65, 0), a4_65(65, 0);
        std::vector<uint32_t> vOrig(64, 0xA5A5A5A5u), vHook(64, 0xA5A5A5A5u);
        uint8_t o1[48] = {}, o2[48] = {};
        void* pv1 = vOrig.data(); void* pv2 = vHook.data();
        memcpy(o1 + 32, &pv1, 8); memcpy(o2 + 32, &pv2, 8);
        const float* retO = o_FrustumChunk(o1, pl65, a3_65.data(), a4_65.data(), 65, ch65);
        const float* retH = fnChunk(o2, pl65, a3_65.data(), a4_65.data(), 65, ch65);
        check(retO == retH && vOrig == vHook, "FrustumCullChunk frustumCount=65 (>64) falls back cleanly to original");
    }

#ifdef VERIFY_EQUIVALENCE
    const long long frVer = g_vFrustum.verified.load(), frOk = g_vFrustum.ok.load(), frMm0 = g_vFrustum.mismatches.load();
    g_finTestCorrupt = 2048;
    fn(nullptr, flA, ixA, planes, 7, kUnitSphere);
    fnSph(nullptr, planes, kUnitSphere);
    fnAabb(nullptr, planes, kZero, kUnitSphere);
    g_finTestCorrupt = 0;
    const long long frMm1 = g_vFrustum.mismatches.load();
    check(frVer > 0 && frOk == frVer && frMm0 == 0 && frMm1 == 3,
          "VERIFY frustum Batch/Sphere/AABB: clean ok=%lld/%lld mm=%lld, negative corrupt caught (%lld)", frOk, frVer, frMm0, frMm1);
    g_vFrustum.mismatches.store(0);
    g_verifyFail.store(false);
#endif

    // Hook integrity check (3rd patch = FrustumAABBSingle)
    uint8_t* pAt = g_feat[F_FRUSTUM].patchAt[2];
    const uint8_t saved = *pAt;
    DWORD oldp = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &oldp); *pAt ^= 0x5A;
    const bool det = !feat_intact(F_FRUSTUM) && strcmp(feat_state(F_FRUSTUM), "OVERWRITTEN") == 0;
    *pAt = saved;
    VirtualProtect(pAt, 1, oldp, &oldp);
    check(det && feat_intact(F_FRUSTUM), "frustum_avx2 hook integrity detects overwrite -> OVERWRITTEN, restores");
}

static void test_pose_v07(uint8_t* base)
{
    printf("\n== pose_avx2 (setPoseLocalSpace + setPoseModelSpace + calculateBoneModelSpace)\n");
    g_cfg.pose = 1;
    g_feat[F_POSE].requested = 1;
    const bool okSetup = pose_setup(base, true);
    check(okSetup && g_feat[F_POSE].installed && g_feat[F_POSE].runtime &&
          g_feat[F_POSE].nslot == 3 && g_feat[F_POSE].npatch == 3 && g_feat[F_POSE].on.load() == 1,
          "pose_setup(base, true): Local/Model/CalcBone (3 hooks) installed, runtime=true, on=1");

    auto fnModel = (PFN_Pose)(base + g_res.poseModel);
    auto fnCalc  = (PFN_CalcBone)(base + g_res.poseCalcBone);

    std::mt19937 rng(0xB04E5u);
    auto rf = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(rng); };
    const unsigned mxModes[2] = {_mm_getcsr(), _mm_getcsr() | 0x8040u};

    const int16_t kN = 150;
    std::vector<int16_t> parents(kN, -1);
    for (int16_t i = 1; i < kN; ++i) parents[i] = (i < 5) ? 0 : (int16_t)((i - 1) / 2);

    alignas(16) uint8_t skel[0x40] = {};
    *(const int16_t**)(skel + 0x18) = parents.data();
    *(int32_t*)(skel + 0x30) = kN;

    auto mk_q = [&] {
        float x = rf(-1, 1), y = rf(-1, 1), z = rf(-1, 1), w = rf(-1, 1);
        float len = sqrtf(x * x + y * y + z * z + w * w);
        return std::array<float, 4>{x / len, y / len, z / len, w / len};
    };

    alignas(16) std::vector<uint8_t> src(kN * 48), locA(kN * 48), modA(kN * 48), locB(kN * 48), modB(kN * 48);
    alignas(32) std::vector<uint32_t> flA(kN), flB(kN);
    alignas(16) uint8_t poseA[0x40] = {}, poseB[0x40] = {};
    const uint8_t* arrPtr = src.data();

    int setBad = 0, calcBad = 0;
    for (unsigned mx : mxModes) {
        _mm_setcsr(mx);
        for (int n : {0, 1, 5, 17, 150}) {
            *(int32_t*)(skel + 0x30) = n;
            for (int k = 0; k < n * 12; ++k) ((float*)src.data())[k] = rf(-5.0f, 5.0f);
            memset(modA.data(), 0xAA, modA.size()); memset(modB.data(), 0xAA, modB.size());
            memset(flA.data(), 0x55, flA.size() * 4); memset(flB.data(), 0x55, flB.size() * 4);
            memset(poseA, 0, sizeof(poseA)); memset(poseB, 0, sizeof(poseB));
            *(uint8_t**)poseA = *(uint8_t**)poseB = skel;
            *(uint8_t**)(poseA + 0x18) = modA.data(); *(uint8_t**)(poseB + 0x18) = modB.data();
            *(uint32_t**)(poseA + 0x28) = flA.data(); *(uint32_t**)(poseB + 0x28) = flB.data();
            const uint64_t rA = fnModel(poseA, (const uint8_t*)&arrPtr);
            const uint64_t rB = o_PoseModel(poseB, (const uint8_t*)&arrPtr);
            if (rA != rB || (n && (memcmp(modA.data(), modB.data(), (size_t)n * 48) != 0 ||
                                   memcmp(flA.data(), flB.data(), (size_t)n * 4) != 0)) ||
                *(uint16_t*)(poseA + 0x38) != *(uint16_t*)(poseB + 0x38))
                ++setBad;
        }

        *(int32_t*)(skel + 0x30) = kN;
        for (int trial = 0; trial < 40; ++trial) {
            for (int i = 0; i < kN; ++i) {
                float* lp = (float*)(locA.data() + i * 48);
                lp[0] = rf(-5, 5); lp[1] = rf(-5, 5); lp[2] = rf(-5, 5); lp[3] = 0.0f;
                auto q = mk_q();
                lp[4] = q[0]; lp[5] = q[1]; lp[6] = q[2]; lp[7] = q[3];
                lp[8] = rf(0.5f, 1.5f); lp[9] = rf(0.5f, 1.5f); lp[10] = rf(0.5f, 1.5f); lp[11] = 1.0f;
                float* mp = (float*)(modA.data() + i * 48);
                mp[0] = rf(-10, 10); mp[1] = rf(-10, 10); mp[2] = rf(-10, 10); mp[3] = 0.0f;
                auto mq = mk_q();
                mp[4] = mq[0]; mp[5] = mq[1]; mp[6] = mq[2]; mp[7] = mq[3];
                mp[8] = 1.0f; mp[9] = 1.0f; mp[10] = 1.0f; mp[11] = 1.0f;
                // Pattern of clean/dirty: trial 0 marks root dirty, others mix clean ancestors + dirty chains
                flA[i] = (trial == 0 || i > (trial % 7)) ? 2u : 0u;
            }
            locB = locA; modB = modA; flB = flA;
            memset(poseA, 0, sizeof(poseA)); memset(poseB, 0, sizeof(poseB));
            *(uint8_t**)poseA = *(uint8_t**)poseB = skel;
            *(uint8_t**)(poseA + 0x08) = locA.data(); *(uint8_t**)(poseB + 0x08) = locB.data();
            *(uint8_t**)(poseA + 0x18) = modA.data(); *(uint8_t**)(poseB + 0x18) = modB.data();
            *(uint32_t**)(poseA + 0x28) = flA.data(); *(uint32_t**)(poseB + 0x28) = flB.data();

            // Query clean, intermediate, and deep leaf bones in sequence
            for (int32_t qBone : {0, 3, 149, 100, 7, 149}) {
                const float* pA = fnCalc(poseA, qBone);
                const float* pB = o_CalcBone(poseB, qBone);
                const ptrdiff_t offA = (const uint8_t*)pA - modA.data();
                const ptrdiff_t offB = (const uint8_t*)pB - modB.data();
                if (offA != offB || memcmp(modA.data(), modB.data(), (size_t)kN * 48) != 0 ||
                    memcmp(flA.data(), flB.data(), (size_t)kN * 4) != 0)
                    ++calcBad;
            }
        }
    }
    _mm_setcsr(mxModes[0]);
    check(setBad == 0 && calcBad == 0, "setPoseModelSpace(10) & calculateBoneModelSpace(480 queries) bit-exact vs original");

    // Runtime toggle OFF -> ON check (verify matrix contents, dirty flag clear, and detour bypass/re-entry)
    {
        for (int i = 0; i < kN; ++i) flA[i] = 2u;
        flB = flA; modB = modA;
#ifdef VERIFY_EQUIVALENCE
        const long long pc0 = g_vPose.calls.load();
#endif
        feature_set(F_POSE, false);
        const float* cOff = fnCalc(poseA, 50);
        const float* cRef = o_CalcBone(poseB, 50);
        const bool offOk = ((const uint8_t*)cOff - modA.data()) == ((const uint8_t*)cRef - modB.data()) &&
                           memcmp(modA.data(), modB.data(), (size_t)kN * 48) == 0 &&
                           memcmp(flA.data(), flB.data(), (size_t)kN * 4) == 0
#ifdef VERIFY_EQUIVALENCE
                           && g_vPose.calls.load() == pc0
#endif
            ;
        feature_set(F_POSE, true);
        for (int i = 0; i < kN; ++i) flA[i] = 2u;
        flB = flA; modB = modA;
        const float* cOn = fnCalc(poseA, 50);
        const float* cRef2 = o_CalcBone(poseB, 50);
        const bool onOk = ((const uint8_t*)cOn - modA.data()) == ((const uint8_t*)cRef2 - modB.data()) &&
                          memcmp(modA.data(), modB.data(), (size_t)kN * 48) == 0 &&
                          memcmp(flA.data(), flB.data(), (size_t)kN * 4) == 0
#ifdef VERIFY_EQUIVALENCE
                          && g_vPose.calls.load() == pc0 + 1
#endif
            ;
        check(offOk && onOk, "runtime OFF/ON switch for CalcBone matches matrix + flags and toggles detour cleanly");
    }

    // hk_CalcBone fallback: depth >= 256 chain (260 bones) triggers fallback to o_CalcBone cleanly
    {
        const int16_t kDeep = 260;
        std::vector<int16_t> pDeep(kDeep, -1);
        for (int16_t i = 1; i < kDeep; ++i) pDeep[i] = i - 1;
        alignas(16) uint8_t skDeep[0x40] = {};
        *(const int16_t**)(skDeep + 0x18) = pDeep.data();
        *(int32_t*)(skDeep + 0x30) = kDeep;
        alignas(16) std::vector<uint8_t> locD(kDeep * 48), modD1(kDeep * 48, 0), modD2(kDeep * 48, 0);
        alignas(32) std::vector<uint32_t> flD1(kDeep, 2u), flD2(kDeep, 2u);
        for (int i = 0; i < kDeep; ++i) {
            float* lp = (float*)(locD.data() + i * 48);
            lp[0] = 0.5f; lp[1] = 0.25f; lp[2] = -0.1f; lp[7] = 1.0f; lp[8] = lp[9] = lp[10] = 1.0f;
        }
        alignas(16) uint8_t pD1[0x40] = {}, pD2[0x40] = {};
        *(uint8_t**)pD1 = *(uint8_t**)pD2 = skDeep;
        *(uint8_t**)(pD1 + 0x08) = *(uint8_t**)(pD2 + 0x08) = locD.data();
        *(uint8_t**)(pD1 + 0x18) = modD1.data(); *(uint8_t**)(pD2 + 0x18) = modD2.data();
        *(uint32_t**)(pD1 + 0x28) = flD1.data(); *(uint32_t**)(pD2 + 0x28) = flD2.data();
        const float* r1 = fnCalc(pD1, 259);
        const float* r2 = o_CalcBone(pD2, 259);
        const float* outOob = nullptr;
        const bool oobFalse = !kern::pose_calc_bone_model_space(pD1, -1, &outOob) && !kern::pose_calc_bone_model_space(pD1, kDeep, &outOob);
        check(oobFalse && ((const uint8_t*)r1 - modD1.data()) == ((const uint8_t*)r2 - modD2.data()) &&
              memcmp(modD1.data(), modD2.data(), kDeep * 48) == 0,
              "CalcBone OOB / deep-chain (260 bones) fallback matches original");
    }

#ifdef VERIFY_EQUIVALENCE
    const long long pv0 = g_vPose.verified.load(), po0 = g_vPose.ok.load(), pm0 = g_vPose.mismatches.load();
    g_finTestCorrupt = 16;
    flA[100] = 2u; flA[49] = 2u; flA[24] = 2u;
    fnCalc(poseA, 100);
    g_finTestCorrupt = 0;
    const long long pm1 = g_vPose.mismatches.load();
    check(pv0 > 0 && po0 == pv0 && pm0 == 0 && pm1 == 1,
          "VERIFY pose/calcBone: clean ok=%lld/%lld mm=%lld, negative corrupt caught (%lld)", po0, pv0, pm0, pm1);
    g_vPose.mismatches.store(0);
    g_verifyFail.store(false);
#endif

    // Hook integrity check (3rd patch = calculateBoneModelSpace)
    uint8_t* pAt = g_feat[F_POSE].patchAt[2];
    const uint8_t saved = *pAt;
    DWORD oldp = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &oldp); *pAt ^= 0x5A;
    const bool det = !feat_intact(F_POSE) && strcmp(feat_state(F_POSE), "OVERWRITTEN") == 0;
    *pAt = saved;
    VirtualProtect(pAt, 1, oldp, &oldp);
    check(det && feat_intact(F_POSE), "pose_avx2 hook integrity detects overwrite -> OVERWRITTEN, restores");
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    const wchar_t* path = argc > 1 && _stricmp(argv[1], "retail") == 0 ? swiftcast_retail_exe() : swiftcast_bench_exe();
    uint8_t* base = test_map_and_resolve(path, false, g_tlsPad, sizeof(g_tlsPad));
    if (!base) return 2;

    test_chainwake(base);
    test_staging_pool(base);
    test_frustum(base);
    test_pose_v07(base);

    char js[12288]; status_json(js, sizeof(js));
    char wantRes[32]; snprintf(wantRes, sizeof(wantRes), "\"resolved\": %d", (int)aob::T_COUNT);
    check(strstr(js, wantRes) && strstr(js, "worker_chain_wake") && strstr(js, "staging_pool") && strstr(js, "frustum_avx2"),
          "status_json reports resolved=%d, worker_chain_wake, staging_pool, frustum_avx2", (int)aob::T_COUNT);

    printf("\nv05_selftest (%s %s): %s (%d failed checks)\n",
           argc > 1 && _stricmp(argv[1], "retail") == 0 ? "retail" : "bench", BUILD_KIND, g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
