#pragma once

// ------------------------------------------------------------------------------------------------
// SST caller-side batch prefilter (report section 4.15)
// RayIntersectFunctor.IntersectCheckMaterial (ICM, 0x14213AA80; caller of 99.7% of SST calls, main thread) is
// replaced by kern::icm_batched (icm_batch.h): the same loop, but the SST X/Z early-out is evaluated 4 triangles at a
// time and SST is called only for the survivors - through the original SST, or its trampoline when SST is hooked, so
// the X/Z test is not repeated.
// Only for the functor family IDA Q3 covered: vtbl[1] == the delegate thunk 0x14213BB90 and [f+0x40] == one of its
// four callbacks. Anything else runs the original ICM (counted as a fallback).
// VERIFY build: the game always gets the original ICM. Before it runs, the filtered triangles of the call go through
// the same batches; every lane decision must equal the scalar replica, every X/Z-rejected lane must be one where the
// original SST returns 0 without touching sentinel outputs, and every SST hit must write n and t. After the original
// ICM, s, d, the functor's mask/value and *vref must be unchanged (the IDA Q3 premise, checked in game).
// ------------------------------------------------------------------------------------------------
// mov rax, rsp ; mov [rax+0x20], r9  (7 bytes, no rip-relative operand; the loop head is at +0x70)
static HookDef kHookICM = {"IntersectCheckMaterial", 0, 7, -1, 0, aob::P_ICM, F_ICM};
typedef uint32_t (*PFN_ICM)(void*, const uint8_t*, uint32_t, const float* const*, const float*, const float*, void*);
static PFN_ICM o_ICM;
static PFN_SST g_icmSst;               // original SST (its trampoline if SST is hooked)
static void* g_icmThunk;               // 0x14213BB90: mov r10,rcx; movsxd rcx,[rcx+0x48]; add rcx,r10; jmp [r10+0x40]
static void* g_icmCb[4];               // 0x14213BE80, 0x14213BEB0, 0x14213BD30, 0x14213BDA0 (IDA Q3)
static std::atomic<long long> g_icmFallbacks{0};
#ifdef SWIFTCAST_SELFTEST
static void* g_icmTestCb;              // self-test recorder, accepted like the four game callbacks
#endif

static inline bool icm_known(void* f)
{
    if ((*(void***)f)[1] != g_icmThunk) return false;
    void* fn; memcpy(&fn, (uint8_t*)f + 0x40, 8);
    return fn == g_icmCb[0] || fn == g_icmCb[1] || fn == g_icmCb[2] || fn == g_icmCb[3]
#ifdef SWIFTCAST_SELFTEST
           || (fn && fn == g_icmTestCb)
#endif
        ;
}

#ifndef VERIFY_EQUIVALENCE
KERN_TARGET("sse4.1")
static uint32_t hk_ICM(void* f, const uint8_t* tris, uint32_t count, const float* const* vref, const float* s, const float* d, void* a7)
{
    feat_seen(F_ICM);
    if (!icm_known(f)) { g_icmFallbacks.fetch_add(1, std::memory_order_relaxed); return o_ICM(f, tris, count, vref, s, d, a7); }
    return kern::icm_batched(f, tris, count, vref, s, d, a7, g_icmSst, g_xz);
}
#else
struct IcmStats {
    std::atomic<long long> calls{0}, tris{0}, rejXz{0}, compared{0}, hits{0};
    std::atomic<long long> laneMismatch{0}, origMismatch{0}, hitNoWrite{0}, inputChanged{0}, logged{0};
};
static IcmStats g_vICM;
#ifdef SWIFTCAST_SELFTEST
static float g_icmTestRadiusScale = 1.0f;   // negative test: != 1 corrupts the lane decisions
#endif
static long long icm_mismatches()
{
    return g_vICM.laneMismatch.load() + g_vICM.origMismatch.load() + g_vICM.hitNoWrite.load() + g_vICM.inputChanged.load();
}

