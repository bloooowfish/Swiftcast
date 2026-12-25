#pragma once

// ------------------------------------------------------------------------------------------------
// SoftwareOcclusionInner (SSE / AVX) + occl_snapshot (PrepareOcclusion post-copy)
// ------------------------------------------------------------------------------------------------
static HookDef kHookOCCL = {"SoftwareOcclusionInner", 0, 5, -1, 0, aob::P_OCCL, F_OCCL};       // mov [rsp+8],rbx
static HookDef kHookPrep = {"PrepareOcclusion", 0, 7, -1, 0, aob::P_PREP, -1};                     // mov r11,rsp; mov [r11+18h],rbx
static RangeDef kRangePrepW = {"PrepareOcclusion (matrix stores +0x1F4)", aob::P_PREP, 0};

typedef void* (*PFN_OCCL)(const uint8_t*, __m128*, __m128*, const float*);
typedef uint64_t (*PFN_Prep)(uint8_t*);
static PFN_OCCL o_OCCL;
static PFN_Prep o_Prep;
static bool g_occlUseAvx;

// occl snapshot (double-buffered; the kernel uses it only when the job's mgr is the one PrepareOcclusion copied)
struct OcclSnap { alignas(64) float m[36]; const uint8_t* mgr; };
static OcclSnap g_occlSnap[2];
static unsigned g_occlFlip;
struct alignas(64) OcclCur { std::atomic<const OcclSnap*> p{nullptr}; };
static OcclCur g_occlCur;
static std::atomic<long long> g_occlPrepCalls{0};
static bool g_occlSnapOn;          // PrepareOcclusion hooked: occl kernels read the copy
static int g_occlXaddPatched = 0;  // C-C8: number of runtime-switchable lock xadd bypasses installed (0 or 4)
static std::atomic<int> g_cullMod{-1};   // CullingManager & 63, logged from the first PrepareOcclusion call (its rcx)

// occl diagnosis (report section 5.4): CullingManager is a 16-byte aligned heap object; log where it landed. The
// manager is PrepareOcclusion's rcx, so no global of the image is needed (it used to be read from a fixed rva).
static void note_culling_mgr(const uint8_t* mgr)
{
    if (g_cullMod.load(std::memory_order_relaxed) >= 0 || !mgr) return;
    g_cullMod.store((int)((uintptr_t)mgr & 63));
    logf("CullingManager at %p: mgr & 63 = %d (16/32/48 put +0x2630 on the lock-xadd counter line)", mgr, (int)((uintptr_t)mgr & 63));
}

static inline const uint8_t* occl_src(const uint8_t* m)
{
    const OcclSnap* s = g_occlCur.p.load(std::memory_order_acquire);
    return (s && s->mgr == m) ? (const uint8_t*)s->m - kern::kOcclSnapOff : m;
}

// occl_snapshot ON/OFF at run time: the flag is read again after the copy is published, and the switch stores the flag
// before clearing the pointer (all seq_cst), so a snapshot published by a PrepareOcclusion that raced with OFF is
// withdrawn by one of the two; with OFF the kernels read mgr itself (the original layout).
static void gpu_perceptual_note_camera(const uint8_t* cullMgr);

static uint64_t hk_Prep(uint8_t* mgr)
{
    note_culling_mgr(mgr);
    g_occlCur.p.store(nullptr, std::memory_order_seq_cst);   // while the original writes, readers use mgr itself
    const uint64_t r = o_Prep(mgr);
    nt_add(g_occlPrepCalls, 1);                               // one PrepareOcclusion at a time (IDA Q2)
    gpu_perceptual_note_camera(mgr);
    if (!g_feat[F_OCCLSNAP].on.load(std::memory_order_seq_cst)) return r;
    feat_seen(F_OCCLSNAP);
    OcclSnap* s = &g_occlSnap[g_occlFlip ^= 1u];
    memcpy(s->m, mgr + kern::kOcclSnapOff, kern::kOcclSnapLen);
    s->mgr = mgr;
    g_occlCur.p.store(s, std::memory_order_seq_cst);
    if (!g_feat[F_OCCLSNAP].on.load(std::memory_order_seq_cst)) g_occlCur.p.store(nullptr, std::memory_order_seq_cst);
    return r;
}
static void occl_snapshot_off() { g_occlCur.p.store(nullptr, std::memory_order_seq_cst); }

#ifndef VERIFY_EQUIVALENCE

KERN_TARGET("avx") static void* hk_OCCL_avx(const uint8_t* m, __m128* s, __m128* c, const float* v) { feat_seen(F_OCCL); return kern::occl_avx(m, s, c, v); }
static void* hk_OCCL_sse(const uint8_t* m, __m128* s, __m128* c, const float* v) { feat_seen(F_OCCL); return kern::occl_sse(m, s, c, v); }
KERN_TARGET("avx") static void* hk_OCCL_avx_snap(const uint8_t* m, __m128* s, __m128* c, const float* v) { feat_seen(F_OCCL); return kern::occl_avx(occl_src(m), s, c, v); }
static void* hk_OCCL_sse_snap(const uint8_t* m, __m128* s, __m128* c, const float* v) { feat_seen(F_OCCL); return kern::occl_sse(occl_src(m), s, c, v); }

