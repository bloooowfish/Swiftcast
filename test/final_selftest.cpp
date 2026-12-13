// final_selftest.cpp - F_Flip_Final hooks (swiftcast.cpp items 1-6) installed by the DLL's own setup functions on a
// DONT_RESOLVE mapping of the stock exe (a private copy-on-write image; the file on disk is never written), then driven
// through the patched entry points / call sites and compared with the ORIGINAL code of the same mapping.
// build.ps1 builds it twice:
//   final_selftest_perf.exe    the shipped detours/patches: every result must equal the original's, bit for bit
//   final_selftest_verify.exe  the VERIFY_EQUIVALENCE detours: 0 mismatches on the same data, the game-facing result is the
//                              original's, and a deliberate corruption of each comparison must be detected (negative tests)
// Both run every floating-point check under the default MXCSR and under FTZ|DAZ.
// Argument: bench (default) | retail | exe path; every address comes from the AOB resolver (EVERCOLD BENCH VAs below).
//   raysphere  call site 0x14213859E: its rel32 target (code copy / verify relay) vs IntersectRaySphere 0x14213E0C0
//   pose       hooked 0x141FC0320 vs its trampoline: whole arena + rax, incl. aliasing layouts (pose_copy_probe kinds)
//   q32        hooked 0x141FE4760 vs its trampoline: outputs, cursor, return; degrees -1..70, overlap fallbacks
//   occl       PrepareOcclusion hook (early-exit path) + occl kernel reading the snapshot vs the original occl on live mgr
//   pcb        synthetic PCB trees: leaf visit sequence + return through the replaced wrapper, final 3 KB buffer through
//              IntersectImpl, single leaves incl. numRaw+numCompressed > 256 (original-loop fallback), wrapper pass-through
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include <random>
#include <vector>
#include <algorithm>

__declspec(thread) static char g_tlsPad[0x40000];
static uint8_t* B;
static int g_fail;
static unsigned g_mx0;
static const unsigned kFtzDaz = 0x8040;

