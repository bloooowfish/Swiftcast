#pragma once

// ------------------------------------------------------------------------------------------------
// ColliderMesh.Raycast -> IntersectRaySphere call-site no-sqrt hit test
// ------------------------------------------------------------------------------------------------
static RangeDef kRangeRs = {"IntersectRaySphere", aob::P_RS_FN, 0};
static RangeDef kRangeRsSite = {"ColliderMesh.Raycast (call site +0xCE)", aob::P_RS_CALLER, 0};
static uint32_t kRsSiteRva, kRsFnRva;

typedef char (*PFN_RaySphere)(const float*, const float*, const float*, float*);
static PFN_RaySphere o_RaySphere; // 0x14213E0C0 itself: the function is never modified, only one call site
static PFN_RaySphere g_rsCode;    // kern::kRaySphereCode copied into the stub page
static bool g_rsOn;

#ifdef VERIFY_EQUIVALENCE
static FStats g_vRs;

// our code (not reading or writing *out) and the original; the caller tests al only.
static char rs_verify(const float* o, const float* d, const float* s, float* out)
{
    const long long idx = g_vRs.calls.fetch_add(1, std::memory_order_relaxed);
    if (!fin_verify(g_vRs, idx)) return o_RaySphere(o, d, s, out);
    float in[11];
    memcpy(in, o, 12); memcpy(in + 3, d, 12); memcpy(in + 6, s, 16);
    char mine = g_rsCode(o, d, s, out);
#ifdef SWIFTCAST_SELFTEST
    if (g_finTestCorrupt & 8) mine = (char)(mine ^ 1);
#endif
    const char r = o_RaySphere(o, d, s, out);   // the game always gets the original result (and its *out) in this build
    g_vRs.verified.fetch_add(1, std::memory_order_relaxed);
    if ((uint8_t)mine != (uint8_t)r) {
        if (fin_fail(g_vRs)) {
            uint32_t u[10]; memcpy(u, in, 40);
            logf("VERIFY MISMATCH raysphere: no-sqrt %d original %d | o=%08X %08X %08X d=%08X %08X %08X s=%08X %08X %08X r=%08X", (int)(uint8_t)mine,
                 (int)(uint8_t)r, u[0], u[1], u[2], u[3], u[4], u[5], u[6], u[7], u[8], u[9]);
        }
    } else {
        g_vRs.ok.fetch_add(1, std::memory_order_relaxed);
    }
    return r;
}
#endif  // VERIFY_EQUIVALENCE

static bool raysphere_setup(uint8_t* base)
{
    if (!g_res.ok[aob::T_RAYSPHERE]) { logf("raysphere: %s - NOT patched", g_res.why[aob::T_RAYSPHERE]); return false; }
    if (!range_ok(base, kRangeRs) || !range_ok(base, kRangeRsSite)) return false;
    if (aob::rel32_target(g_res.im, kRsSiteRva) != kRsFnRva) { logf("raysphere: call site no longer calls IntersectRaySphere - NOT patched"); return false; }
    uint8_t* code = stub_alloc(base, sizeof(kern::kRaySphereCode));
    if (!code) { logf("raysphere: no near stub memory - NOT patched"); return false; }
    memcpy(code, kern::kRaySphereCode, sizeof(kern::kRaySphereCode));
    FlushInstructionCache(GetCurrentProcess(), code, sizeof(kern::kRaySphereCode));
    g_rsCode = (PFN_RaySphere)code;
    o_RaySphere = (PFN_RaySphere)(base + kRsFnRva);
#ifndef VERIFY_EQUIVALENCE
    void* const on = code;
#else
    void* const on = (void*)&rs_verify;
#endif
    uint8_t* sw = make_switch(base, on);
    if (!sw) { logf("raysphere: no near stub memory - NOT patched"); return false; }
    if (!patch_rel32(base + kRsSiteRva, 0xE8, sw, 5)) { logf("raysphere: call-site patch failed"); return false; }
    g_rsOn = true;
    feat_installed(F_RAYSPHERE, (void* volatile*)(sw + 8), on, (void*)o_RaySphere);
    feat_add_patch(F_RAYSPHERE, base + kRsSiteRva);
    logf("raysphere: call %p -> switch %p: %s / the original %p", base + kRsSiteRva, sw,
#ifndef VERIFY_EQUIVALENCE
         "branchless no-sqrt hit test",
#else
         "verify (no-sqrt code and the original, al compared)",
#endif
         (void*)o_RaySphere);
    return true;
}

static void raysphere_bind(const aob::Result& r)
{
    kRangeRs.rva = r.ok[aob::T_RAYSPHERE] ? r.rsFn : 0u;
    kRangeRsSite.rva = r.ok[aob::T_RAYSPHERE] ? r.rsSite : 0u;
    kRsSiteRva = kRangeRsSite.rva;
    kRsFnRva = kRangeRs.rva;
}
static bool raysphere_install(uint8_t* base, const CpuCaps&) { return raysphere_setup(base); }
static bool raysphere_installed() { return g_rsOn; }
#ifdef VERIFY_EQUIVALENCE
static FStats* raysphere_fstats() { return &g_vRs; }
#endif
static void raysphere_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_RAYSPHERE]) logf("aob: IntersectRaySphere +0x%X (from the call at +0x%X)", r.rsFn, r.rsSite);
}
static const FeatureOps kOps_RaySphere = {raysphere_bind, raysphere_install, nullptr, nullptr, "raysphere", "raySphere", raysphere_installed, nullptr, raysphere_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , raysphere_fstats
#endif
};