#else  // VERIFY_EQUIVALENCE

static KStats g_vOCCL;
static FStats g_vSnap;

// called by occl_verify for every verified occl call that read the snapshot.
static void snap_check(const uint8_t* m, const uint8_t* src)
{
    g_vSnap.calls.fetch_add(1, std::memory_order_relaxed);
    if (src == m) { g_vSnap.fallbacks.fetch_add(1, std::memory_order_relaxed); return; }   // no current copy for this mgr
    g_vSnap.verified.fetch_add(1, std::memory_order_relaxed);
    if (memcmp(src + kern::kOcclSnapOff, m + kern::kOcclSnapOff, kern::kOcclSnapLen) != 0) {
        if (fin_fail(g_vSnap)) logf("VERIFY MISMATCH occl snapshot: copy of mgr %p +0x25B0..0x263F differs from the live matrices", m);
    } else {
        g_vSnap.ok.fetch_add(1, std::memory_order_relaxed);
    }
}

KERN_TARGET("avx") __declspec(noinline)
static void* occl_call_avx(const uint8_t* src, __m128* myScr, __m128* myClip, const float* v)
{
    return kern::occl_avx(src, myScr, myClip, v);
}

static void* occl_verify(const uint8_t* m, __m128* scr, __m128* clip, const float* v)
{
    feat_seen(F_OCCL);
    const long long idx = g_vOCCL.calls.fetch_add(1, std::memory_order_relaxed);
    if (!should_verify(g_vOCCL, idx)) return o_OCCL(m, scr, clip, v);
    __m128 myScr[8], myClip[8];
    const uint8_t* src = g_occlSnapOn ? occl_src(m) : m;      // the snapshot copy when PrepareOcclusion is hooked
    if (g_occlSnapOn) snap_check(m, src);
    void* rMine = g_occlUseAvx ? occl_call_avx(src, myScr, myClip, v) : kern::occl_sse(src, myScr, myClip, v);  // inputs read first
    void* rOrig = o_OCCL(m, scr, clip, v);
#ifdef SWIFTCAST_SELFTEST
    if (g_finTestCorrupt & 65536) {
        const uint32_t bad = fbits(((const float*)scr)[0]) == 0x3F800000u ? 0x40000000u : 0x3F800000u;
        memcpy(&myScr[0], &bad, 4);
    }
#endif
    bool exact = rMine == rOrig, ok = rMine == rOrig;
    const float* a = (const float*)myScr; const float* b = (const float*)scr;
    const float* c = (const float*)myClip; const float* e = (const float*)clip;
    for (int i = 0; i < 32; ++i) {
        ok = close_enough(a[i], b[i], 1e-4f, &exact) && ok;
        ok = close_enough(c[i], e[i], 1e-4f, &exact) && ok;
    }
    g_vOCCL.compared.fetch_add(1, std::memory_order_relaxed);
    if (exact) g_vOCCL.bitExact.fetch_add(1, std::memory_order_relaxed);
    else if (ok) g_vOCCL.withinTol.fetch_add(1, std::memory_order_relaxed);
    else {
        g_vOCCL.mismatches.fetch_add(1);
        g_verifyFail.store(true);
        if (take_log_slot(g_vOCCL)) {
            int k = 0; while (k < 32 && fbits(a[k]) == fbits(b[k]) && fbits(c[k]) == fbits(e[k])) ++k;
            logf("VERIFY MISMATCH occl: ret %p vs %p | first diff float #%d: scr %.9g vs %.9g, clip %.9g vs %.9g | corner0 (%.9g %.9g %.9g)",
                 rMine, rOrig, k, k < 32 ? a[k] : 0.f, k < 32 ? b[k] : 0.f, k < 32 ? c[k] : 0.f, k < 32 ? e[k] : 0.f, v[0], v[1], v[2]);
        }
    }
    return rOrig;
}
static void* hk_OCCL_avx(const uint8_t* m, __m128* s, __m128* c, const float* v) { return occl_verify(m, s, c, v); }
static void* hk_OCCL_sse(const uint8_t* m, __m128* s, __m128* c, const float* v) { return occl_verify(m, s, c, v); }
static void* hk_OCCL_avx_snap(const uint8_t* m, __m128* s, __m128* c, const float* v) { return occl_verify(m, s, c, v); }
static void* hk_OCCL_sse_snap(const uint8_t* m, __m128* s, __m128* c, const float* v) { return occl_verify(m, s, c, v); }

#endif  // VERIFY_EQUIVALENCE

