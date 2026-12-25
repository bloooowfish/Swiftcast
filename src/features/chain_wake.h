#pragma once

// ------------------------------------------------------------------------------------------------
// JobPool.WakeAllThreads (1 wake) + InnerThread.Run chain fan-out (worker_chain_wake)
// ------------------------------------------------------------------------------------------------
static HookDef kHookWakeAll = {"JobPool.WakeAllThreads", 0, 5, -1, 0, aob::P_WAKE_ALL, F_CHAINWAKE};
typedef void (*PFN_WakeAll)(uint8_t*);
static PFN_WakeAll o_WakeAll;

static uint8_t* g_ringBuf;
static CRITICAL_SECTION* g_ringCs;
static uint32_t* g_ringHead;
static const uint32_t* g_ringTail;
static std::atomic<uint32_t> g_wakeCursor{0};
static std::atomic<uint32_t> g_chainSleepEpoch{1};
static std::atomic<uint32_t> g_chainAllAwakeEpoch{0};
static std::atomic<long long> g_chainMainCalls{0}, g_chainMainEvents{0}, g_chainWorkerEvents{0};
static std::atomic<long long> g_chainSpinReclaims{0}, g_chainSkipScans{0};
static const int kChainSpinIters = 128;
[[maybe_unused]] static uint32_t g_innerLoopRva, g_innerEpiRva;

