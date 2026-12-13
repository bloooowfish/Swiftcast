#pragma once

// ------------------------------------------------------------------------------------------------
// unpackQuaternion40 SSSE3 decode
// ------------------------------------------------------------------------------------------------
static HookDef kHookQ40 = {"unpackQuaternion40", 0, 12, 8, 12, aob::P_Q40, F_Q40};             // sub rsp,38h; movss xmm0,[rip+X]
typedef uint64_t (*PFN_Q40)(const uint8_t*, __m128*);
static PFN_Q40 o_Q40;

#ifndef VERIFY_EQUIVALENCE

KERN_TARGET("ssse3")
static uint64_t hk_Q40(const uint8_t* p, __m128* out) { feat_seen(F_Q40); return kern::q40(p, out); }

#else  // VERIFY_EQUIVALENCE

static KStats g_vQ40;

KERN_TARGET("ssse3")
static uint64_t hk_Q40(const uint8_t* p, __m128* out)
{
    feat_seen(F_Q40);
    const long long idx = g_vQ40.calls.fetch_add(1, std::memory_order_relaxed);
    if (!should_verify(g_vQ40, idx)) return o_Q40(p, out);
    alignas(16) float mine[4];
    const uint64_t rMine = kern::q40(p, (__m128*)mine);
#ifdef SWIFTCAST_SELFTEST
    if (g_finTestCorrupt & 32768) mine[0] += 1.0f;
#endif
    const uint64_t rOrig = o_Q40(p, out);
    const float* o = (const float*)out;
    bool exact = rMine == rOrig, ok = rMine == rOrig;
    for (int i = 0; i < 4; ++i) ok = close_enough(mine[i], o[i], 1e-6f, &exact) && ok;
    g_vQ40.compared.fetch_add(1, std::memory_order_relaxed);
    if (exact) g_vQ40.bitExact.fetch_add(1, std::memory_order_relaxed);
    else if (ok) g_vQ40.withinTol.fetch_add(1, std::memory_order_relaxed);
    else {
        g_vQ40.mismatches.fetch_add(1);
        g_verifyFail.store(true);
        if (take_log_slot(g_vQ40))
            logf("VERIFY MISMATCH q40: bytes %02x %02x %02x %02x %02x | ret %llu vs %llu | opt (%.9g %.9g %.9g %.9g) orig (%.9g %.9g %.9g %.9g)",
                 p[0], p[1], p[2], p[3], p[4], (unsigned long long)rMine, (unsigned long long)rOrig, mine[0], mine[1], mine[2], mine[3],
                 o[0], o[1], o[2], o[3]);
    }
    return rOrig;
}

#endif  // VERIFY_EQUIVALENCE

static void q40_bind(const aob::Result& r) { kHookQ40.rva = r.ok[aob::T_Q40] ? r.rva[aob::T_Q40] : 0u; }
static bool q40_install(uint8_t* base, const CpuCaps& cpu)
{
    if (!cpu.ssse3) return false;
    o_Q40 = (PFN_Q40)install_hook(base, kHookQ40, (void*)&hk_Q40);
    if (o_Q40) feat_track(F_Q40);
    return o_Q40 != nullptr;
}
static const FeatureOps kOps_Q40 = {q40_bind, q40_install, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , nullptr
#endif
};
