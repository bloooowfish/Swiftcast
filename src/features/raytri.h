#pragma once

// ------------------------------------------------------------------------------------------------
// Ray vs leaf loops (0x14213AC20 and 0x14213B300): triangles judged 8 / 4 at a time, hits by the original
// ------------------------------------------------------------------------------------------------
// mov rax, rsp ; mov [rax+0x20], r9  /  mov r11, rsp ; mov [r11+0x20], r9. One feature, two slots: switched together.
// The first one carries the ICM signature: the resolver (and raytri_setup again) tells it from ICM by its +0xDE call target.
static HookDef kHookRtMat = {"ray vs leaf loop (material filter)", 0, 7, -1, 0, aob::P_ICM, F_RAYTRI};
static HookDef kHookRtAll = {"ray vs leaf loop (no filter)", 0, 7, -1, 0, aob::P_RT_LOOP, F_RAYTRI};
static RangeDef kRangeRtTri = {"IntersectRayTriangleWithNormal", aob::P_RT_TRI, 0};

typedef uint64_t (*PFN_RtLoop)(void*, const uint8_t*, uint32_t, const float* const*, const float*, const float*, void*);
static PFN_RtLoop o_RtMat, o_RtAll;
static kern::PFN_RayTri g_rtTri;  // 0x14213D3A0 itself: never modified, called for the triangles that pass the batch test

#ifndef VERIFY_EQUIVALENCE

KERN_TARGET("avx2")
static uint64_t hk_RtMat(void* f, const uint8_t* tris, uint32_t count, const float* const* vref, const float* s, const float* d, void* a7)
{
    feat_seen(F_RAYTRI);
    return kern::raytri_loop<true>(f, tris, count, vref, s, d, a7, g_rtTri);
}
KERN_TARGET("avx2")
static uint64_t hk_RtAll(void* f, const uint8_t* tris, uint32_t count, const float* const* vref, const float* s, const float* d, void* a7)
{
    feat_seen(F_RAYTRI);
    return kern::raytri_loop<false>(f, tris, count, vref, s, d, a7, g_rtTri);
}

#else  // VERIFY_EQUIVALENCE

static FStats g_vRt;