static void wake_n_threads(uint8_t* pool, int maxWakes, bool fromMain)
{
    feat_seen(F_CHAINWAKE);
    if (!pool) return;
    const uint32_t n = *(const uint32_t*)(pool + 0x10);
    uint8_t* const* threads = *(uint8_t* const* const*)(pool + 0x08);
    if (!n || !threads) return;
    uint32_t se = 0;
    if (fromMain) {
        g_chainMainCalls.fetch_add(1, std::memory_order_relaxed);
    } else {
        se = g_chainSleepEpoch.load(std::memory_order_acquire);
        if (g_chainAllAwakeEpoch.load(std::memory_order_acquire) == se) {
            g_chainSkipScans.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
    const uint32_t start = g_wakeCursor.fetch_add(1, std::memory_order_relaxed) % n;
    int woken = 0;
    bool anyZero = false;
    uint8_t* bumpCand = nullptr;
    uint32_t k = 0;
    for (; k < n && woken < maxWakes; ++k) {
        uint8_t* t = threads[(start + k) % n];
        if (!t || *(const volatile uint8_t*)(t + 0x35) != 0) continue;
        const LONG cur = *(const volatile LONG*)(t + 0x38);
        if (cur == 0) {
            anyZero = true;
            const LONG prev = InterlockedExchangeAdd((volatile LONG*)(t + 0x38), 1);
            if (prev == 0) {
                SetEvent(*(HANDLE*)(t + 0x40));
                (fromMain ? g_chainMainEvents : g_chainWorkerEvents).fetch_add(1, std::memory_order_relaxed);
                ++woken;
            } else if (prev == 1) {
                ++woken;
            }
        } else if (cur == 1 && !bumpCand) {
            bumpCand = t;
        }
    }
    if (!fromMain) {
        if (k == n && !anyZero && woken == 0 &&
            g_chainSleepEpoch.load(std::memory_order_acquire) == se) {
            g_chainAllAwakeEpoch.store(se, std::memory_order_release);
        }
        return;
    }
    if (woken == 0 && bumpCand) {
        for (;;) {
            const LONG cur = *(const volatile LONG*)(bumpCand + 0x38);
            if (cur >= 2) break;
            if (InterlockedCompareExchange((volatile LONG*)(bumpCand + 0x38), cur + 1, cur) == cur) {
                if (cur == 0) {
                    SetEvent(*(HANDLE*)(bumpCand + 0x40));
                    g_chainMainEvents.fetch_add(1, std::memory_order_relaxed);
                }
                break;
            }
        }
    }
}

typedef void* (*PFN_NextJob)(uint64_t obj, uint64_t* cursor, uint64_t** itemOut, int* hasMore);
static void chain_worker_loop(uint8_t* t)
{
    bool didWork = false;
    while (*(const volatile uint8_t*)(t + 0x34) == 0) {
        if (didWork && g_feat[F_CHAINWAKE].on.load(std::memory_order_acquire)) {
            didWork = false;
            for (int sp = 0; sp < kChainSpinIters; ++sp) {
                _mm_pause();
                if (*(const volatile uint32_t*)g_ringHead != *(const volatile uint32_t*)g_ringTail) {
                    g_chainSpinReclaims.fetch_add(1, std::memory_order_relaxed);
                    goto run_ring;
                }
            }
        }
        if (InterlockedExchangeAdd((volatile LONG*)(t + 0x38), -1) == 1) {
            g_chainSleepEpoch.fetch_add(1u, std::memory_order_seq_cst);
            if (g_feat[F_CHAINWAKE].on.load(std::memory_order_acquire)) {
                EnterCriticalSection(g_ringCs);
                const bool hasWork = (*g_ringHead != *g_ringTail);
                LeaveCriticalSection(g_ringCs);
                if (hasWork && InterlockedCompareExchange((volatile LONG*)(t + 0x38), 1, 0) == 0)
                    goto run_ring;
            }
            WaitForSingleObject(*(HANDLE*)(t + 0x40), INFINITE);
        }
run_ring:
        for (;;) {
            uint8_t* pool = *(uint8_t* volatile*)(t + 0x28);
            EnterCriticalSection(g_ringCs);
            const uint32_t head = *g_ringHead;
            if (head == *g_ringTail) {
                LeaveCriticalSection(g_ringCs);
                SetEvent(*(HANDLE*)(pool + 0x40));
                break;
            }
            didWork = true;
            uint64_t* v4 = (uint64_t*)(g_ringBuf + 152ull * head);
            uint64_t* itemOut = nullptr;
            if (v4[8] == 0) {
                HANDLE* pev = (HANDLE*)v4[17];
                if (pev) SetEvent(*pev);
                const uint32_t nh = (*g_ringHead + 1u) & 0x7Fu;
                *g_ringHead = nh;
                const bool moreWork = (nh != *g_ringTail);
                LeaveCriticalSection(g_ringCs);
                if (moreWork && g_feat[F_CHAINWAKE].on.load(std::memory_order_acquire))
                    wake_n_threads(pool, 2, false);
                ((void(*)(void*, void*))(*(void***)v4)[1])(v4, *(uint8_t**)(t + 0x28) + 0x38);
                continue;
            }
            int hasMore = 0;
            void* item = ((PFN_NextJob)v4[7])(v4[8], v4 + 9, &itemOut, &hasMore);
            if (!item) {
                *g_ringHead = (*g_ringHead + 1u) & 0x7Fu;
                LeaveCriticalSection(g_ringCs);
                HANDLE* pev = (HANDLE*)v4[17];
                if (pev) SetEvent(*pev);
                SetEvent(*(HANDLE*)(pool + 0x40));
                break;
            }
            if (hasMore == 0) {
                HANDLE* pev = (HANDLE*)v4[17];
                if (pev) SetEvent(*pev);
                *g_ringHead = (*g_ringHead + 1u) & 0x7Fu;
            }
            const bool moreWork = (hasMore != 0) || (*g_ringHead != *g_ringTail);
            LeaveCriticalSection(g_ringCs);
            if (moreWork && g_feat[F_CHAINWAKE].on.load(std::memory_order_acquire))
                wake_n_threads(pool, 2, false);
            void** vt = *(void***)item;
            void* ctx = *(uint8_t**)(t + 0x28) + 0x38;
            if (!itemOut) ((void(*)(void*, void*))vt[1])(item, ctx);
            else ((void(*)(void*, void*, uint64_t))vt[2])(item, ctx, *itemOut);
        }
    }
}

#ifndef VERIFY_EQUIVALENCE

static void hk_WakeAllThreads(uint8_t* pool) { wake_n_threads(pool, 1, true); }

#else  // VERIFY_EQUIVALENCE

static FStats g_vChainWake;

static void hk_WakeAllThreads(uint8_t* pool)
{
    const long long idx = g_vChainWake.calls.fetch_add(1, std::memory_order_relaxed);
    wake_n_threads(pool, 1, true);
    if (fin_verify(g_vChainWake, idx)) {
        const uint32_t n = pool ? *(const uint32_t*)(pool + 0x10) : 0;
        const uintptr_t arr = pool ? *(const uintptr_t*)(pool + 0x08) : 0;
        bool ok = pool != nullptr && (n == 0 || arr != 0);
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 512) ok = false;
#endif
        g_vChainWake.verified.fetch_add(1, std::memory_order_relaxed);
        if (!ok) { if (fin_fail(g_vChainWake)) logf("VERIFY MISMATCH worker_chain_wake (pool=%p n=%u threads=%p)", pool, n, (void*)arr); }
        else g_vChainWake.ok.fetch_add(1, std::memory_order_relaxed);
    }
}

#endif  // VERIFY_EQUIVALENCE

static bool chainwake_setup(uint8_t* base)
{
    if (!g_res.ok[aob::T_CHAINWAKE] || g_res.im.base != base) { logf("worker_chain_wake: %s - NOT patched", g_res.why[aob::T_CHAINWAKE]); return false; }
    if (!prologue_ok(base, kHookWakeAll) || !aob::match_at(g_res.im, g_res.innerRun, aob::g_pats[aob::P_INNER_RUN])) {
        logf("worker_chain_wake: target bytes no longer match signature - NOT patched");
        return false;
    }
    uint8_t* st = stub_alloc(base, 40);
    int32_t tmpRel = 0;
    if (!st || !rel32(base + g_res.innerLoop + 5, st, &tmpRel)) { logf("worker_chain_wake: no near stub memory - NOT patched"); return false; }
    // Allocate 32 bytes shadow space while keeping rsp 16-byte aligned; saves [rsp_orig+0x20..0x38] registers.
    void* loopFn = (void*)&chain_worker_loop;
    st[0] = 0x48; st[1] = 0x83; st[2] = 0xEC; st[3] = 0x20;    // sub rsp, 0x20
    st[4] = 0x48; st[5] = 0x89; st[6] = 0xF1;                  // mov rcx, rsi
    st[7] = 0x48; st[8] = 0xB8; memcpy(st + 9, &loopFn, 8);    // mov rax, chain_worker_loop
    st[17] = 0xFF; st[18] = 0xD0;                              // call rax
    st[19] = 0x48; st[20] = 0x83; st[21] = 0xC4; st[22] = 0x20;// add rsp, 0x20
    write_abs_jmp(st + 23, base + g_res.innerEpilogue);
    FlushInstructionCache(GetCurrentProcess(), st, 37);

    g_ringBuf = base + g_res.ringBuf;
    g_ringCs = (CRITICAL_SECTION*)(base + g_res.ringCs);
    g_ringHead = (uint32_t*)(base + g_res.ringHead);
    g_ringTail = (const uint32_t*)(base + g_res.ringTail);
    g_innerLoopRva = g_res.innerLoop;
    g_innerEpiRva = g_res.innerEpilogue;

    o_WakeAll = (PFN_WakeAll)install_hook(base, kHookWakeAll, (void*)&hk_WakeAllThreads);
    if (!o_WakeAll) return false;
    if (!patch_rel32(base + g_res.innerLoop, 0xE9, st, 10)) {
        feature_set(F_CHAINWAKE, false);
        g_feat[F_CHAINWAKE].installed = g_feat[F_CHAINWAKE].runtime = false;
        logf("worker_chain_wake: InnerRun loop patch failed - rolled back");
        return false;
    }
    feat_add_patch(F_CHAINWAKE, base + g_res.innerLoop);
    feat_track(F_CHAINWAKE);
    logf("worker_chain_wake: WakeAll +0x%X (1 wake) + InnerRun +0x%X -> +0x%X (binary chain fan-out)",
         kHookWakeAll.rva, g_res.innerLoop, g_res.innerEpilogue);
    return true;
}

static void chainwake_bind(const aob::Result& r) { kHookWakeAll.rva = r.ok[aob::T_CHAINWAKE] ? r.wakeAll : 0u; }
static bool chainwake_install(uint8_t* base, const CpuCaps&) { return chainwake_setup(base); }
static void chainwake_on_toggle(bool) { g_chainSleepEpoch.fetch_add(1u, std::memory_order_seq_cst); }
static bool chainwake_installed() { return g_feat[F_CHAINWAKE].installed; }
#ifdef VERIFY_EQUIVALENCE
static FStats* chainwake_fstats() { return &g_vChainWake; }
#endif
static void chainwake_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_CHAINWAKE]) logf("aob: chainwake WakeAll +0x%X InnerRun +0x%X loop +0x%X epi +0x%X ring +0x%X cs +0x%X head +0x%X tail +0x%X",
                                     r.wakeAll, r.innerRun, r.innerLoop, r.innerEpilogue, r.ringBuf, r.ringCs, r.ringHead, r.ringTail);
}
static const FeatureOps kOps_ChainWake = {chainwake_bind, chainwake_install, nullptr, chainwake_on_toggle, "worker_chain_wake", "chainWake", chainwake_installed, nullptr, chainwake_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , chainwake_fstats
#endif
};
