#pragma once

// ------------------------------------------------------------------------------------------------
// IntersectSweptSphereTriangle prefilter (v1 / v2)
// ------------------------------------------------------------------------------------------------
static HookDef kHookSST = {"IntersectSweptSphereTriangle", 0, 7, -1, 0, aob::P_SST2, F_SST};    // mov rax,rsp; mov [rax+20h],rsi
typedef char (*PFN_SST)(const float*, const float*, const float*, const float*, const float*, float*, float*);
static PFN_SST o_SST;
static kern::SstXzConst g_xz;

// SST v2 constants: decoded by the resolver from the original's own rip-relative operands (+0xF7 / +0x119 / +0x14D)
// and checked bit for bit.
static bool sst_v2_setup(uint8_t* base)
{
    if (!g_res.ok[aob::T_SST2] || g_res.im.base != base) { logf("sst v2: IntersectSweptSphereTriangle not resolved - NOT hooked"); return false; }
    uint32_t one, eps, big;
    memcpy(&one, base + g_res.sstConst[0], 4); memcpy(&eps, base + g_res.sstConst[1], 4); memcpy(&big, base + g_res.sstConst[2], 4);
    if (one != kern::kSstXzOneBits || eps != kern::kSstXzEpsBits || big != kern::kSstXzBigBits) {
        logf("sst v2: unexpected constants %08X %08X %08X - NOT hooked", one, eps, big);
        return false;
    }
    float f1, fe, fb; memcpy(&f1, &one, 4); memcpy(&fe, &eps, 4); memcpy(&fb, &big, 4);
    g_xz = kern::sst_xz_const(f1, fe, fb);
    return true;
}

#ifndef VERIFY_EQUIVALENCE

static char hk_SST(const float* s, const float* d, const float* a, const float* b, const float* c, float* n, float* t)
{
    feat_seen(F_SST);
    if (kern::sst_prefilter(s, d, a, b, c) != kern::SST_PASS) return 0;
    return o_SST(s, d, a, b, c, n, t);
}
// v2: skip the call exactly when the original would return 0 from its X/Z test (no output written there).
KERN_TARGET("sse4.1") static char hk_SST_v2(const float* s, const float* d, const float* a, const float* b, const float* c, float* n, float* t)
{
    feat_seen(F_SST);
    if (kern::sst_xz_reject(g_xz, s, d, a, b, c)) return 0;
    return o_SST(s, d, a, b, c, n, t);
}

#else  // VERIFY_EQUIVALENCE

static KStats g_vSST;

// v2 (sst_prefilter=2): every call the X/Z replica rejects must be one where the original returns 0 AND leaves the
// outNormal / t buffers untouched (snapshot compare). Calls it passes run the original (identical by construction).
KERN_TARGET("sse4.1")
static char sst_verify_v2(const float* s, const float* d, const float* a, const float* b, const float* c, float* n, float* t, long long idx)
{
    if (!kern::sst_xz_reject(g_xz, s, d, a, b, c)) {
        g_vSST.rej[0].fetch_add(1, std::memory_order_relaxed);
        return o_SST(s, d, a, b, c, n, t);
    }
    g_vSST.rejXz.fetch_add(1, std::memory_order_relaxed);
    if (!should_verify(g_vSST, idx)) return o_SST(s, d, a, b, c, n, t);
    float nBefore[3], tBefore;
    memcpy(nBefore, n, 12); memcpy(&tBefore, t, 4);
    const char r = o_SST(s, d, a, b, c, n, t);  // the game always gets the original result in this build
    g_vSST.compared.fetch_add(1, std::memory_order_relaxed);
    bool wrote = memcmp(nBefore, n, 12) != 0 || memcmp(&tBefore, t, 4) != 0;
#ifdef SWIFTCAST_SELFTEST
    if (g_finTestCorrupt & 16384) wrote = true;
#endif
    if (r != 0 || wrote) {
        g_vSST.mismatches.fetch_add(1);
        g_verifyFail.store(true);
        if (take_log_slot(g_vSST))
            logf("VERIFY MISMATCH SST v2: X/Z replica rejected but original returned %d, outputs %s | s=(%.9g,%.9g,%.9g,r=%.9g) "
                 "d=(%.9g,%.9g,%.9g) v0=(%.9g,%.9g,%.9g) v1=(%.9g,%.9g,%.9g) v2=(%.9g,%.9g,%.9g)",
                 (int)r, wrote ? "WRITTEN" : "untouched", s[0], s[1], s[2], s[3], d[0], d[1], d[2], a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]);
    } else {
        g_vSST.bitExact.fetch_add(1, std::memory_order_relaxed);
    }
    return r;
}