struct IcmVerifyLaneCb {
    const float* s;
    const float* d;
    long long* nTri;
    long long* nRej;
    long long* nHit;

    template <class PtrArr>
    KERN_TARGET("sse4.1")
    void operator()(PtrArr P, const uint32_t* idx, int m, int rej) const
    {
        static const uint32_t kSent = 0x7FA0BEEFu;   // NaN payload no float operation produces
        for (int j = 0; j < m; ++j) {
            const bool lane = ((rej >> j) & 1) != 0;
            const bool scalar = kern::sst_xz_reject(g_xz, s, d, P[j][0], P[j][1], P[j][2]);
            alignas(16) float n[4], t[4];
            for (int q = 0; q < 4; ++q) { memcpy(&n[q], &kSent, 4); memcpy(&t[q], &kSent, 4); }
            const char r = g_icmSst(s, d, P[j][0], P[j][1], P[j][2], n, t);   // pure: writes only n and t (IDA Q3)
            uint32_t nb[3], tb;
            memcpy(nb, n, 12); memcpy(&tb, t, 4);
            const bool noneWritten = nb[0] == kSent && nb[1] == kSent && nb[2] == kSent && tb == kSent;
            const bool allWritten = nb[0] != kSent && nb[1] != kSent && nb[2] != kSent && tb != kSent;
            const char* what = nullptr;
            ++(*nTri);
            if (lane != scalar) { g_vICM.laneMismatch.fetch_add(1); what = "lane decision != scalar replica"; }
            if (lane) {
                ++(*nRej);
                if (r != 0 || !noneWritten) { g_vICM.origMismatch.fetch_add(1); what = "lane rejected but the original SST hit or wrote an output"; }
            } else if (r) {
                ++(*nHit);
                if (!allWritten) { g_vICM.hitNoWrite.fetch_add(1); what = "SST hit without writing all of n and t"; }
            }
            if (what) {
                g_verifyFail.store(true);
                if (g_vICM.logged.fetch_add(1) < g_cfg.verifyLogMax)
                    logf("VERIFY MISMATCH ICM: %s (lane %d scalar %d original ret %d n %08X %08X %08X t %08X) tri %u | s=(%.9g,%.9g,%.9g,r=%.9g) "
                         "d=(%.9g,%.9g,%.9g) v0=(%.9g,%.9g,%.9g) v1=(%.9g,%.9g,%.9g) v2=(%.9g,%.9g,%.9g)", what, (int)lane, (int)scalar, (int)r,
                         nb[0], nb[1], nb[2], tb, idx[j], s[0], s[1], s[2], s[3], d[0], d[1], d[2], P[j][0][0], P[j][0][1], P[j][0][2],
                         P[j][1][0], P[j][1][1], P[j][1][2], P[j][2][0], P[j][2][1], P[j][2][2]);
            }
        }
    }
};

KERN_TARGET("sse4.1")
static void icm_verify_lanes(void* f, const uint8_t* tris, uint32_t count, const float* const* vref, const float* s, const float* d)
{
    uint64_t mask, val;
    kern::icm_mask_val(f, &mask, &val);
    kern::XzBatch xb;
    kern::xz_batch_setup(g_xz, s, d, xb);
#ifdef SWIFTCAST_SELFTEST
    xb.R = _mm_mul_ps(xb.R, _mm_set1_ps(g_icmTestRadiusScale));
#endif
    long long nTri = 0, nRej = 0, nHit = 0;
    IcmVerifyLaneCb cb{s, d, &nTri, &nRej, &nHit};
    kern::icm_batches(tris, count, mask, val, vref, xb, cb);
    g_vICM.tris.fetch_add(nTri, std::memory_order_relaxed);
    g_vICM.rejXz.fetch_add(nRej, std::memory_order_relaxed);
    g_vICM.compared.fetch_add(nRej, std::memory_order_relaxed);
    g_vICM.hits.fetch_add(nHit, std::memory_order_relaxed);
}