// both loops are pure up to their callback, so each call first runs twice with a recording functor (same material mask
// and value): our shipped loop and the original one. Number, order and every argument of the callbacks (vertex pointers,
// d, index, normal bits, t bits, a7) and the returned result must match. Then the original runs with the game's functor.
struct RtRec {
    void* const* vt; uint64_t pad; uint64_t mask, val;   // +0x10 / +0x18: read by the loop with the material filter
    uint64_t h; uint32_t cnt, idx[16];
};
static_assert(offsetof(RtRec, mask) == 0x10 && offsetof(RtRec, val) == 0x18, "functor layout");
static void rt_record(void* f, const float* v0, const float* v1, const float* v2, const float* d, uint32_t idx, float* n, float t, void* a7, int32_t* result)
{
    RtRec& r = *(RtRec*)f;
    uint32_t b[4]; memcpy(b, n, 12); memcpy(b + 3, &t, 4);
    const uint64_t v[8] = {(uint64_t)v0, (uint64_t)v1, (uint64_t)v2, (uint64_t)d, idx, b[0] | (uint64_t)b[1] << 32, b[2] | (uint64_t)b[3] << 32, (uint64_t)a7};
    for (uint64_t x : v) { r.h = (r.h ^ x) * 0x9E3779B97F4A7C15ull; r.h ^= r.h >> 29; }
    if (r.cnt < 16) r.idx[r.cnt] = idx;
    ++r.cnt;
    *result = (int32_t)idx;
}
static void* const kRtRecVt[2] = {nullptr, (void*)&rt_record};
KERN_TARGET("avx2")
static uint64_t rt_verify(bool mat, PFN_RtLoop orig, void* f, const uint8_t* tris, uint32_t count, const float* const* vref, const float* s, const float* d, void* a7)
{
    const long long idx = g_vRt.calls.fetch_add(1, std::memory_order_relaxed);
    if (fin_verify(g_vRt, idx)) {
        RtRec mine = {kRtRecVt};
        if (mat && count) { memcpy(&mine.mask, (const uint8_t*)f + 0x10, 8); memcpy(&mine.val, (const uint8_t*)f + 0x18, 8); }
        RtRec ref = mine;
        uint32_t rm = mat ? kern::raytri_loop<true>(&mine, tris, count, vref, s, d, a7, g_rtTri) : kern::raytri_loop<false>(&mine, tris, count, vref, s, d, a7, g_rtTri);
#ifdef SWIFTCAST_SELFTEST
        if ((g_finTestCorrupt & 64) && mine.cnt) mine.h ^= 1;
#endif
        const uint32_t ro = (uint32_t)orig(&ref, tris, count, vref, s, d, a7);
        g_vRt.verified.fetch_add(1, std::memory_order_relaxed);
        if (rm != ro || mine.cnt != ref.cnt || mine.h != ref.h) {
            if (fin_fail(g_vRt)) {
                uint32_t k = 0; while (k < 16 && k < mine.cnt && k < ref.cnt && mine.idx[k] == ref.idx[k]) ++k;
                uint32_t u[6]; memcpy(u, s, 12); memcpy(u + 3, d, 12);
                logf("VERIFY MISMATCH raytri (%s): %u triangles, hits %u vs original %u, result %d vs %d, hit lists agree up to #%u | s=%08X %08X %08X d=%08X %08X %08X",
                     mat ? "material loop" : "plain loop", count, mine.cnt, ref.cnt, (int)rm, (int)ro, k, u[0], u[1], u[2], u[3], u[4], u[5]);
            }
        } else {
            g_vRt.ok.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return orig(f, tris, count, vref, s, d, a7);         // the game always gets the original result in this build
}
KERN_TARGET("avx2")
static uint64_t hk_RtMat(void* f, const uint8_t* tris, uint32_t count, const float* const* vref, const float* s, const float* d, void* a7)
{
    feat_seen(F_RAYTRI);
    return rt_verify(true, o_RtMat, f, tris, count, vref, s, d, a7);
}
KERN_TARGET("avx2")
static uint64_t hk_RtAll(void* f, const uint8_t* tris, uint32_t count, const float* const* vref, const float* s, const float* d, void* a7)
{
    feat_seen(F_RAYTRI);
    return rt_verify(false, o_RtAll, f, tris, count, vref, s, d, a7);
}

#endif  // VERIFY_EQUIVALENCE

// Both loops or none. IntersectCheckMaterial has the same bytes as the first loop except for this call's target, so the
// target is checked once more right here: a loop that does not call the ray-triangle test is never touched.
static bool raytri_setup(uint8_t* base, bool avx2)
{
    if (!avx2) { logf("raytri: AVX2 not available - NOT hooked (original kept)"); return false; }
    if (!g_res.ok[aob::T_RAYTRI]) { logf("raytri: %s - NOT hooked", g_res.why[aob::T_RAYTRI]); return false; }
    if (!range_ok(base, kRangeRtTri)) return false;
    if (!aob::fn_calls(g_res.im, kHookRtMat.rva, kRangeRtTri.rva) || !aob::fn_calls(g_res.im, kHookRtAll.rva, kRangeRtTri.rva) ||
        kHookRtMat.rva == kHookICM.rva) {
        logf("raytri: a loop does not call IntersectRayTriangleWithNormal - NOT hooked");
        return false;
    }
    if (!prologue_ok(base, kHookRtMat) || !prologue_ok(base, kHookRtAll)) { logf("raytri: a loop no longer matches its signature - NOT hooked"); return false; }
    g_rtTri = (kern::PFN_RayTri)(base + kRangeRtTri.rva);
    o_RtMat = (PFN_RtLoop)install_hook(base, kHookRtMat, (void*)&hk_RtMat);
    o_RtAll = o_RtMat ? (PFN_RtLoop)install_hook(base, kHookRtAll, (void*)&hk_RtAll) : nullptr;
    if (!o_RtAll) {
        if (o_RtMat) {   // the first entry is already patched: send it to the original for good and report FAILED
            feature_set(F_RAYTRI, false);
            g_feat[F_RAYTRI].installed = g_feat[F_RAYTRI].runtime = false;
        }
        return false;
    }
    feat_track(F_RAYTRI);
    logf("raytri: both leaf loops, triangles judged 8 / 4 at a time, hits by IntersectRayTriangleWithNormal +0x%X", kRangeRtTri.rva);
    return true;
}

static void raytri_bind(const aob::Result& r)
{
    kHookRtMat.rva = r.ok[aob::T_RAYTRI] ? r.rtLoopMat : 0u;
    kHookRtAll.rva = r.ok[aob::T_RAYTRI] ? r.rtLoopAll : 0u;
    kRangeRtTri.rva = r.ok[aob::T_RAYTRI] ? r.rtTri : 0u;
}
static bool raytri_install(uint8_t* base, const CpuCaps& cpu) { return raytri_setup(base, cpu.avx2); }
static bool raytri_installed() { return o_RtAll != nullptr; }
#ifdef VERIFY_EQUIVALENCE
static FStats* raytri_fstats() { return &g_vRt; }
#endif
static void raytri_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_RAYTRI]) logf("aob: ray vs leaf loops +0x%X (material filter) / +0x%X, IntersectRayTriangleWithNormal +0x%X; IntersectCheckMaterial is +0x%X",
                                  r.rtLoopMat, r.rtLoopAll, r.rtTri, r.ok[aob::T_ICM] ? r.rva[aob::T_ICM] : 0u);
}
static const FeatureOps kOps_RayTri = {raytri_bind, raytri_install, nullptr, nullptr, "raytri", "raytri", raytri_installed, nullptr, raytri_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , raytri_fstats
#endif
};
