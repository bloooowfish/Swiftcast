// kernels.h - Phase 1 lossless kernels for FFXIV EVERCOLD BENCH (ffxiv_dx11.exe, TimeDateStamp 0x6B06A7AF).
// Shared by the proxy DLL (src/swiftcast.cpp) and the offline equivalence harness (test/equiv_harness.cpp).
//
// Rules (HANDOFF spec section 5):
//  * q40 / occl are bit-exact re-implementations: same IEEE operations, same operand order, no FMA
//    contraction (build with -ffp-contract=off). Any bit difference against the original is a defect.
//  * SST is a *conservative prefilter*: it may only reject inputs for which the original
//    IntersectSweptSphereTriangle is guaranteed to return 0. Everything else falls through to the
//    original code via the trampoline, so hit/miss and t stay identical.
//    v1 (sst_prefilter): independent 3D tests - lossless but costlier than the original early-out (in-game regression).
//    v2 (sst_xz_reject): exact replica of the original's own X/Z early-out - same decision, no output writes.
#pragma once
#include <immintrin.h>
#include <stdint.h>
#include <string.h>
#include <math.h>

#if defined(__clang__)
#define KERN_TARGET(x) __attribute__((target(x)))
#else
#define KERN_TARGET(x)
#endif

namespace kern {

static inline float f_from_bits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

// Ordered add/mul: when BOTH operands are NaN, x86 returns the first source operand's NaN (quieted), so the payload/sign
// of a NaN result depends on operand order. The compiler treats fadd/fmul as commutative and may swap the operands of
// _mm_add_ps/_mm_mul_ps, so kernels whose float outputs come from float inputs pin the original's order here (a first).
// Plain arithmetic otherwise: same instruction, same rounding, MXCSR honoured.
#if defined(__clang__)
static inline __m128 add_o(__m128 a, __m128 b) { __asm__("addps %1, %0" : "+x"(a) : "x"(b)); return a; }
static inline __m128 mul_o(__m128 a, __m128 b) { __asm__("mulps %1, %0" : "+x"(a) : "x"(b)); return a; }
static inline __m128 add_o_ss(__m128 a, __m128 b) { __asm__("addss %1, %0" : "+x"(a) : "x"(b)); return a; }
// {vex3}: LLVM's assembler otherwise swaps the sources of a commutable VEX op to get the 2-byte VEX prefix when the second
// source is ymm8-15 (VEX3 -> VEX2 optimisation), which flips the NaN precedence; the forced 3-byte form keeps a first.
KERN_TARGET("avx") static inline __m128 add_o128_vex(__m128 a, __m128 b) { __m128 r; __asm__("%{vex3%} vaddps %2, %1, %0" : "=x"(r) : "x"(a), "x"(b)); return r; }
KERN_TARGET("avx") static inline __m128 mul_o128_vex(__m128 a, __m128 b) { __m128 r; __asm__("%{vex3%} vmulps %2, %1, %0" : "=x"(r) : "x"(a), "x"(b)); return r; }
KERN_TARGET("avx") static inline __m256 add_o256(__m256 a, __m256 b) { __m256 r; __asm__("%{vex3%} vaddps %2, %1, %0" : "=x"(r) : "x"(a), "x"(b)); return r; }
KERN_TARGET("avx") static inline __m256 mul_o256(__m256 a, __m256 b) { __m256 r; __asm__("%{vex3%} vmulps %2, %1, %0" : "=x"(r) : "x"(a), "x"(b)); return r; }
KERN_TARGET("avx") static inline __m256 sub_o256(__m256 a, __m256 b) { __m256 r; __asm__("%{vex3%} vsubps %2, %1, %0" : "=x"(r) : "x"(a), "x"(b)); return r; }
#else
#error "kernels.h: ordered NaN-propagating arithmetic needs clang inline asm"
#endif

// ---------------------------------------------------------------------------------------------
// [1-C] unpackQuaternion40 (0x141FF5B80)  -  __int64 (const uint8_t* packed, __m128* outQuat /*16B aligned*/)
// Original: 16-iteration scalar byte loop emulating PSHUFB with the table at 0x14264F880, then
// lane-1 >> 4, & {FFF,FFF,FFF,0} | {0,0,0,7FF}, cvtdq2ps, -2047, * 0x39B51B97, horizontal sum of
// squares, w = (1-s) <= 0 ? 0 : rsqrtps(1-s)*(1-s), sign from bit 0x40 of byte 4, insert by (byte4 & 0x30).
// Only bytes 0..4 influence the result (the original reads 8 bytes; bytes 5..7 are masked out),
// so this version reads exactly 5 bytes.
// ---------------------------------------------------------------------------------------------
KERN_TARGET("ssse3")
static inline uint64_t q40(const uint8_t* p, __m128* out)
{
    uint32_t lo; memcpy(&lo, p, 4);
    const uint32_t b4 = p[4];
    const __m128i raw = _mm_set_epi32(0, 0, (int)b4, (int)lo);

    const __m128i tbl = _mm_setr_epi8(0, 1, 0, 0, 1, 2, 0, 0, 3, 4, 0, 0, 0, 0, 0, 0);   // 0x14264F880
    const __m128i sh  = _mm_shuffle_epi8(raw, tbl);
    const __m128i m1  = _mm_setr_epi32(0, -1, 0, 0);                                     // 0x14264F670
    __m128i x2 = _mm_srli_epi32(sh, 4);
    x2 = _mm_and_si128(x2, m1);
    x2 = _mm_or_si128(x2, _mm_andnot_si128(m1, sh));
    x2 = _mm_and_si128(x2, _mm_setr_epi32(0xFFF, 0xFFF, 0xFFF, 0));                     // 0x14264F890
    x2 = _mm_or_si128(x2, _mm_setr_epi32(0, 0, 0, 0x7FF));                              // 0x14264F8A0

    __m128 v = _mm_cvtepi32_ps(x2);
    v = _mm_sub_ps(v, _mm_set1_ps(f_from_bits(0x44FFE000u)));                           // 2047.0f
    v = _mm_mul_ps(v, _mm_set1_ps(f_from_bits(0x39B51B97u)));                           // 1/(2047*sqrt2)

    const __m128 sq = _mm_mul_ps(v, v);
    const __m128 s1 = _mm_add_ps(_mm_shuffle_ps(sq, sq, 0x4e), sq);
    const __m128 s2 = _mm_add_ps(_mm_shuffle_ps(s1, s1, 0xb1), s1);
    const __m128 r  = _mm_sub_ps(_mm_set1_ps(1.0f), s2);                                // 0x142A0A890

    const __m128i bit  = _mm_cmpeq_epi32(_mm_shuffle_epi32(_mm_and_si128(raw, _mm_set1_epi32(0x40)), 0x55),
                                         _mm_set1_epi32(0x40));
    const __m128  rs   = _mm_mul_ps(_mm_rsqrt_ps(r), r);
    const __m128  le   = _mm_cmple_ps(r, _mm_setzero_ps());
    const __m128i sign = _mm_slli_epi32(_mm_srli_epi32(bit, 31), 31);
    const __m128  w    = _mm_xor_ps(_mm_andnot_ps(le, rs), _mm_castsi128_ps(sign));

    const uint32_t sel = b4 & 0x30u;
    __m128 res;
    if (sel == 0x00) {
        res = _mm_move_ss(_mm_shuffle_ps(v, v, 0x93), w);
    } else if (sel == 0x10) {
        const __m128 t0 = _mm_shuffle_ps(v, v, 0x9c);
        res = _mm_shuffle_ps(_mm_unpacklo_ps(t0, w), t0, 0xe4);
    } else if (sel == 0x20) {
        const __m128 t0 = _mm_shuffle_ps(v, v, 0xb4);
        res = _mm_shuffle_ps(t0, _mm_unpackhi_ps(t0, w), 0xb4);
    } else {
        res = _mm_shuffle_ps(v, _mm_unpackhi_ps(v, w), 0xc4);
    }
    _mm_store_ps((float*)out, res);   // original: movaps [rdx]
    return sel;                        // original: movd eax -> rax zero-extended
}

// ---------------------------------------------------------------------------------------------
// [1-D] CullingManager::SoftwareOcclusionInner (0x140258BF0)
//   void* (const uint8_t* mgr, __m128 outScreen[8], __m128 outClip[8], const float corners[8*4])
// Per corner v = (x, y, z, 1):
//   clip = (((Y*c1 + X*c0) + Z*c2) + W*c3) / clip.w                                -> outClip[i]
//   scr  = (((((X*d0 + Y*d1) + Z*d2) + W*d3) / scr.w) + {1,1,0,0}) * scale         -> outScreen[i]
// c0..c3 = mgr+0x25B0..0x25E0, d0..d3 = mgr+0x25F0..0x2620, scale = mgr+0x2630. Returns corners+152.
// The original's thread-safe-static guard only lazily initialises the constant {1,1,0,0}.
// Both call sites (0x140259273, 0x14025B268) pass non-overlapping input/output buffers.
// ---------------------------------------------------------------------------------------------
static const uintptr_t kOcclM1 = 0x25B0, kOcclM2 = 0x25F0, kOcclScale = 0x2630;

static inline void* occl_sse(const uint8_t* mgr, __m128* outScreen, __m128* outClip, const float* corners)
{
    const __m128 c0 = _mm_load_ps((const float*)(mgr + kOcclM1 + 0x00));
    const __m128 c1 = _mm_load_ps((const float*)(mgr + kOcclM1 + 0x10));
    const __m128 c2 = _mm_load_ps((const float*)(mgr + kOcclM1 + 0x20));
    const __m128 c3 = _mm_load_ps((const float*)(mgr + kOcclM1 + 0x30));
    const __m128 d0 = _mm_load_ps((const float*)(mgr + kOcclM2 + 0x00));
    const __m128 d1 = _mm_load_ps((const float*)(mgr + kOcclM2 + 0x10));
    const __m128 d2 = _mm_load_ps((const float*)(mgr + kOcclM2 + 0x20));
    const __m128 d3 = _mm_load_ps((const float*)(mgr + kOcclM2 + 0x30));
    const __m128 sc = _mm_load_ps((const float*)(mgr + kOcclScale));
    const __m128 one = _mm_set1_ps(1.0f);
    const __m128 wc = _mm_mul_ps(one, c3);   // W*c3 is identical for every corner
    const __m128 wd = _mm_mul_ps(one, d3);
    const __m128 off = _mm_setr_ps(1.0f, 1.0f, 0.0f, 0.0f);   // 0x14220CE20
    for (int i = 0; i < 8; ++i) {
        const float* p = corners + 4 * i;
        const __m128 X = _mm_set1_ps(p[0]), Y = _mm_set1_ps(p[1]), Z = _mm_set1_ps(p[2]);
        // operand order = the original's (occl_orig.asm): first operand's NaN wins when both are NaN
        __m128 clip = add_o(add_o(add_o(mul_o(Y, c1), mul_o(X, c0)), mul_o(Z, c2)), wc);
        clip = _mm_div_ps(clip, _mm_shuffle_ps(clip, clip, 0xff));
        _mm_storeu_ps((float*)&outClip[i], clip);
        __m128 scr = add_o(add_o(add_o(mul_o(X, d0), mul_o(Y, d1)), mul_o(Z, d2)), wd);
        scr = _mm_div_ps(scr, _mm_shuffle_ps(scr, scr, 0xff));
        scr = mul_o(_mm_add_ps(scr, off), sc);   // off is a non-NaN constant: order irrelevant
        _mm_storeu_ps((float*)&outScreen[i], scr);
    }
    return (void*)((const char*)corners + 152);
}

// AVX: two corners per 256-bit register (one per 128-bit lane), same per-element operations.
KERN_TARGET("avx")
static inline void* occl_avx(const uint8_t* mgr, __m128* outScreen, __m128* outClip, const float* corners)
{
    const __m256 c0 = _mm256_broadcast_ps((const __m128*)(mgr + kOcclM1 + 0x00));
    const __m256 c1 = _mm256_broadcast_ps((const __m128*)(mgr + kOcclM1 + 0x10));
    const __m256 c2 = _mm256_broadcast_ps((const __m128*)(mgr + kOcclM1 + 0x20));
    const __m256 c3 = _mm256_broadcast_ps((const __m128*)(mgr + kOcclM1 + 0x30));
    const __m256 d0 = _mm256_broadcast_ps((const __m128*)(mgr + kOcclM2 + 0x00));
    const __m256 d1 = _mm256_broadcast_ps((const __m128*)(mgr + kOcclM2 + 0x10));
    const __m256 d2 = _mm256_broadcast_ps((const __m128*)(mgr + kOcclM2 + 0x20));
    const __m256 d3 = _mm256_broadcast_ps((const __m128*)(mgr + kOcclM2 + 0x30));
    const __m256 sc = _mm256_broadcast_ps((const __m128*)(mgr + kOcclScale));
    const __m256 one = _mm256_set1_ps(1.0f);
    const __m256 wc = _mm256_mul_ps(one, c3);
    const __m256 wd = _mm256_mul_ps(one, d3);
    const __m256 off = _mm256_setr_ps(1.0f, 1.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.0f, 0.0f);
    for (int i = 0; i < 8; i += 2) {
        const __m256 v = _mm256_loadu_ps(corners + 4 * i);   // lane 3 of each corner is ignored
        const __m256 X = _mm256_permute_ps(v, 0x00), Y = _mm256_permute_ps(v, 0x55), Z = _mm256_permute_ps(v, 0xaa);
        __m256 clip = add_o256(add_o256(add_o256(mul_o256(Y, c1), mul_o256(X, c0)), mul_o256(Z, c2)), wc);
        clip = _mm256_div_ps(clip, _mm256_permute_ps(clip, 0xff));
        __m256 scr = add_o256(add_o256(add_o256(mul_o256(X, d0), mul_o256(Y, d1)), mul_o256(Z, d2)), wd);
        scr = _mm256_div_ps(scr, _mm256_permute_ps(scr, 0xff));
        scr = mul_o256(_mm256_add_ps(scr, off), sc);
        _mm256_storeu_ps((float*)&outClip[i], clip);
        _mm256_storeu_ps((float*)&outScreen[i], scr);
    }
    return (void*)((const char*)corners + 152);
}

// ---------------------------------------------------------------------------------------------
// [1-A] IntersectSweptSphereTriangle (0x141DCA8D0) conservative prefilter.
//   char (const float sphere[4] /*c,r*/, const float dir[3], const float v0[3], const float v1[3],
//         const float v2[3], float* outNormal, float* outT)
// Returns 0 = pass to the original, otherwise the reason the original must return 0:
//   1 = swept-sphere AABB misses the triangle AABB on X, Y or Z (the original only tests X and Z),
//   2 = triangle faces away from the motion (the original rejects dot(n^, dir) >= 0 after normalising),
//   3 = a plane separates the sphere from all three vertices and the sphere moves away from it
//       ("behind-plane"; uses min over the vertices, so it also holds for sliver triangles).
// Soundness:
//  * Every hit the original can report (face ray hit at c - n^r + t*d, penetration check within
//    2r+1e-4, vertex-inside, edge/vertex sweeps) is a geometric contact of the sphere with the
//    triangle at some t >= 0 up to the original's own float error, so the sphere AABB at that t
//    overlaps the triangle AABB on all axes and the centre cannot be more than r behind the plane
//    while receding. Rejection uses a spatial margin on top of r:
//      m = 1e-3 + 1e-4*max|coord| + (4e-3 + 1.5*sqrt(max(0,|d|^2-1))) * (max|v_i - c| + r)
//    which covers the vertex-sweep cancellation error (~sqrt(16 eps)*distance) found by the
//    offline harness (test/equiv_harness.cpp) and any non-unit direction.
//  * The face normal n is computed with the original's exact float expression
//    n = cross(v1 - v0, v2 - v1); the original's normalised dot has the same sign whenever
//    |dot(n,d)| > 1e-4 |n||d| (its rounding is ~4e-7 relative). Only used while |n|^2 is in
//    [1e-30, 1e30] so the original takes its regular normalisation path (not the (0,1,0) fallback).
//  * Non-finite inputs, negative radius or |coord| >= 1e7 are never rejected.
// The original writes outNormal / outT on some of its own reject paths; all 14 callers test al
// first and read neither output when 0 is returned (checked call site by call site).
// ---------------------------------------------------------------------------------------------
enum { SST_PASS = 0, SST_REJ_AABB = 1, SST_REJ_FACING = 2, SST_REJ_BEHIND = 3 };

static inline float fabs_(float x) { return x < 0.0f ? -x : x; }

static inline int sst_prefilter(const float* s, const float* d, const float* v0, const float* v1, const float* v2)
{
    const float r = s[3];
    float chk = r * 0.0f, amax = r;
    for (int a = 0; a < 3; ++a) {
        chk += s[a] * 0.0f + d[a] * 0.0f + v0[a] * 0.0f + v1[a] * 0.0f + v2[a] * 0.0f;
        const float m1 = fabs_(s[a]), m2 = fabs_(v0[a]), m3 = fabs_(v1[a]), m4 = fabs_(v2[a]);
        if (m1 > amax) amax = m1;
        if (m2 > amax) amax = m2;
        if (m3 > amax) amax = m3;
        if (m4 > amax) amax = m4;
    }
    if (!(chk == 0.0f)) return SST_PASS;          // NaN / Inf somewhere
    if (!(r >= 0.0f) || !(amax < 1.0e7f)) return SST_PASS;

    // (2) Facing: the original computes n = cross(v1 - v0, v2 - v1) with exactly these float operations,
    // normalises it and returns 0 when dot(n^, d) >= 0. Decide only when the sign is unambiguous.
    const float e0x = v1[0] - v0[0], e0y = v1[1] - v0[1], e0z = v1[2] - v0[2];
    const float e1x = v2[0] - v1[0], e1y = v2[1] - v1[1], e1z = v2[2] - v1[2];
    const float nx = e1z * e0y - e1y * e0z;
    const float ny = e1x * e0z - e0x * e1z;
    const float nz = e0x * e1y - e1x * e0y;
    const float nnf = (nx * nx + ny * ny) + nz * nz;
    const bool nOk = nnf > 1.0e-30f && nnf < 1.0e30f;   // original takes its regular normalisation path
    const double Nx = nx, Ny = ny, Nz = nz;
    const double nn = Nx * Nx + Ny * Ny + Nz * Nz;
    const double dd = (double)d[0] * d[0] + (double)d[1] * d[1] + (double)d[2] * d[2];
    const double dn = Nx * d[0] + Ny * d[1] + Nz * d[2];
    const double tol2 = 1.0e-8 * nn * dd;          // (1e-4 |n||d|)^2
    if (nOk && dn > 0.0 && dn * dn > tol2) return SST_REJ_FACING;

    // Safety margin for the geometric tests. The original's vertex sweep (ray vs sphere(v, r^2),
    // 0x14213E3E0) evaluates (m.d)^2 - (|m|^2 - r^2) in float: catastrophic cancellation lets it report
    // "hits" whose true distance to the vertex is up to ~sqrt(16 eps)*|m| beyond r, and a non-unit d
    // adds sqrt(|d|^2 - 1)*|m|. |m| <= D = max |v_i - c|; the edge sweep runs over c + d*(D + r).
    const double ax = (double)v0[0] - s[0], ay = (double)v0[1] - s[1], az = (double)v0[2] - s[2];
    const double bx = (double)v1[0] - s[0], by = (double)v1[1] - s[1], bz = (double)v1[2] - s[2];
    const double cx = (double)v2[0] - s[0], cy = (double)v2[1] - s[1], cz = (double)v2[2] - s[2];
    double D2 = ax * ax + ay * ay + az * az;
    const double qb = bx * bx + by * by + bz * bz, qc = cx * cx + cy * cy + cz * cz;
    if (qb > D2) D2 = qb;
    if (qc > D2) D2 = qc;
    const double dirErr = dd > 1.0 ? sqrt(dd - 1.0) : 0.0;
    const double mD = 1.0e-3 + 1.0e-4 * (double)amax + (4.0e-3 + 1.5 * dirErr) * (sqrt(D2) + (double)r);
    if (!(mD < 1.0e6)) return SST_PASS;

    // (3) Separating plane: if every vertex lies more than r + m on the +N side of the centre and the
    // centre moves toward -N, no point of the triangle (convex hull of the vertices) is ever within
    // r + m of the centre. Valid for ANY direction N, so float noise in N (slivers) cannot break it.
    if (dn < 0.0 && dn * dn > tol2 && nn > 0.0) {
        const double sa = ax * Nx + ay * Ny + az * Nz, sb = bx * Nx + by * Ny + bz * Nz, sc = cx * Nx + cy * Ny + cz * Nz;
        double smin = sa < sb ? sa : sb;
        if (sc < smin) smin = sc;
        const double lim = (double)r + mD;
        if (smin > 0.0 && smin * smin > lim * lim * nn) return SST_REJ_BEHIND;
    }

    // (1) 3D slab test on t in [0, +inf) of the sphere AABB against the triangle AABB (the original only
    // tests X and Z). d may be any finite vector (unit length in practice).
    const float m = (float)mD;
    float tmin = 0.0f, tmax = f_from_bits(0x7F800000u);   // +inf
    for (int a = 0; a < 3; ++a) {
        float lo = v0[a], hi = v0[a];
        if (v1[a] < lo) lo = v1[a];
        if (v1[a] > hi) hi = v1[a];
        if (v2[a] < lo) lo = v2[a];
        if (v2[a] > hi) hi = v2[a];
        lo = lo - r - m;
        hi = hi + r + m;
        const float c = s[a], da = d[a];
        if (da == 0.0f) {
            if (c < lo || c > hi) return SST_REJ_AABB;
            continue;
        }
        float t0 = (lo - c) / da, t1 = (hi - c) / da;   // finite / non-zero: never NaN
        if (t0 > t1) { const float t = t0; t0 = t1; t1 = t; }
        if (t0 > tmin) tmin = t0;
        if (t1 < tmax) tmax = t1;
    }
    if (tmin > tmax) return SST_REJ_AABB;
    return SST_PASS;
}

// ---------------------------------------------------------------------------------------------
// [1-A v2] Branchless replica of the ORIGINAL X/Z slab test of IntersectSweptSphereTriangle
// (0x141DCA944..0x141DCAABD). Returns true exactly when the original returns 0 from that test, i.e.
// before its first output write (0x141DCAB19), so "skip the call" == "call the original" including the
// outNormal / t buffers. ~90% of the original's in-game time is prologue + this test + epilogue.
//  * min/max replicate comiss+jbe: min01 = (a > b) ? b : a == minps(b, a) (NaN and +-0 included).
//  * X and Z run in two lanes; lanes 2/3 are inert (1.0).
//  * Parallel lanes (d*d < eps, ordered) never use t1/t2; their divisor is replaced by 1 so the replica
//    cannot raise a divide-by-zero flag the original would not raise.
// Constants come from the game image (rip-relative operands of the original): 1.0 at 0x1421E5D08,
// eps (0x358637BE ~ 1e-6) at 0x14228C930, FLT_MAX at 0x14220AAD0.
// Verified offline against the mapped original (12M random cases, 0 mismatches).
// ---------------------------------------------------------------------------------------------
struct SstXzConst { __m128 one, eps, big; };
static const uint32_t kSstXzOneBits = 0x3F800000u, kSstXzEpsBits = 0x358637BEu, kSstXzBigBits = 0x7F7FFFFFu;

static inline SstXzConst sst_xz_const(float one, float eps, float big)
{
    SstXzConst k; k.one = _mm_set1_ps(one); k.eps = _mm_set1_ps(eps); k.big = _mm_set1_ps(big); return k;
}

KERN_TARGET("sse4.1")
static inline bool sst_xz_reject(const SstXzConst& k, const float* s, const float* d, const float* a, const float* b, const float* c)
{
    const __m128 A = _mm_setr_ps(a[0], a[2], 1.0f, 1.0f), B = _mm_setr_ps(b[0], b[2], 1.0f, 1.0f);
    const __m128 C = _mm_setr_ps(c[0], c[2], 1.0f, 1.0f), S = _mm_setr_ps(s[0], s[2], 1.0f, 1.0f);
    const __m128 D = _mm_setr_ps(d[0], d[2], 1.0f, 1.0f);
    const __m128 R = _mm_set1_ps(s[3]);
    const __m128 zero = _mm_setzero_ps();
    const __m128 mn = _mm_min_ps(C, _mm_min_ps(B, A));
    const __m128 mx = _mm_max_ps(C, _mm_max_ps(B, A));
    const __m128 lo = _mm_sub_ps(_mm_sub_ps(mn, R), S);
    const __m128 hi = _mm_sub_ps(_mm_add_ps(mx, R), S);
    const __m128 par = _mm_cmplt_ps(_mm_mul_ps(D, D), k.eps);                       // eps > d*d (ordered)
    const __m128 inv = _mm_div_ps(k.one, _mm_blendv_ps(D, k.one, par));
    const __m128 t1 = _mm_mul_ps(lo, inv), t2 = _mm_mul_ps(hi, inv);
    const __m128 sw = _mm_cmpgt_ps(t1, t2);                                          // t1 > t2 (ordered)
    const __m128 tn = _mm_blendv_ps(t1, t2, sw), tf = _mm_blendv_ps(t2, t1, sw);
    const __m128 parRej = _mm_or_ps(_mm_cmpgt_ps(lo, zero), _mm_cmpgt_ps(zero, hi));
    const __m128 tnX = _mm_blendv_ps(_mm_max_ps(tn, zero), zero, par);              // X: parallel -> [0, big]
    const __m128 tfX = _mm_blendv_ps(tf, k.big, par);
    const __m128 rejX = _mm_blendv_ps(_mm_cmpgt_ps(tnX, tfX), parRej, par);
    const __m128 tnXb = _mm_shuffle_ps(tnX, tnX, 0), tfXb = _mm_shuffle_ps(tfX, tfX, 0);
    const __m128 rejZ = _mm_blendv_ps(_mm_cmpgt_ps(_mm_max_ps(tn, tnXb), _mm_min_ps(tf, tfXb)), parRej, par);  // Z: near = max(tnZ, tnX), far = min(tfZ, tfX)
    return ((_mm_movemask_ps(rejX) & 1) | (_mm_movemask_ps(rejZ) & 2)) != 0;
}

} // namespace kern