KERN_TARGET("sse4.1")
static uint32_t hk_ICM(void* f, const uint8_t* tris, uint32_t count, const float* const* vref, const float* s, const float* d, void* a7)
{
    feat_seen(F_ICM);
    const long long idx = g_vICM.calls.fetch_add(1, std::memory_order_relaxed);
    if (!icm_known(f)) { g_icmFallbacks.fetch_add(1, std::memory_order_relaxed); return o_ICM(f, tris, count, vref, s, d, a7); }
    if (!count) return o_ICM(f, tris, count, vref, s, d, a7);
    if (g_cfg.verifyMaxCalls <= 0 || idx < g_cfg.verifyMaxCalls) icm_verify_lanes(f, tris, count, vref, s, d);
    float sd[7];
    memcpy(sd, s, 16); memcpy(sd + 4, d, 12);
    uint64_t mv[2], mv2[2];
    kern::icm_mask_val(f, &mv[0], &mv[1]);
    const float* vb = *vref;
    const uint32_t r = o_ICM(f, tris, count, vref, s, d, a7);   // the game always gets the original result in this build
    kern::icm_mask_val(f, &mv2[0], &mv2[1]);
    if (memcmp(sd, s, 16) != 0 || memcmp(sd + 4, d, 12) != 0 || mv[0] != mv2[0] || mv[1] != mv2[1] || vb != *vref) {
        g_vICM.inputChanged.fetch_add(1);
        g_verifyFail.store(true);
        if (g_vICM.logged.fetch_add(1) < g_cfg.verifyLogMax)
            logf("VERIFY MISMATCH ICM: s, d, the material mask/value or *vref changed during the original call (IDA Q3 premise broken)");
    }
    return r;
}
#endif  // VERIFY_EQUIVALENCE

// Installs the ICM hook. Must run after the SST hook (survivors then call the SST trampoline).
static bool icm_setup(uint8_t* base, bool sse41)
{
    if (!sse41) { logf("icm: SSE4.1 not available - NOT hooked"); return false; }
    // ICM (the twin without a call to SST at +0xDE rejected), the delegate thunk and its four callbacks: resolver
    if (!g_res.ok[aob::T_ICM] || g_res.im.base != base) { logf("icm: %s - NOT hooked", g_res.why[aob::T_ICM]); return false; }
    if (!aob::fn_calls(g_res.im, kHookICM.rva, kHookSST.rva)) {
        logf("icm: ICM no longer calls IntersectSweptSphereTriangle - NOT hooked");
        return false;
    }
    if (!sst_v2_setup(base)) return false;   // X/Z constants, also when SST itself is not hooked
    g_icmThunk = base + g_res.icmThunk;
    for (int i = 0; i < 4; ++i) g_icmCb[i] = base + g_res.icmCb[i];
    g_icmSst = o_SST ? o_SST : (PFN_SST)(base + kHookSST.rva);
    o_ICM = (PFN_ICM)install_hook(base, kHookICM, (void*)&hk_ICM);
    if (o_ICM) { feat_track(F_ICM); logf("icm: IntersectCheckMaterial batched (4-wide X/Z early-out), survivors call %s", o_SST ? "the SST trampoline" : "the original SST"); }
    return o_ICM != nullptr;
}

static void icm_bind(const aob::Result& r) { kHookICM.rva = r.ok[aob::T_ICM] ? r.rva[aob::T_ICM] : 0u; }
static bool icm_install(uint8_t* base, const CpuCaps& cpu) { return icm_setup(base, cpu.sse41); }
static void icm_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_ICM]) logf("aob: icm thunk +0x%X callbacks +0x%X +0x%X +0x%X +0x%X", r.icmThunk, r.icmCb[0], r.icmCb[1], r.icmCb[2], r.icmCb[3]);
}
static const FeatureOps kOps_Icm = {icm_bind, icm_install, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, icm_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , nullptr
#endif
};
