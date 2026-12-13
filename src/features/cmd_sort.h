#pragma once

// ------------------------------------------------------------------------------------------------
// GatherCommands merge sort: pre-check / insertion / branch-free merge / radix (kernels_o4.h)
// ------------------------------------------------------------------------------------------------
// push rsi ; push rdi ; push r12  (the sort calls itself through this entry: ON never does, OFF and VERIFY do)
static HookDef kHookCmdSort = {"GatherCommands merge sort", 0, 5, -1, 0, aob::P_CMDSORT, F_CMDSORT};
static RangeDef kRangeGather = {"Context.GatherCommands (sort calls +0x147 / +0x15C)", aob::P_GATHER, 0};

typedef void (*PFN_CmdSort)(kern::Cmd*, kern::Cmd*, int32_t, int32_t);
static PFN_CmdSort o_CmdSort;     // trampoline: the original (OFF and VERIFY; the perf detour never needs it)

#ifndef VERIFY_EQUIVALENCE

KERN_TARGET("avx2")
static void hk_CmdSort(kern::Cmd* dst, kern::Cmd* src, int32_t lo, int32_t hi) { feat_seen(F_CMDSORT); kern::cmd_sort(dst, src, lo, hi); }

#else  // VERIFY_EQUIVALENCE

static FStats g_vSort;

// our sort runs on private copies of both buffers, then the original sorts the real ones; all 16 bytes of every entry
// must match. The original's self-calls come back through the hooked entry: they only run the original (t_sortIn).
// For more than 7 entries the kernel relies on dst and src holding the same input: checked here on every call.
struct SortScratch {
    kern::Cmd* buf = nullptr;
    size_t cap = 0;
    ~SortScratch() { _aligned_free(buf); }
};
static thread_local bool t_sortIn;
static thread_local SortScratch t_sort;
KERN_TARGET("avx2")
static void hk_CmdSort(kern::Cmd* dst, kern::Cmd* src, int32_t lo, int32_t hi)
{
    feat_seen(F_CMDSORT);
    if (t_sortIn) { o_CmdSort(dst, src, lo, hi); return; }
    const long long idx = g_vSort.calls.fetch_add(1, std::memory_order_relaxed);
    const size_t n = lo < hi ? (size_t)((int64_t)hi - lo + 1) : 0;
    bool check = fin_verify(g_vSort, idx);
    if (check && n > ((size_t)1 << 20)) { g_vSort.unverified.fetch_add(1, std::memory_order_relaxed); check = false; }
    if (check && t_sort.cap < 2 * n) {
        _aligned_free(t_sort.buf);
        t_sort.cap = 2 * n < 4096 ? 4096 : 2 * n;
        t_sort.buf = (kern::Cmd*)_aligned_malloc(t_sort.cap * sizeof(kern::Cmd), 64);
        if (!t_sort.buf) { t_sort.cap = 0; g_vSort.unverified.fetch_add(1, std::memory_order_relaxed); check = false; }
    }
    bool contract = true;
    if (check && n) {
        memcpy(t_sort.buf, dst + lo, n * sizeof(kern::Cmd));
        memcpy(t_sort.buf + n, src + lo, n * sizeof(kern::Cmd));
        contract = n <= 7 || memcmp(t_sort.buf, t_sort.buf + n, n * sizeof(kern::Cmd)) == 0;
        kern::cmd_sort(t_sort.buf, t_sort.buf + n, 0, (int32_t)n - 1);
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 32) t_sort.buf[n - 1].c ^= 1;
#endif
    }
    t_sortIn = true;
    o_CmdSort(dst, src, lo, hi);                         // the game always gets the original result in this build
    t_sortIn = false;
    if (!check) return;
    g_vSort.verified.fetch_add(1, std::memory_order_relaxed);
    if (!contract || (n && memcmp(t_sort.buf, dst + lo, n * sizeof(kern::Cmd)) != 0)) {
        if (fin_fail(g_vSort)) {
            size_t k = 0; while (k < n && memcmp(&t_sort.buf[k], &dst[lo + k], sizeof(kern::Cmd)) == 0) ++k;
            logf("VERIFY MISMATCH cmd_sort: %zu entries (lo %d hi %d), dst == src at entry %s, first differing entry %lld", n, lo, hi,
                 contract ? "yes" : "NO", k < n ? (long long)k : -1LL);
        }
    } else {
        g_vSort.ok.fetch_add(1, std::memory_order_relaxed);
    }
}

#endif  // VERIFY_EQUIVALENCE

// Only the sort's entry is patched. GatherCommands, its two calls and the sort's body keep their bytes, so code that
// walks them (XivAlexander's CrowdFix > GatherUsedCommands) still resolves, and its own calls of the sort get this one.
static bool cmdsort_setup(uint8_t* base, bool avx2)
{
    if (!avx2) { logf("cmd_sort: AVX2 not available - NOT hooked (original kept)"); return false; }
    if (!g_res.ok[aob::T_CMDSORT]) { logf("cmd_sort: %s - NOT hooked", g_res.why[aob::T_CMDSORT]); return false; }
    if (!range_ok(base, kRangeGather)) return false;
    for (uint32_t off : aob::kGatherLocalSortOff)
        if (aob::rel32_target(g_res.im, kRangeGather.rva + off) != kHookCmdSort.rva) { logf("cmd_sort: GatherCommands no longer calls the sort - NOT hooked"); return false; }
    o_CmdSort = (PFN_CmdSort)install_hook(base, kHookCmdSort, (void*)&hk_CmdSort);
    if (o_CmdSort) {
        feat_track(F_CMDSORT);
        logf("cmd_sort: sort entry only, called by GatherCommands +0x%X (sorted: kept; <= 7 insertion, <= %d merge, else radix)", g_res.gather, kern::kCmdMergeMax);
    }
    return o_CmdSort != nullptr;
}

static void cmdsort_bind(const aob::Result& r)
{
    kHookCmdSort.rva = r.ok[aob::T_CMDSORT] ? r.rva[aob::T_CMDSORT] : 0u;
    kRangeGather.rva = r.ok[aob::T_CMDSORT] ? r.gatherSite : 0u;
}
static bool cmdsort_install(uint8_t* base, const CpuCaps& cpu) { return cmdsort_setup(base, cpu.avx2); }
static bool cmdsort_installed() { return o_CmdSort != nullptr; }
#ifdef VERIFY_EQUIVALENCE
static FStats* cmdsort_fstats() { return &g_vSort; }
#endif
static void cmdsort_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_CMDSORT]) logf("aob: command merge sort +0x%X (from the calls of GatherCommands +0x%X)", r.rva[aob::T_CMDSORT], r.gather);
}
static const FeatureOps kOps_CmdSort = {cmdsort_bind, cmdsort_install, nullptr, nullptr, "cmd_sort", "cmdSort", cmdsort_installed, nullptr, cmdsort_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , cmdsort_fstats
#endif
};