static bool occl_snapshot_setup(uint8_t* base)
{
    if (!g_res.ok[aob::T_PREP]) { logf("occl snapshot: %s - NOT hooked", g_res.why[aob::T_PREP]); return false; }
    if (!range_ok(base, kRangePrepW)) return false;
    g_feat[F_OCCLSNAP].on.store(1);                   // before the hook can run
    o_Prep = (PFN_Prep)install_hook(base, kHookPrep, (void*)&hk_Prep);
    if (o_Prep) {
        feat_ready(F_OCCLSNAP, true);
        feat_add_patch(F_OCCLSNAP, base + kHookPrep.rva);
        // C-C8: install 4 runtime-switchable bypass relays for dead write-only lock xadd counters (+0x2648/+0x264C)
        g_occlXaddPatched = 0;
        if (g_res.occlXaddOk) {
            for (int i = 0; i < 4; ++i) {
                uint8_t* site = base + g_res.occlXaddSites[i];
                uint8_t* og = stub_alloc(base, 32);
                if (!og) break;
                memcpy(og, site, 8);
                write_abs_jmp(og + 8, site + 8);
                FlushInstructionCache(GetCurrentProcess(), og, 22);
                uint8_t* sw = make_switch(base, site + 8);
                if (!sw) break;
                if (!patch_rel32(site, 0xE9, sw, 8)) break;
                feat_add_slot(F_OCCLSNAP, (void* volatile*)(sw + 8), site + 8, og);
                feat_add_patch(F_OCCLSNAP, site, 8);
                ++g_occlXaddPatched;
            }
        }
        feat_track(F_OCCLSNAP);
        logf("occl snapshot: PrepareOcclusion post-copy of mgr+0x25B0..0x263F (2 x 64-byte aligned buffers, %d xadd bypasses)",
             g_occlXaddPatched);
    } else {
        g_feat[F_OCCLSNAP].on.store(0);
    }
    return o_Prep != nullptr;
}

static void occl_bind(const aob::Result& r) { kHookOCCL.rva = r.ok[aob::T_OCCL] ? r.rva[aob::T_OCCL] : 0u; }
static bool occl_install(uint8_t* base, const CpuCaps&)
{
    if (!g_res.ok[aob::T_OCCL] || !prologue_ok(base, kHookOCCL)) {
        logf("occl kernel: %s - NOT hooked", g_res.ok[aob::T_OCCL] ? "prologue mismatch" : g_res.why[aob::T_OCCL]);
        return false;
    }
    if (g_cfg.occlSnap && !o_Prep) g_occlSnapOn = occl_snapshot_setup(base);   // before the occl hook
    void* d = g_occlSnapOn ? (g_occlUseAvx ? (void*)&hk_OCCL_avx_snap : (void*)&hk_OCCL_sse_snap) : (g_occlUseAvx ? (void*)&hk_OCCL_avx : (void*)&hk_OCCL_sse);
    o_OCCL = (PFN_OCCL)install_hook(base, kHookOCCL, d);
    if (o_OCCL) feat_track(F_OCCL);
    logf("occl kernel: %s%s", g_occlUseAvx ? "AVX (2 corners / ymm)" : "SSE", g_occlSnapOn ? ", reads the PrepareOcclusion snapshot" : "");
    return o_OCCL != nullptr;
}
static const FeatureOps kOps_Occl = {occl_bind, occl_install, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , nullptr
#endif
};

static void occlsnap_bind(const aob::Result& r) { kHookPrep.rva = r.ok[aob::T_PREP] ? r.rva[aob::T_PREP] : 0u; kRangePrepW.rva = kHookPrep.rva; }
static bool occlsnap_install(uint8_t* base, const CpuCaps&)
{
    if (!o_Prep) g_occlSnapOn = occl_snapshot_setup(base);
    return g_occlSnapOn;
}
static int occlsnap_requested() { return g_cfg.occlSnap; }
static void occlsnap_on_toggle(bool on) { if (!on) occl_snapshot_off(); }
static bool occlsnap_installed() { return g_occlSnapOn; }
static int occlsnap_extra_json(char* dst, size_t cap) { return snprintf(dst, cap, ", \"occl_prepare_calls\": %lld, \"occl_xadd_bypasses\": %d", g_occlPrepCalls.load(), g_occlXaddPatched); }
#ifdef VERIFY_EQUIVALENCE
static FStats* occlsnap_fstats() { return &g_vSnap; }
#endif
static const FeatureOps kOps_OcclSnap = {occlsnap_bind, occlsnap_install, occlsnap_requested, occlsnap_on_toggle, "occl_snapshot", "occlSnap", occlsnap_installed, occlsnap_extra_json, nullptr, nullptr, "occl kernels read mgr itself"
#ifdef VERIFY_EQUIVALENCE
    , occlsnap_fstats
#endif
};