static void report(bool ok, const char* fmt, ...)
{
    char b[512];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    printf("  %-100s %s\n", b, ok ? "ok" : "FAIL");
    if (!ok) ++g_fail;
}
static inline uint32_t fb(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline float bf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static std::mt19937_64 g_rng(0xF1F1A1ull);
static float U(float a, float b) { return a + (b - a) * (float)((g_rng() >> 11) * (1.0 / 9007199254740992.0)); }
static float special()
{
    static const uint32_t v[] = {0x7FC00000u, 0xFFC00000u, 0x7FA00001u, 0x7F800000u, 0xFF800000u, 0x00000000u, 0x80000000u,
                                 0x00000001u, 0x80000001u, 0x007FFFFFu, 0x807FFFFFu, 0x00800000u, 0x80800000u, 0x7F7FFFFFu,
                                 0xFF7FFFFFu, 0x3F800000u, 0xBF800000u, 0x1F800000u, 0x5F800000u};
    return bf(v[g_rng() % (sizeof(v) / sizeof(v[0]))]);
}
#ifdef VERIFY_EQUIVALENCE
static void reset(FStats& k) { k.calls = 0; k.verified = 0; k.ok = 0; k.mismatches = 0; k.fallbacks = 0; k.unverified = 0; k.logged = 0; }
static void show(const char* n, FStats& k)
{
    printf("  [verify counters] %-10s calls %lld verified %lld ok %lld mismatches %lld fallbacks %lld unverified %lld\n", n, k.calls.load(),
           k.verified.load(), k.ok.load(), k.mismatches.load(), k.fallbacks.load(), k.unverified.load());
}
// negative test: with the corruption bit set, 'drive' must make the detour report mismatches; counters restored afterwards
template <class F> static void negative(const char* what, FStats& k, unsigned bit, F&& drive)
{
    const long long m0 = k.mismatches.load();
    g_finTestCorrupt = bit;
    drive();
    g_finTestCorrupt = 0;
    const long long got = k.mismatches.load() - m0;
    report(got > 0, "negative test %-28s deliberate corruption -> %lld mismatches detected", what, got);
    k.mismatches = m0;
    g_verifyFail.store(false);
}
#endif

// ================================================================ 5 raysphere
struct RsCase { float o[4], d[4], s[4]; };
static void unit(float* d)
{
    double x, y, z, l;
    do { x = U(-1, 1); y = U(-1, 1); z = U(-1, 1); l = x * x + y * y + z * z; } while (l < 1e-6 || l > 1);
    l = sqrt(l); d[0] = (float)(x / l); d[1] = (float)(y / l); d[2] = (float)(z / l); d[3] = 0;
}
static void rs_gen(RsCase& c, int mode)   // 0 natural, 1 tangent, 2 exact zeros, 3 specials, 4 raw bits
{
    if (mode == 4) { uint32_t* u = (uint32_t*)&c; for (int i = 0; i < 12; ++i) u[i] = (uint32_t)g_rng(); return; }
    for (int i = 0; i < 3; ++i) c.o[i] = U(-300, 300);
    c.o[3] = 0;
    unit(c.d);
    if (g_rng() % 8 == 0) for (int i = 0; i < 3; ++i) c.d[i] *= U(0.1f, 50.f);
    const float spread = (g_rng() & 1) ? 8.f : 80.f;
    for (int i = 0; i < 3; ++i) c.s[i] = c.o[i] + U(-spread, spread);
    c.s[3] = expf(U(logf(0.05f), logf(40.f)));
    if (mode == 1) {
        const float my = c.o[1] - c.s[1], mx = c.o[0] - c.s[0], mz = c.o[2] - c.s[2];
        const float b = (my * c.d[1] + mx * c.d[0]) + mz * c.d[2];
        const float m2 = (my * my + mx * mx) + mz * mz;
        const float r2 = m2 - b * b;
        float r = r2 > 0 ? sqrtf(r2) : 0.f;
        uint32_t u = fb(r); u += (int)(g_rng() % 9) - 4; r = bf(u);
        c.s[3] = (g_rng() & 7) == 0 ? -r : r;
        if (g_rng() & 1) for (int i = 0; i < 3; ++i) c.d[i] = -c.d[i];
    } else if (mode == 2) {
        const int k = (int)(g_rng() % 4);
        for (int i = 0; i < 3; ++i) c.s[i] = c.o[i];
        c.s[3] = k == 0 ? 0.f : k == 1 ? -0.f : k == 2 ? bf(1) : bf(0x80000001u);
        if (g_rng() & 1) for (int i = 0; i < 3; ++i) c.d[i] = (g_rng() & 1) ? 0.f : -0.f;
    } else if (mode == 3) {
        float* f[10] = {&c.o[0], &c.o[1], &c.o[2], &c.d[0], &c.d[1], &c.d[2], &c.s[0], &c.s[1], &c.s[2], &c.s[3]};
        const int n = 1 + (int)(g_rng() % 3);
        for (int j = 0; j < n; ++j) *f[g_rng() % 10] = special();
    }
}
static void test_raysphere()
{
    printf("\n[raysphere] call site +0x%X -> IntersectRaySphere +0x%X\n", g_res.rsSite, g_res.rsFn);
    g_cfg.raySphere = 1;
    if (!raysphere_setup(B)) { report(false, "raysphere_setup"); return; }
    int32_t rel; memcpy(&rel, B + kRsSiteRva + 1, 4);
    const uint8_t* T = B + kRsSiteRva + 5 + rel;
    const FeatState& rf = g_feat[F_RAYSPHERE];
    report(rf.installed && rf.runtime && rf.nslot == 1 && T + 8 == (const uint8_t*)rf.slot[0] && ((uintptr_t)rf.slot[0] & 7) == 0 &&
           rf.tramp[0] == (void*)o_RaySphere && feat_intact(F_RAYSPHERE), "call rel32 -> switch %p (8-byte aligned destination), OFF = the original %p", T,
           (void*)o_RaySphere);
#ifndef VERIFY_EQUIVALENCE
    report(T[0] == 0xFF && T[1] == 0x25 && jmp_dest(T) == (void*)g_rsCode && memcmp((const void*)g_rsCode, kern::kRaySphereCode, sizeof(kern::kRaySphereCode)) == 0,
           "switch -> code copy %p (%zu bytes, identical to kRaySphereCode)", (void*)g_rsCode, sizeof(kern::kRaySphereCode));
#else
    report(T[0] == 0xFF && T[1] == 0x25 && jmp_dest(T) == (void*)&rs_verify, "switch -> rs_verify");
#endif
    report(memcmp(B + kRsSiteRva + 5, "\x84\xc0\x0f\x84\xfe\x04\x00\x00", 8) == 0, "test al,al / je after the call untouched");
    const PFN_RaySphere viaSite = (PFN_RaySphere)T;
    static const char* kName[5] = {"natural", "tangent (disc ~ 0)", "exact zeros", "specials", "raw bits"};
    for (int mx = 0; mx < 2; ++mx) {
        long long n = 0, bad = 0, hits = 0;
        for (int mode = 0; mode < 5; ++mode)
            for (int i = 0; i < 400000; ++i) {
                RsCase c; rs_gen(c, mode);
                _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
                float out0 = bf(0x7FA0BEEFu), out1 = bf(0x7FA0BEEFu);
                const char r0 = o_RaySphere(c.o, c.d, c.s, &out0);
                const char r1 = viaSite(c.o, c.d, c.s, &out1);
                _mm_setcsr(g_mx0);
#ifndef VERIFY_EQUIVALENCE
                const bool ok = (uint8_t)r0 == (uint8_t)r1 && fb(out1) == 0x7FA0BEEFu;   // no store to *out
#else
                const bool ok = (uint8_t)r0 == (uint8_t)r1 && fb(out1) == fb(out0);      // the original ran: same al and *out
#endif
                ++n; hits += r0 != 0; bad += !ok;
            }
        report(bad == 0, "MXCSR %-8s %lld cases (%s ... %s), hit %.1f%%: mismatches %lld", mx ? "FTZ|DAZ" : "default", n, kName[0], kName[4],
               100.0 * hits / n, bad);
    }
#ifdef VERIFY_EQUIVALENCE
    show("raysphere", g_vRs);
    report(g_vRs.mismatches.load() == 0 && g_vRs.verified.load() == 4000000, "verify detour: every call compared, 0 mismatches");
    negative("raysphere (al flipped)", g_vRs, 8, [&] { for (int i = 0; i < 1000; ++i) { RsCase c; rs_gen(c, 0); float o; viaSite(c.o, c.d, c.s, &o); } });
#endif
    // runtime switch: OFF -> the call site reaches the original IntersectRaySphere (al AND its *out store); ON -> ours again
#ifdef VERIFY_EQUIVALENCE
    const long long rc0 = g_vRs.calls.load();
#endif
    report(feature_set(F_RAYSPHERE, false) == 1 && jmp_dest(T) == (void*)o_RaySphere, "runtime OFF: switch -> the original IntersectRaySphere");
    long long offBad = 0, offStores = 0;   // perf: our copy never stores *out, so a stored *out = the original ran
    for (int mx = 0; mx < 2; ++mx)
        for (int mode = 0; mode < 5; ++mode)
            for (int i = 0; i < 20000; ++i) {
                RsCase c; rs_gen(c, mode);
                _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
                float out0 = bf(0x7FA0BEEFu), out1 = bf(0x7FA0BEEFu);
                const char r0 = o_RaySphere(c.o, c.d, c.s, &out0), r1 = viaSite(c.o, c.d, c.s, &out1);
                _mm_setcsr(g_mx0);
                offBad += (uint8_t)r0 != (uint8_t)r1 || fb(out0) != fb(out1);
                offStores += fb(out1) != 0x7FA0BEEFu;
            }
    report(offBad == 0 && offStores > 0
#ifdef VERIFY_EQUIVALENCE
           && g_vRs.calls.load() == rc0
#endif
           , "runtime OFF: 200000 calls through the call site == original (al + *out, %lld stores), our code not entered", offStores);
    report(feature_set(F_RAYSPHERE, true) == 1, "runtime ON: switch -> ours again");
    long long onBad = 0;
    for (int i = 0; i < 20000; ++i) {
        RsCase c; rs_gen(c, i % 5);
        float out0 = bf(0x7FA0BEEFu), out1 = bf(0x7FA0BEEFu);
        const char r0 = o_RaySphere(c.o, c.d, c.s, &out0), r1 = viaSite(c.o, c.d, c.s, &out1);
#ifndef VERIFY_EQUIVALENCE
        onBad += (uint8_t)r0 != (uint8_t)r1 || fb(out1) != 0x7FA0BEEFu;
#else
        onBad += (uint8_t)r0 != (uint8_t)r1 || fb(out1) != fb(out0);
#endif
    }
    report(onBad == 0
#ifdef VERIFY_EQUIVALENCE
           && g_vRs.calls.load() == rc0 + 20000
#endif
           , "runtime ON: 20000 calls, the no-sqrt path again (perf: no *out store), mismatches %lld", onBad);
}

// ================================================================ 6 pose
static const size_t kArena = 0x20000;
static const size_t kPose = 0x1C000, kSkel = 0x1D000, kArr = 0x1D100, kSrc = 0x1000, kDst = 0x8000, kFlags = 0xF000;
static inline void put64(uint8_t* p, const void* v) { memcpy(p, &v, 8); }
enum Kind { DISJOINT, SAME, FL_IN_DST, FL_IN_SRC, FL_END_PTR_LO, FL_PTR_HI_N1, DST_COVERS_POSE, OVERLAP, KINDS };
static const char* kKindName[KINDS] = {"disjoint", "src == dst", "flags inside dst", "flags inside src", "flags end on pose+0x28",
                                       "flags = pose+0x2C (n=1)", "dst covers pose", "overlapping src/dst"};
static bool pose_build(uint8_t* a, int kind, int n, int srcAl, int dstAl, int flOff, int ovl)
{
    for (size_t i = 0; i < kArena; i += 8) { const uint64_t r = g_rng(); memcpy(a + i, &r, 8); }
    uint8_t* pose = a + kPose; uint8_t* skel = a + kSkel; uint8_t* arr = a + kArr;
    uint8_t* src = a + kSrc + srcAl; uint8_t* dst = a + kDst + dstAl; uint8_t* fl = a + kFlags + flOff;
    switch (kind) {
    case DISJOINT: break;
    case SAME: dst = src; break;
    case FL_IN_DST: if (!n) return false; fl = dst + 16 * (g_rng() % (3 * (size_t)n)) + (flOff & 15); if (fl + 4 * (size_t)n > a + kArena) return false; break;
    case FL_IN_SRC: if (!n) return false; fl = src + 16 * (g_rng() % (3 * (size_t)n)) + (flOff & 15); break;
    case FL_END_PTR_LO: if (!n) return false; fl = pose + 0x28 - 4 * ((size_t)n - 1); break;
    case FL_PTR_HI_N1: if (n != 1) return false; fl = pose + 0x2C; break;
    case DST_COVERS_POSE: {
        if (n < 3) return false;
        dst = pose - 0x40;
        put64(src + 0x40 + 0x28, a + kFlags + flOff);
        fl = a + kFlags;
        break;
    }
    case OVERLAP: if (!n) return false; dst = src + ovl; break;
    }
    put64(pose, skel); put64(pose + 8, dst); put64(pose + 0x28, fl);
    const int32_t nn = n; memcpy(skel + 0x30, &nn, 4);
    put64(arr, src);
    return true;
}
static void test_pose(bool avx2)
{
    printf("\n[pose] hkaPose::setPoseLocalSpace +0x%X\n", g_res.rva[aob::T_POSE]);
    g_cfg.pose = 1;
    if (!pose_setup(B, avx2)) { report(false, "pose_setup"); return; }
    const PFN_Pose hooked = (PFN_Pose)(B + kHookPose.rva);
    uint8_t* A = (uint8_t*)VirtualAlloc(nullptr, kArena, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    std::vector<uint8_t> snap(kArena), after(kArena);
    static const int kN[] = {0, 1, 2, 3, 7, 8, 15, 16, 63, 64, 100, 141, 256};
    long long cases = 0, bad = 0, overl = 0, perKind[KINDS] = {};
    for (int mx = 0; mx < 2; ++mx)
        for (int kind = 0; kind < KINDS; ++kind)
            for (int n : kN)
                for (int al = 0; al < 4; ++al)
                    for (int flOff = 0; flOff < 32; flOff += 4)
                        for (int ovl : {16, 32, 48, -16, -32, -48}) {
                            if (kind != OVERLAP && ovl != 16) continue;
                            if (!pose_build(A, kind, n, (al & 1) * 16, (al & 2) * 8, flOff, ovl)) continue;
                            memcpy(snap.data(), A, kArena);
                            _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
                            const uint64_t r0 = o_Pose(A + kPose, A + kArr);   // trampoline = original
                            memcpy(after.data(), A, kArena);
                            memcpy(A, snap.data(), kArena);
                            const uint64_t r1 = hooked(A + kPose, A + kArr);
                            _mm_setcsr(g_mx0);
                            ++cases; ++perKind[kind];
                            overl += kind == OVERLAP && (ovl < 0 ? -ovl : ovl) < 48 * n;
                            if (r0 != r1 || memcmp(after.data(), A, kArena) != 0) {
                                if (bad < 5) { size_t k = 0; while (k < kArena && after[k] == A[k]) ++k; printf("    MISMATCH %s n=%d al=%d fl=%d ovl=%d rax %llx/%llx byte +0x%zx\n", kKindName[kind], n, al, flOff, ovl, (unsigned long long)r0, (unsigned long long)r1, k); }
                                ++bad;
                            }
                        }
    for (int k = 0; k < KINDS; ++k) printf("    %-28s %6lld cases\n", kKindName[k], perKind[k]);
    report(bad == 0, "hooked entry vs trampoline, whole arena + rax, both MXCSR modes: %lld cases, mismatches %lld", cases, bad);
#ifndef VERIFY_EQUIVALENCE
    report(g_poseFallbacks.load() == overl, "fallbacks to the original = overlapping src/dst layouts: %lld (expected %lld)", g_poseFallbacks.load(), overl);
#else
    show("pose", g_vPose);
    report(g_vPose.mismatches.load() == 0 && g_vPose.verified.load() > 0 && g_vPose.fallbacks.load() == overl,
           "verify detour: 0 mismatches, %lld shadow-checked, %lld aliasing layouts original-only, %lld overlap fallbacks", g_vPose.verified.load(),
           g_vPose.unverified.load(), g_vPose.fallbacks.load());
    negative("pose (one dst byte)", g_vPose, 16, [&] {
        for (int i = 0; i < 50; ++i) { pose_build(A, DISJOINT, 64, 0, 0, 0, 16); hooked(A + kPose, A + kArr); }
    });
#endif
    // Runtime OFF -> ON toggle for Local and Model space
    {
        const PFN_Pose hookedModel = (PFN_Pose)(B + kHookPoseModel.rva);
#ifdef VERIFY_EQUIVALENCE
        const long long pc0 = g_vPose.calls.load();
#endif
        report(feature_set(F_POSE, false) == 1 && g_feat[F_POSE].on.load() == 0, "pose runtime OFF: local + model -> trampolines");
        pose_build(A, DISJOINT, 16, 0, 0, 0, 16);
        put64(A + kPose + 0x18, A + kDst);
        memcpy(snap.data(), A, kArena);
        const uint64_t rl0 = o_Pose(A + kPose, A + kArr);
        memcpy(after.data(), A, kArena); memcpy(A, snap.data(), kArena);
        const uint64_t rl1 = hooked(A + kPose, A + kArr);
        const bool offLocOk = rl0 == rl1 && memcmp(after.data(), A, kArena) == 0;

        pose_build(A, DISJOINT, 16, 0, 0, 0, 16);
        put64(A + kPose + 0x18, A + kDst);
        memcpy(snap.data(), A, kArena);
        const uint64_t rm0 = o_PoseModel(A + kPose, A + kArr);
        memcpy(after.data(), A, kArena); memcpy(A, snap.data(), kArena);
        const uint64_t rm1 = hookedModel(A + kPose, A + kArr);
        const bool offModOk = rm0 == rm1 && memcmp(after.data(), A, kArena) == 0;
        report(offLocOk && offModOk
#ifdef VERIFY_EQUIVALENCE
               && g_vPose.calls.load() == pc0
#endif
               , "pose runtime OFF: Local + Model match original, detour not entered");

        report(feature_set(F_POSE, true) == 1 && g_feat[F_POSE].on.load() == 1, "pose runtime ON: local + model -> detours");
        pose_build(A, DISJOINT, 16, 0, 0, 0, 16);
        put64(A + kPose + 0x18, A + kDst);
        memcpy(snap.data(), A, kArena);
        const uint64_t ol0 = o_Pose(A + kPose, A + kArr);
        memcpy(after.data(), A, kArena); memcpy(A, snap.data(), kArena);
        const uint64_t ol1 = hooked(A + kPose, A + kArr);
        const bool onLocOk = ol0 == ol1 && memcmp(after.data(), A, kArena) == 0;

        pose_build(A, DISJOINT, 16, 0, 0, 0, 16);
        put64(A + kPose + 0x18, A + kDst);
        memcpy(snap.data(), A, kArena);
        const uint64_t om0 = o_PoseModel(A + kPose, A + kArr);
        memcpy(after.data(), A, kArena); memcpy(A, snap.data(), kArena);
        const uint64_t om1 = hookedModel(A + kPose, A + kArr);
        const bool onModOk = om0 == om1 && memcmp(after.data(), A, kArena) == 0;
        report(onLocOk && onModOk
#ifdef VERIFY_EQUIVALENCE
               && g_vPose.calls.load() == pc0 + 2
#endif
               , "pose runtime ON: Local + Model match original, detour re-entered");
    }
    VirtualFree(A, 0, MEM_RELEASE);
}

// ================================================================ 3 q32
static void test_q32(bool avx2)
{
    printf("\n[q32] B-spline key decode +0x%X (kernel +0x%X)\n", g_res.rva[aob::T_Q32C], g_res.rva[aob::T_Q32K]);
    g_cfg.q32 = 1;
    if (!q32_setup(B, avx2)) { report(false, "q32_setup"); return; }
    const PFN_Q32C hooked = (PFN_Q32C)(B + kHookQ32C.rva);
    // One key buffer and one output array; the original (trampoline) and the hooked entry run on the same addresses,
    // the bytes either may write are restored in between, so raw pointers / buffers compare directly.
    const size_t KB = 1 << 16;
    std::vector<uint8_t> master(KB);
    uint8_t* K = (uint8_t*)_aligned_malloc(KB, 64);
    alignas(64) static __m128 O[80];
    alignas(64) static __m128 O0[80];
    for (size_t i = 0; i < KB; i += 4) {
        const uint64_t r = g_rng();
        uint32_t v = (uint32_t)r;
        switch ((r >> 32) % 16) {
        case 0: v = 0; break;
        case 1: v = 0xFFFFFFFFu; break;
        case 2: v &= 0xF0000000u; break;                                           // k = 0, e = 0
        case 3: v = (v & 0xF0000000u) | 0x0FFC0000u | (v & 0x3FFFFu); break;       // e = 0x3ff
        case 4: { const uint32_t q = (uint32_t)(r >> 40) % 512u; v = (v & 0xFFFC0000u) | (q * q); break; }   // k = perfect square
        default: break;
        }
        memcpy(&master[i], &v, 4);
    }
    memcpy(K, master.data(), KB);
    static const int kDeg[] = {0, 1, 2, 3, 3, 3, 3, 2, 1, -1, -7, 4, 5, 7, 10, 31, 63, 64, 70};
    long long n = 0, bad = 0, fbExpected = 0, kinds[3] = {};
    uint8_t dirty0[2048];
    for (int mx = 0; mx < 2; ++mx)
        for (int i = 0; i < 300000; ++i) {
            const int deg = kDeg[g_rng() % (sizeof(kDeg) / sizeof(kDeg[0]))];
            const int cnt = deg >= 0 ? deg + 1 : 0;
            const int32_t nn = (int32_t)(g_rng() % 400) - 3;
            const size_t co = 16384 + 4 * (g_rng() % 4096) + (g_rng() % 4);
            const int32_t a5 = deg + (int32_t)(g_rng() % 60) - 20;
            const size_t ac = (co + 3) & ~(size_t)3;
            const size_t src = ac + (size_t)(4 * (int64_t)(a5 - deg));
            int kind = (int)(g_rng() % 16);   // 0: out overlaps the keys, 1: cursor inside out, 2: cursor inside the keys, else separate
            if (kind < 3 && !cnt) kind = 3;
            const size_t o = (src & ~(size_t)15) - ((cnt >= 2 && (g_rng() & 1)) ? 16 : 0);
            size_t dLo = 0, dLen = 0;                    // key-buffer bytes a call may write
            if (kind == 0) { dLo = o; dLen = 16 * (size_t)cnt; }
            if (kind == 2) { dLo = src; dLen = 8; }
            if (kind < 3) ++kinds[kind];
            fbExpected += (kind == 0 || kind == 1) ? (cnt <= 64) : 0;
            fbExpected += cnt > 64;
            uint8_t* P;
            auto setup = [&](uint8_t**& pp, __m128*& out) {
                memset(O, 0xA5, sizeof(O));
                P = K + co; pp = &P; out = O;
                if (kind == 0) out = (__m128*)(K + o);
                if (kind == 1) { memcpy(&O[cnt - 1], &P, 8); pp = (uint8_t**)&O[cnt - 1]; }
                if (kind == 2) { pp = (uint8_t**)(K + src); memcpy(pp, &P, 8); }
            };
            uint8_t** pp; __m128* out;
            setup(pp, out);
            _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
            const uint64_t r0 = o_Q32C(nullptr, pp, nn, deg, a5, out);   // trampoline = original
            _mm_setcsr(g_mx0);
            const uint8_t* cur0 = *pp;
            memcpy(O0, O, sizeof(O));
            if (dLen) { memcpy(dirty0, K + dLo, dLen); memcpy(K + dLo, &master[dLo], dLen); }
            setup(pp, out);
            _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
            const uint64_t r1 = hooked(nullptr, pp, nn, deg, a5, out);
            _mm_setcsr(g_mx0);
            const bool ok = r0 == r1 && *pp == cur0 && memcmp(O0, O, sizeof(O)) == 0 && (!dLen || memcmp(dirty0, K + dLo, dLen) == 0);
            if (dLen) memcpy(K + dLo, &master[dLo], dLen);
            ++n;
            if (!ok) {
                if (bad < 5) printf("    MISMATCH deg %d n %d a5 %d kind %d: ret %llu/%llu cursor %p/%p\n", deg, nn, a5, kind, (unsigned long long)r0,
                                    (unsigned long long)r1, (const void*)cur0, (const void*)*pp);
                ++bad;
            }
        }
    report(memcmp(K, master.data(), KB) == 0, "key buffer restored between runs (test harness)");
    report(bad == 0, "hooked entry vs trampoline (outputs, cursor, return, written keys), both MXCSR modes: %lld calls, mismatches %lld", n, bad);
    printf("    layouts: out over the keys %lld, cursor inside out %lld, cursor inside the keys %lld\n", kinds[0], kinds[1], kinds[2]);
#ifndef VERIFY_EQUIVALENCE
    report(g_q32Fallbacks.load() == fbExpected, "fallbacks to the original (overlaps, > 64 keys): %lld (expected %lld)", g_q32Fallbacks.load(), fbExpected);
#else
    show("q32", g_vQ32);
    report(g_vQ32.mismatches.load() == 0 && g_vQ32.verified.load() > 0 && g_vQ32.fallbacks.load() == fbExpected && g_vQ32.unverified.load() > 0,
           "verify detour: 0 mismatches, %lld checked, %lld fallbacks (expected %lld), %lld cursor-in-keys unverified", g_vQ32.verified.load(),
           g_vQ32.fallbacks.load(), fbExpected, g_vQ32.unverified.load());
    negative("q32 (one output bit)", g_vQ32, 4, [&] {
        for (int i = 0; i < 100; ++i) { uint8_t* P = K + 20000; hooked(nullptr, &P, 10, 3, 3, O); }
    });
#endif
    // Runtime OFF -> ON toggle for q32_batch
    {
#ifdef VERIFY_EQUIVALENCE
        const long long qc0 = g_vQ32.calls.load();
#endif
        report(feature_set(F_Q32, false) == 1 && *g_feat[F_Q32].slot[0] == g_feat[F_Q32].tramp[0], "q32 runtime OFF: relay -> trampoline");
        long long qBad = 0;
        for (int i = 0; i < 500; ++i) {
            uint8_t* P0 = K + 20000; uint8_t* P1 = K + 20000;
            alignas(64) __m128 refOut[8], gotOut[8];
            memset(refOut, 0xA5, sizeof(refOut)); memset(gotOut, 0xA5, sizeof(gotOut));
            const uint64_t r0 = o_Q32C(nullptr, &P0, 10, 3, 3, refOut);
            const uint64_t r1 = hooked(nullptr, &P1, 10, 3, 3, gotOut);
            qBad += (r0 != r1 || P0 != P1 || memcmp(refOut, gotOut, sizeof(refOut)) != 0);
        }
        report(qBad == 0
#ifdef VERIFY_EQUIVALENCE
               && g_vQ32.calls.load() == qc0
#endif
               , "q32 runtime OFF: 500 calls == original, detour not entered");
        report(feature_set(F_Q32, true) == 1 && *g_feat[F_Q32].slot[0] == g_feat[F_Q32].detour[0], "q32 runtime ON: relay -> detour");
        uint8_t* P0 = K + 20000; uint8_t* P1 = K + 20000;
        alignas(64) __m128 refOut[8], gotOut[8];
        const uint64_t r0 = o_Q32C(nullptr, &P0, 10, 3, 3, refOut);
        const uint64_t r1 = hooked(nullptr, &P1, 10, 3, 3, gotOut);
        report(r0 == r1 && P0 == P1 && memcmp(refOut, gotOut, sizeof(refOut)) == 0
#ifdef VERIFY_EQUIVALENCE
               && g_vQ32.calls.load() == qc0 + 1
#endif
               , "q32 runtime ON: call matches original, detour re-entered");
    }
    _aligned_free(K);
}

// ================================================================ 4 occl snapshot
static void test_occl(bool avx)
{
    printf("\n[occl] PrepareOcclusion +0x%X snapshot + SoftwareOcclusionInner +0x%X (%s kernel)\n", g_res.rva[aob::T_PREP], g_res.rva[aob::T_OCCL],
           avx ? "AVX" : "SSE");
    g_cfg.occl = 1; g_cfg.occlSnap = 1;
    g_occlUseAvx = avx;
    g_occlSnapOn = occl_snapshot_setup(B);
    o_OCCL = (PFN_OCCL)install_hook(B, kHookOCCL, g_occlUseAvx ? (void*)&hk_OCCL_avx_snap : (void*)&hk_OCCL_sse_snap);
    if (!g_occlSnapOn || !o_OCCL) { report(false, "occl snapshot / occl hook install"); return; }
    const PFN_Prep prep = (PFN_Prep)(B + kHookPrep.rva);
    const PFN_OCCL occl = (PFN_OCCL)(B + kHookOCCL.rva);
    uint8_t* raw = (uint8_t*)_aligned_malloc(0x2700 + 128, 64);
    uint8_t* mgr = raw + 16;            // mgr & 63 == 16: +0x2630 on the shared line, as in the slow in-game case
    uint8_t* raw2 = (uint8_t*)_aligned_malloc(0x2700 + 128, 64);
    uint8_t* mgr2 = raw2 + 32;
    memset(mgr, 0, 0x2700); memset(mgr2, 0, 0x2700);   // [+0x2488] == 0: PrepareOcclusion takes its early exit
    auto fillm = [&](uint8_t* m) { for (int k = 0; k < 36; ++k) ((float*)(m + 0x25B0))[k] = (g_rng() % 64 == 0) ? special() : U(-2, 2); };
    alignas(32) float corners[40], s0[32], c0[32], s1[32], c1[32];
    long long n = 0, bad = 0, nOther = 0, preps = 0;
    for (int mx = 0; mx < 2; ++mx)
        for (int i = 0; i < 150000; ++i) {
            fillm(mgr);
            const uint64_t rbxMark = 0;
            (void)rbxMark;
            prep(mgr); ++preps;
            uint8_t* m = mgr;
            if (i % 10 == 9) { fillm(mgr2); m = mgr2; ++nOther; }   // not the owner: reads live
            for (int k = 0; k < 32; ++k) corners[k] = (g_rng() % 256 == 0) ? special() : U(-500, 500);
            _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
            void* r0 = o_OCCL(m, (__m128*)s0, (__m128*)c0, corners);
            void* r1 = occl(m, (__m128*)s1, (__m128*)c1, corners);
            _mm_setcsr(g_mx0);
            ++n;
            if (r0 != r1 || memcmp(s0, s1, sizeof(s0)) || memcmp(c0, c1, sizeof(c0))) ++bad;
        }
    report(bad == 0, "occl via the snapshot (owner) / live mgr (other) vs original occl on live mgr: %lld calls (%lld other mgr), mismatches %lld", n, nOther, bad);
    report(g_occlPrepCalls.load() == preps, "PrepareOcclusion calls through the hook: %lld (expected %lld), early-exit path through the trampoline", g_occlPrepCalls.load(), preps);
    // NaN propagation: two NaN inputs with different payloads meeting in one addps/mulps -> the original returns the
    // first operand's NaN. Every pair of input positions (36 matrix floats, 8 x xyz corners) x ordered NaN pairs,
    // then dense random multi-NaN/inf/zero inputs; both kernels called directly vs the original, bitwise.
    {
        static const uint32_t kNaN[] = {0x7FC00000u, 0xFFC00000u, 0x7FA00001u, 0xFFC0BEEFu, 0x7F800001u, 0xFFFFFFFFu};
        static const uint32_t kMix[] = {0x7FC00000u, 0xFFC00000u, 0x7FA00001u, 0xFFC0BEEFu, 0x7F800001u, 0x7F800000u, 0xFF800000u, 0x00000000u, 0x80000000u, 0x00000001u};
        long long np = 0, badS = 0, badA = 0;
        auto pos = [&](int k) -> float* { return k < 36 ? (float*)(mgr + 0x25B0) + k : corners + 4 * ((k - 36) / 3) + (k - 36) % 3; };
        auto one = [&](int mx) {
            _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
            void* r0 = o_OCCL(mgr, (__m128*)s0, (__m128*)c0, corners);
            void* r1 = kern::occl_sse(mgr, (__m128*)s1, (__m128*)c1, corners);
            const bool okS = r0 == r1 && !memcmp(s0, s1, sizeof(s0)) && !memcmp(c0, c1, sizeof(c0));
            bool okA = true;
            if (avx) { r1 = kern::occl_avx(mgr, (__m128*)s1, (__m128*)c1, corners); okA = r0 == r1 && !memcmp(s0, s1, sizeof(s0)) && !memcmp(c0, c1, sizeof(c0)); }
            _mm_setcsr(g_mx0);
            ++np; badS += !okS; badA += !okA;
        };
        for (int mx = 0; mx < 2; ++mx)
            for (int p = 0; p < 60; ++p)
                for (int q = p + 1; q < 60; ++q)
                    for (int a = 0; a < 6; ++a)
                        for (int b = 0; b < 6; ++b) {
                            if (a == b) continue;
                            fillm(mgr);
                            for (int k = 0; k < 32; ++k) corners[k] = U(-500, 500);
                            *pos(p) = bf(kNaN[a]); *pos(q) = bf(kNaN[b]);
                            one(mx);
                        }
        const long long pairCases = np;
        for (int mx = 0; mx < 2; ++mx)
            for (int i = 0; i < 200000; ++i) {
                fillm(mgr);
                for (int k = 0; k < 32; ++k) corners[k] = U(-500, 500);
                const int dens = 2 + (int)(g_rng() % 14);
                for (int k = 0; k < 60; ++k) if (g_rng() % 64 < (uint64_t)dens) *pos(k) = bf(kMix[g_rng() % 10]);
                one(mx);
            }
        report(badS == 0 && badA == 0, "NaN payload propagation: %lld two-NaN position pairs + %lld dense multi-special calls: SSE mismatches %lld, AVX %lld%s",
               pairCases, np - pairCases, badS, badA, avx ? "" : " (no AVX)");
    }
    // the kernel must really read the copy: change the live matrices after PrepareOcclusion
    fillm(mgr); prep(mgr);
    uint8_t* ref = (uint8_t*)_aligned_malloc(0x2700, 64);
    memcpy(ref, mgr, 0x2700);
    fillm(mgr);   // live != copy (in game only PrepareOcclusion writes these)
    for (int k = 0; k < 32; ++k) corners[k] = U(-500, 500);
#ifndef VERIFY_EQUIVALENCE
    void* r0 = o_OCCL(ref, (__m128*)s0, (__m128*)c0, corners);
    void* r1 = occl(mgr, (__m128*)s1, (__m128*)c1, corners);
    report(r0 == r1 && !memcmp(s0, s1, sizeof(s0)) && !memcmp(c0, c1, sizeof(c0)), "after a live change the kernel reads the copy (= original on the copied values)");
#else
    show("occlSnap", g_vSnap);
    report(g_vSnap.mismatches.load() == 0 && g_vSnap.verified.load() > 0 && g_vSnap.fallbacks.load() == nOther, "verify: snapshot == live on every owner call (%lld), other-mgr calls %lld",
           g_vSnap.verified.load(), g_vSnap.fallbacks.load());
    report(g_vOCCL.mismatches.load() == 0 && g_vOCCL.bitExact.load() == g_vOCCL.compared.load() && g_vOCCL.compared.load() > 0,
           "verify: occl kernel (snapshot) vs original (live) mismatches %lld, bit-exact %lld of %lld", g_vOCCL.mismatches.load(),
           g_vOCCL.bitExact.load(), g_vOCCL.compared.load());
    negative("occl snapshot (stale copy)", g_vSnap, 0, [&] { occl(mgr, (__m128*)s1, (__m128*)c1, corners); });
    g_vOCCL.mismatches = 0; g_vOCCL.withinTol = 0;
#endif
    // Runtime OFF -> ON toggle for F_OCCLSNAP (verifying occl_snapshot_off() and hk_Prep skipping snapshot while OFF)
    {
        fillm(mgr); prep(mgr);
        report(g_occlCur.p.load() != nullptr, "occl_snapshot ON: snapshot published");
        report(feature_set(F_OCCLSNAP, false) == 1 && g_occlCur.p.load() == nullptr,
               "occl_snapshot runtime OFF: occl_snapshot_off() withdrew pointer");
        fillm(mgr); prep(mgr);
        report(g_occlCur.p.load() == nullptr, "occl_snapshot runtime OFF: PrepareOcclusion did not publish snapshot");
        void* rOff0 = o_OCCL(mgr, (__m128*)s0, (__m128*)c0, corners);
        void* rOff1 = occl(mgr, (__m128*)s1, (__m128*)c1, corners);
        report(rOff0 == rOff1 && !memcmp(s0, s1, sizeof(s0)) && !memcmp(c0, c1, sizeof(c0)),
               "occl_snapshot runtime OFF: occl matches live mgr");
        report(feature_set(F_OCCLSNAP, true) == 1, "occl_snapshot runtime ON: re-enabled");
        fillm(mgr); prep(mgr);
        report(g_occlCur.p.load() != nullptr, "occl_snapshot runtime ON: PrepareOcclusion publishes snapshot again");
    }
    _aligned_free(ref); _aligned_free(raw); _aligned_free(raw2);
}

// ================================================================ 1 + 2 PCB wrapper and leaf decode
struct Tree { std::vector<uint8_t> mem; size_t root = 0; int leaves = 0; };
static size_t put_node(Tree& T, size_t bytes) { size_t o = (T.mem.size() + 15) & ~size_t(15); T.mem.resize(o + bytes, 0); return o; }
static size_t tbuild(Tree& T, const float* lo, const float* hi, int depth, int ncomp, int nraw, bool edge)
{
    if (depth == 0) {
        const int ntri = 4 + (int)(g_rng() % 12);
        const size_t sz = 0x30 + 12 * (size_t)nraw + 6 * (size_t)ncomp + 12 * (size_t)ntri;
        const size_t o = put_node(T, sz);
        uint8_t* nd = &T.mem[o];
        float* bb = (float*)(nd + 0x10);
        for (int q = 0; q < 3; ++q) { bb[q] = lo[q]; bb[3 + q] = hi[q]; }
        if (edge && g_rng() % 4 == 0) bb[3 + g_rng() % 3] = bb[g_rng() % 3];
        if (edge && g_rng() % 8 == 0) bb[g_rng() % 6] = special();
        *(uint16_t*)(nd + 0x28) = (uint16_t)ncomp; *(uint16_t*)(nd + 0x2A) = (uint16_t)ntri; *(uint16_t*)(nd + 0x2C) = (uint16_t)nraw;
        float* raw = (float*)(nd + 0x30);
        for (int i = 0; i < 3 * nraw; ++i) raw[i] = U(-100, 100);
        uint16_t* cv = (uint16_t*)(nd + 0x30 + 12 * nraw);
        for (int i = 0; i < 3 * ncomp; ++i) { const uint32_t r = (uint32_t)g_rng(); cv[i] = (r % 8 == 0) ? 0 : (r % 8 == 1) ? 0xFFFF : (uint16_t)(r >> 16); }
        uint8_t* tr = nd + 0x30 + 12 * nraw + 6 * ncomp;
        const uint32_t nv = (uint32_t)std::max(1, nraw + ncomp);
        for (int i = 0; i < ntri; ++i) { tr[12 * i] = (uint8_t)(g_rng() % nv); tr[12 * i + 1] = (uint8_t)(g_rng() % nv); tr[12 * i + 2] = (uint8_t)(g_rng() % nv); }
        T.leaves++;
        return o;
    }
    const size_t o = put_node(T, 0x30);
    float* bb = (float*)(&T.mem[o] + 0x10);
    for (int q = 0; q < 3; ++q) { bb[q] = lo[q]; bb[3 + q] = hi[q]; }
    int ax = 0; for (int q = 1; q < 3; ++q) if (hi[q] - lo[q] > hi[ax] - lo[ax]) ax = q;
    const float mid = 0.5f * (lo[ax] + hi[ax]), ov = 0.02f * (hi[ax] - lo[ax]);
    float l0[3], h0[3], l1[3], h1[3];
    memcpy(l0, lo, 12); memcpy(h0, hi, 12); memcpy(l1, lo, 12); memcpy(h1, hi, 12);
    h0[ax] = mid + ov; l1[ax] = mid - ov;
    const size_t c0 = tbuild(T, l0, h0, depth - 1, ncomp, nraw, edge);
    const size_t c1 = tbuild(T, l1, h1, depth - 1, ncomp, nraw, edge);
    *(int32_t*)(&T.mem[o] + 0x08) = (int32_t)(c0 - o);
    *(uint32_t*)(&T.mem[o] + 0x0C) = (uint32_t)(c1 - o);
    return o;
}
struct Self { uint8_t pad[0x10]; void* p10; void* node; };
struct Query { int32_t type; int32_t pad; float* origin; float* dir; float* bestT; };
struct Visit { const uint8_t* node; const void* buf; };
static std::vector<Visit> g_visits;
static void rec_visit(const uint8_t* node, const void* buf) { g_visits.push_back({node, buf}); }
static void* __cdecl rec_memcpy(void* dst, const void* src, size_t n) { g_visits.push_back({(const uint8_t*)src - 0x30, dst}); return memcpy(dst, src, n); }
static long long g_chkBad;
static void* g_expect[4];
static uint64_t impl_check(void* a, void* b, void* c, void* q, void* buf)
{
    const uint64_t* w = (const uint64_t*)buf; uint64_t acc = 0;
    for (int i = 0; i < 384; ++i) acc |= w[i];
    if ((!g_cfg.pcbSkipZero && acc) || a != g_expect[0] || b != g_expect[1] || c != g_expect[2] || q != g_expect[3] || ((uintptr_t)buf & 15)) ++g_chkBad;
    return 0xA5A5A5A55A5A5A5Aull;
}

static void test_pcb()
{
    printf("\n[pcb] MeshPCB wrapper +0x%X + IntersectImpl +0x%X leaf decode +0x%X / +0x%X\n", g_res.rva[aob::T_PCBWRAP], g_res.pcbImpl, g_res.pcbCall,
           g_res.pcbLoop);
    float k_big; memcpy(&k_big, B + g_res.sstConst[2], 4);   // FLT_MAX, decoded from the SST2 signature
    const PFN_PcbImpl impl = (PFN_PcbImpl)(B + kPcbImplRva);
    const PFN_PcbWrap wrap = (PFN_PcbWrap)(B + kHookWrap.rva);
    // ---- fixtures
    std::vector<Tree> trees;
    for (int i = 0; i < 24; ++i) {
        Tree T; float lo[3] = {U(-500, 0), U(-100, 0), U(-500, 0)}, hi[3];
        for (int q = 0; q < 3; ++q) hi[q] = lo[q] + U(60, 400);
        const int depth = 4 + (int)(g_rng() % 5), nraw = (int)(g_rng() % 6), ncomp = (i % 4 == 3) ? (int)(g_rng() % 4) : 8 + (int)(g_rng() % 60);
        T.root = tbuild(T, lo, hi, depth, ncomp, nraw, i % 6 == 0);
        trees.push_back(std::move(T));
    }
    std::vector<std::vector<float>> rays;
    for (int i = 0; i < 3000; ++i) {
        const Tree& T = trees[i % trees.size()];
        const float* bb = (const float*)(&T.mem[T.root] + 0x10);
        std::vector<float> r(7);
        for (int q = 0; q < 3; ++q) r[q] = U(bb[q], bb[3 + q]) + (q == 1 ? U(0, 20) : 0);
        r[3] = (g_rng() % 4) ? U(0.1f, 1.5f) : 0.0f;
        const int k = (int)(g_rng() % 10);
        if (k < 6) { r[4] = 0; r[5] = -U(0.05f, 30.f); r[6] = 0; } else { r[4] = U(-20, 20); r[5] = U(-20, 20); r[6] = U(-20, 20); }
        if (i % 97 == 0) r[g_rng() % 7] = special();
        rays.push_back(r);
    }
    // single leaves: every numRaw 0..8 with numCompressed up to and past the 256-vertex buffer (fallback path)
    std::vector<Tree> leaves;
    for (int i = 0; i < 3000; ++i) {
        Tree T; float lo[3], hi[3];
        for (int q = 0; q < 3; ++q) { lo[q] = (i % 50 == 0) ? special() : U(-2000, 2000); hi[q] = (i % 7 == 0) ? lo[q] : lo[q] + U(0.0f, (i % 3) ? 50.0f : 3000.0f); }
        const int nraw = (int)(g_rng() % 9);
        const int ncomp = (i % 10 == 0) ? 256 - nraw + 1 + (int)(g_rng() % 40) : (i % 10 == 1) ? 256 - nraw : (int)(g_rng() % (257 - nraw));
        T.root = tbuild(T, lo, hi, 0, ncomp, nraw, i % 5 == 0);
        if (i % 6 == 4) {   // min AND max of axes NaN with different payloads: the decode's addss operand order is visible
            static const uint32_t kNaN[] = {0x7FC00000u, 0xFFC00000u, 0x7FA00001u, 0xFFC0BEEFu, 0x7F800001u, 0xFFFFFFFFu};
            float* bb = (float*)(&T.mem[T.root] + 0x10);
            for (int q = 0; q < 3; ++q) {
                if (q && (g_rng() & 1)) continue;
                const int a = (int)(g_rng() % 6), b = (a + 1 + (int)(g_rng() % 5)) % 6;
                bb[q] = bf(kNaN[a]); bb[3 + q] = bf(kNaN[b]);
            }
        }
        leaves.push_back(std::move(T));
    }
    struct Res { std::vector<Visit> v; uint64_t r; };
    auto run_wrap = [&](std::vector<Res>& out, bool viaWrap) {
        out.clear();
        for (size_t i = 0; i < rays.size(); ++i) {
            Tree& T = trees[i % trees.size()];
            Self s{}; s.node = &T.mem[T.root];
            float org[4] = {rays[i][0], rays[i][1], rays[i][2], rays[i][3]}, dir[4] = {rays[i][4], rays[i][5], rays[i][6], 0}, best = k_big;
            Query q{8, 0, org, dir, &best};
            uint8_t hr[256] = {};
            alignas(16) static float buf[2048];
            g_visits.clear();
            const uint64_t r = viaWrap ? wrap(&s, nullptr, hr, &q) : impl(&s, nullptr, hr, &q, buf);
            out.push_back({g_visits, r & 0xFF});
        }
    };
    // final buffer after a whole traversal and after a single leaf (direct IntersectImpl, own buffer, 8 KB for > 256)
    auto run_bufs = [&](std::vector<std::vector<uint8_t>>& out) {
        out.clear();
        alignas(16) static uint8_t buf[8192];
        for (size_t i = 0; i < rays.size(); i += 5) {
            Tree& T = trees[i % trees.size()];
            Self s{}; s.node = &T.mem[T.root];
            float org[4] = {rays[i][0], rays[i][1], rays[i][2], rays[i][3]}, dir[4] = {rays[i][4], rays[i][5], rays[i][6], 0}, best = k_big;
            Query q{8, 0, org, dir, &best};
            uint8_t hr[256] = {};
            memset(buf, 0x5C, sizeof(buf));
            impl(&s, nullptr, hr, &q, buf);
            out.emplace_back(buf, buf + 3072);
        }
        for (auto& T : leaves) {
            Self s{}; s.node = &T.mem[T.root];
            float org[4] = {0, 0, 0, 0.5f}, dir[4] = {0, -1, 0, 0}, best = 123.0f;
            Query q{8, 0, org, dir, &best};
            uint8_t hr[256] = {};
            memset(buf, 0x5C, sizeof(buf));
            impl(&s, nullptr, hr, &q, buf);
            out.emplace_back(buf, buf + sizeof(buf));
        }
    };
    // ---- reference: the unpatched original, leaf visits recorded through a temporary memcpy relay (restored after)
    uint8_t savedCall[5]; memcpy(savedCall, B + kPcbCallRva, 5);
    void* recRelay = make_relay(B, (const void*)&rec_memcpy);
    std::vector<Res> refW[2], refI[2];
    std::vector<std::vector<uint8_t>> refB[2];
    for (int mx = 0; mx < 2; ++mx) {
        _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
        patch_rel32(B + kPcbCallRva, 0xE8, recRelay, 5);
        run_wrap(refW[mx], true);
        run_wrap(refI[mx], false);
        patch_code(B + kPcbCallRva, savedCall, 5);
        run_bufs(refB[mx]);
        _mm_setcsr(g_mx0);
    }
    long long nVisits = 0, nFit = 0;
    for (auto& r : refW[0]) for (auto& v : r.v) { ++nVisits; nFit += kern::pcb_decode_fits(v.node); }
    printf("  reference: %zu trees, %zu queries, %lld leaf visits (%lld within 256 vertices); %zu single leaves (%d past 256 vertices)\n", trees.size(),
           rays.size(), nVisits, nFit, leaves.size(), 300);
    // ---- install the shipped patches (each setup checks its code-range hash: the temporary relay is gone again)
    g_cfg.pcbWrap = 1; g_cfg.pcbDecode = 1;
    if (!pcb_decode_setup(B) || !pcb_wrap_setup(B)) { report(false, "pcb_decode_setup / pcb_wrap_setup"); return; }
#ifndef VERIFY_EQUIVALENCE
    {
        int32_t rc; memcpy(&rc, B + kPcbCallRva + 1, 4);
        const uint8_t* relay = B + kPcbCallRva + 5 + rc;
        int32_t rl; memcpy(&rl, B + kPcbLoopRva + 1, 4);
        report(jmp_dest(relay) == (void*)&pcb_memcpy_decode && B[kPcbLoopRva] == 0xE9 && !memcmp(B + kPcbLoopRva + 5, "\xcc\xcc\xcc\xcc", 4) &&
               !memcmp(B + kPcbJaeRva, "\x0f\x83\x7f\x00\x00\x00", 6), "memcpy call -> switch -> pcb_memcpy_decode, loop head -> stub %p, jae kept",
               B + kPcbLoopRva + 5 + rl);
        const FeatState& pf = g_feat[F_PCBDEC];
        report(g_pcbTls < 64 && pf.runtime && pf.nslot == 1 && relay + 8 == (const uint8_t*)pf.slot[0] && pf.npatch == 2 && feat_intact(F_PCBDEC) &&
               savedCall[0] == 0xE8 && pf.tramp[0] == (void*)(B + kPcbCallRva + 5 + *(const int32_t*)(savedCall + 1)),
               "runtime switch: TLS slot %lu (< 64) for the decode marker, OFF destination = the original memcpy target", g_pcbTls);
    }
#else
    report(B[kPcbExitRva] == 0xE9 && !memcmp(B + kPcbCallRva, savedCall, 5), "verify: loop exit -> check stub, memcpy call and loop original");
#endif
    g_pcbTestVisit = &rec_visit;
    for (int mx = 0; mx < 2; ++mx) {
        std::vector<Res> gotW, gotI;
        std::vector<std::vector<uint8_t>> gotB;
        _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
        run_wrap(gotW, true);
        run_wrap(gotI, false);
        g_pcbTestVisit = nullptr;
        run_bufs(gotB);
        g_pcbTestVisit = &rec_visit;
        _mm_setcsr(g_mx0);
        long long mW = 0, mI = 0, mB = 0, mBuf = 0;
        for (size_t i = 0; i < rays.size(); ++i) {
            auto same = [](const Res& a, const Res& b, bool bufs) {
                if (a.r != b.r || a.v.size() != b.v.size()) return false;
                for (size_t k = 0; k < a.v.size(); ++k) if (a.v[k].node != b.v[k].node || (bufs && a.v[k].buf != b.v[k].buf)) return false;
                return true;
            };
#ifndef VERIFY_EQUIVALENCE
            mW += !same(refW[mx][i], gotW[i], false);   // perf: the wrapper's buffer is its own (another stack frame)
#else
            // verify: the check stub sees only leaves that reach the loop exit (all of them) with the Impl's 5th argument
            mW += !same(refW[mx][i], gotW[i], false);
#endif
            mI += !same(refI[mx][i], gotI[i], true);     // direct IntersectImpl: same buffer pointer in both
        }
        for (size_t i = 0; i < refB[mx].size(); ++i) mB += refB[mx][i] != gotB[i];
        (void)mBuf;
        report(mW == 0, "MXCSR %-8s through the wrapper: leaf visit sequence + return, %zu queries: mismatches %lld", mx ? "FTZ|DAZ" : "default", rays.size(), mW);
        report(mI == 0, "MXCSR %-8s direct IntersectImpl: visit sequence + buffer pointer + return: mismatches %lld", mx ? "FTZ|DAZ" : "default", mI);
        report(mB == 0, "MXCSR %-8s final buffers (%zu traversals, %zu single leaves incl. > 256 fallback): mismatches %lld", mx ? "FTZ|DAZ" : "default",
               (rays.size() + 4) / 5, leaves.size(), mB);
    }
    g_pcbTestVisit = nullptr;
#ifndef VERIFY_EQUIVALENCE
    report(TlsGetValue(g_pcbTls) == nullptr, "decode marker consumed by the loop-head stub after every leaf (TLS slot 0 now)");
#endif
    // runtime switch: OFF -> the original memcpy (perf) / the displaced instructions only (verify); every leaf runs the
    // game's own loop; results = the reference. ON -> ours again.
    {
#ifdef VERIFY_EQUIVALENCE
        const long long dc0 = g_vDec.calls.load();
#endif
        g_visits.clear();
        g_pcbTestVisit = &rec_visit;
        report(feature_set(F_PCBDEC, false) == 1 && *g_feat[F_PCBDEC].slot[0] == g_feat[F_PCBDEC].tramp[0], "runtime OFF: switch -> original path");
        long long offW = 0, offB = 0;
        for (int mx = 0; mx < 2; ++mx) {
            std::vector<Res> gotW, gotI;
            std::vector<std::vector<uint8_t>> gotB;
            _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
            run_wrap(gotW, true);
            run_wrap(gotI, false);
            run_bufs(gotB);
            _mm_setcsr(g_mx0);
            for (size_t i = 0; i < rays.size(); ++i) offW += gotW[i].r != refW[mx][i].r || gotI[i].r != refI[mx][i].r;
            for (size_t i = 0; i < refB[mx].size(); ++i) offB += refB[mx][i] != gotB[i];
        }
        report(offW == 0 && offB == 0 && g_visits.empty()
#ifdef VERIFY_EQUIVALENCE
               && g_vDec.calls.load() == dc0
#endif
               ,
               "runtime OFF: %zu queries x 2 MXCSR, returns + final buffers == reference (bad %lld / %lld), our code not entered", rays.size(), offW, offB);
        report(feature_set(F_PCBDEC, true) == 1 && *g_feat[F_PCBDEC].slot[0] == g_feat[F_PCBDEC].detour[0], "runtime ON: switch -> ours again");
        std::vector<std::vector<uint8_t>> gotB;
        run_bufs(gotB);
        long long onB = 0;
        for (size_t i = 0; i < refB[0].size(); ++i) onB += refB[0][i] != gotB[i];
        report(onB == 0 && !g_visits.empty(), "runtime ON: final buffers == reference again (bad %lld), %zu leaf visits through our code", onB, g_visits.size());
        g_pcbTestVisit = nullptr;
#ifndef VERIFY_EQUIVALENCE
        report(TlsGetValue(g_pcbTls) == nullptr, "decode marker consumed (TLS slot 0)");
#endif
    }
#ifdef VERIFY_EQUIVALENCE
    show("pcbDecode", g_vDec);
    report(g_vDec.mismatches.load() == 0 && g_vDec.verified.load() > 0 && g_vDec.fallbacks.load() > 0,
           "verify: every leaf at the loop exit compared (SSE decode vs the original loop), 0 mismatches, > 256 leaves left to the original");
    negative("pcb decode (one float)", g_vDec, 2, [&] { std::vector<Res> tmp; run_wrap(tmp, true); });
#endif
    // ---- wrapper pass-through: arguments, return value, zeroed 16-byte aligned buffer
    const PFN_PcbImpl realImpl = g_pcbImpl;
    g_pcbImpl = &impl_check;
    for (int skip = 0; skip < 2; ++skip) {
        g_cfg.pcbSkipZero = skip;
        g_chkBad = 0; long long badRet = 0;
        for (int i = 0; i < 20000; ++i) {
            g_expect[0] = (void*)(uintptr_t)(0x1000 + 16 * i); g_expect[1] = (void*)(uintptr_t)(0x77 + i); g_expect[2] = (void*)(uintptr_t)(0x3000 + i);
            g_expect[3] = (void*)(uintptr_t)(0x4000 + i);
            badRet += wrap(g_expect[0], g_expect[1], g_expect[2], g_expect[3]) != 0xA5A5A5A55A5A5A5Aull;
        }
        report(g_chkBad == 0 && badRet == 0, "wrapper pass-through (pcb_skip_zero=%d): rcx/rdx/r8/r9, 64-bit rax, %s16-byte aligned buffer: bad %lld/%lld", skip,
               skip ? "" : "zeroed ", g_chkBad, badRet);
    }
    g_cfg.pcbSkipZero = 0;
#ifdef VERIFY_EQUIVALENCE
    show("pcbWrap", g_vWrap);
    report(g_vWrap.mismatches.load() == 0 && g_vWrap.verified.load() > 0, "verify: wrapper buffer zero check, 0 mismatches");
    negative("pcb wrapper (dirty buffer)", g_vWrap, 1, [&] { for (int i = 0; i < 10; ++i) wrap(g_expect[0], g_expect[1], g_expect[2], g_expect[3]); });
#endif
    // Runtime OFF -> ON toggle for F_PCBWRAP (while F_PCBWRAP is OFF, wrap() jumps to o_PcbWrap -> real IntersectImpl, not impl_check)
    {
        Tree& T = trees[0];
        Self s{}; s.node = &T.mem[T.root];
        float org[4] = {rays[0][0], rays[0][1], rays[0][2], rays[0][3]}, dir[4] = {rays[0][4], rays[0][5], rays[0][6], 0}, best = k_big;
        Query q{8, 0, org, dir, &best};
        uint8_t hr[256] = {};
#ifdef VERIFY_EQUIVALENCE
        const long long wc0 = g_vWrap.calls.load();
#endif
        report(feature_set(F_PCBWRAP, false) == 1 && *g_feat[F_PCBWRAP].slot[0] == g_feat[F_PCBWRAP].tramp[0],
               "pcb_wrapper runtime OFF: relay -> trampoline");
        const uint64_t rOff = wrap(&s, nullptr, hr, &q) & 0xFF;
        report(rOff == refW[0][0].r
#ifdef VERIFY_EQUIVALENCE
               && g_vWrap.calls.load() == wc0
#endif
               , "pcb_wrapper runtime OFF: returns original wrapper result, detour not entered");
        report(feature_set(F_PCBWRAP, true) == 1 && *g_feat[F_PCBWRAP].slot[0] == g_feat[F_PCBWRAP].detour[0],
               "pcb_wrapper runtime ON: relay -> detour");
        g_chkBad = 0;
        const uint64_t rOn = wrap(g_expect[0], g_expect[1], g_expect[2], g_expect[3]);
        report(g_chkBad == 0 && rOn == 0xA5A5A5A55A5A5A5Aull
#ifdef VERIFY_EQUIVALENCE
               && g_vWrap.calls.load() == wc0 + 1
#endif
               , "pcb_wrapper runtime ON: detour re-entered cleanly");
    }
    g_pcbImpl = realImpl;
}

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    B = test_map_and_resolve(test_exe_path(argc, argv), true, g_tlsPad, sizeof(g_tlsPad));
    if (!B) return 2;
    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    g_cfg.verifyLogMax = 3;
    g_cfg.verifyMaxCalls = 0;
    g_mx0 = _mm_getcsr();
    const bool avx = os_avx();
    int r7[4]; __cpuidex(r7, 7, 0);
    const bool avx2 = avx && (r7[1] & (1 << 5)) != 0;
    printf("final self-test (%s build, %s exe), image %p, avx %d avx2 %d\n", BUILD_KIND, exe_kind(g_res.im.timeDateStamp, g_res.im.sizeOfImage), B,
           (int)avx, (int)avx2);
    if (!avx2) { printf("AVX2 required for q32/pose\n"); return 2; }

    // every code range the setups check, on the untouched mapping
    const RangeDef* ranges[] = {&kRangePose, &kRangeQ32C, &kRangeQ32, &kRangeWrap, &kRangeDecode, &kRangeRs, &kRangeRsSite, &kRangePrepW, &kRangePcbHead};
    int rok = 0; for (auto* r : ranges) rok += range_ok(B, *r);
    report(rok == 9, "code ranges (masked signatures) on the untouched mapping: %d/9 match", rok);

    test_raysphere();
    test_pose(avx2);
    test_q32(avx2);
    test_occl(avx);
    test_pcb();

    printf("\nnear stub page: %zu of %zu bytes used\n", g_stubUsed, kStubSize);
#ifdef VERIFY_EQUIVALENCE
    const long long mm = fin_mismatches() + g_vOCCL.mismatches.load();
    report(mm == 0, "verify mismatches over all new hooks (negative tests excluded): %lld", mm);
#endif
    g_cfg.occl = 1; g_cfg.occlSnap = 1; g_cfg.pcbWrap = g_cfg.pcbDecode = g_cfg.q32 = g_cfg.raySphere = g_cfg.pose = 1;
    if (GetEnvironmentVariableW(L"SWIFTCAST_SELFTEST_JSON_DIR", g_cfg.logDir, MAX_PATH)) write_result_json(true);
    printf("final self-test (%s, %s exe): %s (%d failed checks)\n", BUILD_KIND, exe_kind(g_res.im.timeDateStamp, g_res.im.sizeOfImage),
           g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