static char hk_SST(const float* s, const float* d, const float* a, const float* b, const float* c, float* n, float* t)
{
    feat_seen(F_SST);
    const long long idx = g_vSST.calls.fetch_add(1, std::memory_order_relaxed);
    if (g_cfg.sst == 2) return sst_verify_v2(s, d, a, b, c, n, t, idx);
    const int pf = kern::sst_prefilter(s, d, a, b, c);
    g_vSST.rej[pf].fetch_add(1, std::memory_order_relaxed);
    if (pf == kern::SST_PASS || !should_verify(g_vSST, idx)) {
        return o_SST(s, d, a, b, c, n, t);      // pass-through: identical by construction
    }
    float nBefore[3], tBefore;
    memcpy(nBefore, n, 12); memcpy(&tBefore, t, 4);
    const char r = o_SST(s, d, a, b, c, n, t);  // the game always gets the original result in this build
    g_vSST.compared.fetch_add(1, std::memory_order_relaxed);
    bool fail = r != 0;
#ifdef SWIFTCAST_SELFTEST
    if (g_finTestCorrupt & 16384) fail = true;
#endif
    if (fail) {
        g_vSST.mismatches.fetch_add(1);
        g_verifyFail.store(true);
        if (take_log_slot(g_vSST))
            logf("VERIFY MISMATCH SST: prefilter reason %d but original returned %d (t=%.9g) | s=(%.9g,%.9g,%.9g,r=%.9g) "
                 "d=(%.9g,%.9g,%.9g) v0=(%.9g,%.9g,%.9g) v1=(%.9g,%.9g,%.9g) v2=(%.9g,%.9g,%.9g)",
                 pf, (int)r, *t, s[0], s[1], s[2], s[3], d[0], d[1], d[2], a[0], a[1], a[2], b[0], b[1], b[2], c[0], c[1], c[2]);
    } else {
        g_vSST.bitExact.fetch_add(1, std::memory_order_relaxed);
        if (memcmp(nBefore, n, 12) != 0 || memcmp(&tBefore, t, 4) != 0) g_vSST.sideEffects.fetch_add(1, std::memory_order_relaxed);
    }
    return r;
}
KERN_TARGET("sse4.1")
static char hk_SST_v2(const float* s, const float* d, const float* a, const float* b, const float* c, float* n, float* t)
{
    feat_seen(F_SST);
    return hk_SST(s, d, a, b, c, n, t);   // mode is taken from g_cfg.sst
}

#endif  // VERIFY_EQUIVALENCE

static void sst_bind(const aob::Result& r) { kHookSST.rva = r.ok[aob::T_SST2] ? r.rva[aob::T_SST2] : 0u; }
static bool sst_install(uint8_t* base, const CpuCaps& cpu)
{
    if (g_cfg.sst == 1) {
        o_SST = (PFN_SST)install_hook(base, kHookSST, (void*)&hk_SST);
        if (o_SST) feat_track(F_SST);
        return o_SST != nullptr;
    }
    if (g_cfg.sst == 2) {
        if (!cpu.sse41) { logf("sst v2: SSE4.1 not available - NOT hooked"); return false; }
        if (sst_v2_setup(base)) o_SST = (PFN_SST)install_hook(base, kHookSST, (void*)&hk_SST_v2);
        if (o_SST) { feat_track(F_SST); logf("sst kernel: v2 (exact replica of the original X/Z early-out)"); }
        return o_SST != nullptr;
    }
    return false;
}
static void sst_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_SST2]) logf("aob: sst2 constants one/eps/big at +0x%X/+0x%X/+0x%X (bits %08X %08X %08X)", r.sstConst[0], r.sstConst[1],
                                r.sstConst[2], r.sstOneBits, r.sstEpsBits, r.sstBigBits);
}
static const FeatureOps kOps_Sst = {sst_bind, sst_install, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, sst_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , nullptr
#endif
};
