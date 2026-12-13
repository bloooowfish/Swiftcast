#pragma once

// ------------------------------------------------------------------------------------------------
// B-spline key decode replaced: 2 quaternions per AVX2 register
// ------------------------------------------------------------------------------------------------
static HookDef kHookQ32C = {"q32SplineKeys", 0, 5, -1, 0, aob::P_Q32C, F_Q32};                     // mov [rsp+20h],rsi
static RangeDef kRangeQ32C = {"q32 spline caller", aob::P_Q32C, 0};
static RangeDef kRangeQ32 = {"unpackQuaternion32", aob::P_Q32K, 0};

typedef uint64_t (*PFN_Q32C)(void*, uint8_t**, int32_t, int32_t, int32_t, __m128*);
static PFN_Q32C o_Q32C;
static kern::Q32K g_q32k;
[[maybe_unused]] static std::atomic<long long> g_q32Fallbacks{0};

#ifndef VERIFY_EQUIVALENCE

KERN_TARGET("avx2")
static uint64_t hk_Q32C(void* rcx, uint8_t** pp, int32_t n, int32_t deg, int32_t a5, __m128* out)
{
    feat_seen(F_Q32);
    const uintptr_t p = ((uintptr_t)*pp + 3) & ~(uintptr_t)3;
    if (deg >= 0) {
        const uint32_t cnt = (uint32_t)deg + 1u;
        const uint8_t* src = (const uint8_t*)(p + (intptr_t)(int32_t)(((uint32_t)a5 - (uint32_t)deg) << 2));
        if (cnt > 64 || ((uintptr_t)out & 15) || ranges_overlap(out, 16 * (size_t)cnt, pp, 8) || ranges_overlap(out, 16 * (size_t)cnt, src, 4 * (size_t)cnt)) {
            g_q32Fallbacks.fetch_add(1, std::memory_order_relaxed);
            return o_Q32C(rcx, pp, n, deg, a5, out);
        }
        *pp = (uint8_t*)p;
        kern::q32_batch(g_q32k, src, out, cnt);
    } else {
        *pp = (uint8_t*)p;
    }
    const uint32_t adv = (uint32_t)n * 4u + 4u;
    *pp += (intptr_t)(int32_t)adv;
    return adv;
}

#else  // VERIFY_EQUIVALENCE

static FStats g_vQ32;

// batch into a local array first (inputs read before the original runs), then the original; compare outputs,
// return value and the final cursor.
KERN_TARGET("avx2")
static uint64_t hk_Q32C(void* rcx, uint8_t** pp, int32_t n, int32_t deg, int32_t a5, __m128* out)
{
    feat_seen(F_Q32);
    const long long idx = g_vQ32.calls.fetch_add(1, std::memory_order_relaxed);
    const uintptr_t p = ((uintptr_t)*pp + 3) & ~(uintptr_t)3;
    const uint32_t adv = (uint32_t)n * 4u + 4u;
    const uintptr_t expPtr = p + (intptr_t)(int32_t)adv;
    uint32_t cnt = 0;
    const uint8_t* src = nullptr;
    alignas(16) __m128 mine[64];
    bool check = fin_verify(g_vQ32, idx);
    if (deg >= 0) {
        cnt = (uint32_t)deg + 1u;
        src = (const uint8_t*)(p + (intptr_t)(int32_t)(((uint32_t)a5 - (uint32_t)deg) << 2));
        const uint8_t* o = (const uint8_t*)out;
        auto ov = [](const void* a, size_t na, const void* b, size_t nb) { return (const uint8_t*)a < (const uint8_t*)b + nb && (const uint8_t*)b < (const uint8_t*)a + na; };
        if (cnt > 64 || ((uintptr_t)out & 15) || ov(o, 16 * (size_t)cnt, pp, 8) || ov(o, 16 * (size_t)cnt, src, 4 * (size_t)cnt)) {
            g_vQ32.fallbacks.fetch_add(1, std::memory_order_relaxed);    // perf runs the original for these
            check = false;
        } else if (ov(src, 4 * (size_t)cnt, pp, 8)) {
            g_vQ32.unverified.fetch_add(1, std::memory_order_relaxed);   // keys overlap the cursor: not batch-checkable up front
            check = false;
        }
        if (check) kern::q32_batch(g_q32k, src, mine, cnt);
#ifdef SWIFTCAST_SELFTEST
        if (check && (g_finTestCorrupt & 4)) ((uint32_t*)mine)[4 * (cnt - 1) + 1] ^= 1u;
#endif
    }
    const uint64_t r = o_Q32C(rcx, pp, n, deg, a5, out);   // the game always gets the original result in this build
    if (check) {
        g_vQ32.verified.fetch_add(1, std::memory_order_relaxed);
        const bool okOut = cnt == 0 || memcmp(mine, out, 16 * (size_t)cnt) == 0;
        const bool okRet = (uint32_t)r == adv, okPtr = (uintptr_t)*pp == expPtr;
        if (!okOut || !okRet || !okPtr) {
            if (fin_fail(g_vQ32)) {
                uint32_t key = 0; if (cnt) memcpy(&key, src, 4);
                logf("VERIFY MISMATCH q32 batch: degree %d n %d out %s ret %s (%llu vs %u) cursor %s | key0 %08X", deg, n, okOut ? "ok" : "DIFF",
                     okRet ? "ok" : "DIFF", (unsigned long long)r, adv, okPtr ? "ok" : "DIFF", key);
            }
        } else {
            g_vQ32.ok.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return r;
}

#endif  // VERIFY_EQUIVALENCE

static bool q32_setup(uint8_t* base, bool avx2)
{
    if (!avx2) { logf("q32 batch: AVX2 not available - NOT hooked (original kept)"); return false; }
    if (!g_res.ok[aob::T_Q32C]) { logf("q32 batch: %s - NOT hooked", g_res.why[aob::T_Q32C]); return false; }
    if (!range_ok(base, kRangeQ32C) || !range_ok(base, kRangeQ32)) return false;
    if (!aob::fn_calls(g_res.im, kHookQ32C.rva, kRangeQ32.rva)) { logf("q32 batch: caller no longer calls the kernel - NOT hooked"); return false; }
    kern::q32k_init(g_q32k, base, g_res.q32kRef);   // the 21 constants, decoded from the kernel's own operands
    o_Q32C = (PFN_Q32C)install_hook(base, kHookQ32C, (void*)&hk_Q32C);
    if (o_Q32C) { feat_track(F_Q32); logf("q32 batch: spline key decode 2 quaternions per AVX2 register"); }
    return o_Q32C != nullptr;
}

static void q32_bind(const aob::Result& r)
{
    kHookQ32C.rva = r.ok[aob::T_Q32C] ? r.rva[aob::T_Q32C] : 0u;
    kRangeQ32C.rva = kHookQ32C.rva;
    kRangeQ32.rva = r.ok[aob::T_Q32K] ? r.rva[aob::T_Q32K] : 0u;
}
static bool q32_install(uint8_t* base, const CpuCaps& cpu) { return q32_setup(base, cpu.avx2); }
static bool q32_installed() { return o_Q32C != nullptr; }
static int q32_extra_json(char* dst, size_t cap) { return snprintf(dst, cap, ", \"q32_fallbacks\": %lld", g_q32Fallbacks.load()); }
#ifdef VERIFY_EQUIVALENCE
static FStats* q32_fstats() { return &g_vQ32; }
#endif
static const FeatureOps kOps_Q32 = {q32_bind, q32_install, nullptr, nullptr, "q32_batch", "q32", q32_installed, q32_extra_json, nullptr, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , q32_fstats
#endif
};
