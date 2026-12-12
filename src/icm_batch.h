// icm_batch.h - caller-side batch prefilter for ColliderMesh::RayIntersectFunctor.IntersectCheckMaterial
// (ICM, 0x14213AA80). Compiled into dinput8.dll (feature icm_batch, report section 4.15) and part of source_hash.
//
// Original ICM (analysis\static\icm.asm):
//   uint32 ICM(Functor* f, const Tri12* tris, uint32 count, const float* const* vref, const float* s, const float* d, void* a7)
//     if (!count) return 0xFFFFFFFF;
//     float n[3] = {0,0,0}; float t /*uninitialised home slot*/; int32 result = -1;
//     mask = f[+0x10], val = f[+0x18]
//     for i in [0, count): Tri12 = {u8 i0, i1, i2, pad, u64 mat @+4}
//       x = mask & mat; pass = val ? x == val : x != 0
//       if pass: v0/v1/v2 = *vref + 12*i0/i1/i2
//                if SST(s, d, v0, v1, v2, n, &t): f->vtbl[1](f, v0, v1, v2, d, i, n, t, a7, &result)
//     return result
// Replacement: the same loop, but filtered triangles are taken 4 at a time and the SST X/Z early-out is evaluated
// for all 4 at once (lane-wise the SAME operations as kern::sst_xz_reject, with s/d broadcast). SST is called only
// for triangles that pass X/Z; callbacks run in the same order with the same arguments.
// Why this is exact:
//   * a triangle rejected in X/Z makes the original SST return 0 without writing n or t (offline probe, 12M cases),
//     so the original iteration for it changes nothing - skipping it is unobservable;
//   * the X/Z decision depends only on s, d and the 3 vertices; IDA Q3: no callback writes s, d, vertices,
//     triangles, the material mask, *vref or the functor's mask/value, so deciding a batch before running the
//     earlier callbacks of that batch gives the same decisions;
//   * callbacks read n[0..2] only (scalar movss at +0/+4/+8) and t by value; both evolve exactly as in the original;
//   * SST never reads *t or n before writing them (sst.asm 0x141DCAB19.., IntersectSweptSphereLineSegment
//     0x14213F090 only stores through its t pointer), and every hit writes both, so ICM's uninitialised t is never
//     observed: starting from t = 0 here is equivalent.
#pragma once
#include "kernels.h"

namespace kern {

typedef char (*PFN_SSTk)(const float*, const float*, const float*, const float*, const float*, float*, float*);
// vtbl[1]: (f, v0, v1, v2, d, triIdx, n, t, a7, &result); return value unused by ICM
typedef void (*PFN_IcmCb)(void*, const float*, const float*, const float*, const float*, uint32_t, float*, float, void*, int32_t*);

struct XzBatch { __m128 R, SX, SZ, invX, invZ, big; int parX, parZ; };

// Per-call constants. Mirrors the replica's par / inv computation on lanes (d.x, d.z).
KERN_TARGET("sse4.1")
static inline void xz_batch_setup(const SstXzConst& k, const float* s, const float* d, XzBatch& b)
{
    const __m128 D = _mm_setr_ps(d[0], d[2], 1.0f, 1.0f);
    const __m128 par = _mm_cmplt_ps(_mm_mul_ps(D, D), k.eps);
    const __m128 inv = _mm_div_ps(k.one, _mm_blendv_ps(D, k.one, par));
    const int pm = _mm_movemask_ps(par);
    b.parX = pm & 1; b.parZ = (pm >> 1) & 1;
    b.invX = _mm_shuffle_ps(inv, inv, 0x00); b.invZ = _mm_shuffle_ps(inv, inv, 0x55);
    b.R = _mm_set1_ps(s[3]); b.SX = _mm_set1_ps(s[0]); b.SZ = _mm_set1_ps(s[2]); b.big = k.big;
}

// 4 triangles, one per lane. Returns a 4-bit mask: bit j set = triangle j rejected in X/Z.
KERN_TARGET("sse4.1")
static inline int xz_reject4(const XzBatch& b, __m128 aX, __m128 aZ, __m128 bX, __m128 bZ, __m128 cX, __m128 cZ)
{
    const __m128 zero = _mm_setzero_ps();
    const __m128 loX = _mm_sub_ps(_mm_sub_ps(_mm_min_ps(cX, _mm_min_ps(bX, aX)), b.R), b.SX);
    const __m128 hiX = _mm_sub_ps(_mm_add_ps(_mm_max_ps(cX, _mm_max_ps(bX, aX)), b.R), b.SX);
    const __m128 loZ = _mm_sub_ps(_mm_sub_ps(_mm_min_ps(cZ, _mm_min_ps(bZ, aZ)), b.R), b.SZ);
    const __m128 hiZ = _mm_sub_ps(_mm_add_ps(_mm_max_ps(cZ, _mm_max_ps(bZ, aZ)), b.R), b.SZ);
    __m128 rejX, tnX, tfX, rejZ;
    if (b.parX) {
        rejX = _mm_or_ps(_mm_cmpgt_ps(loX, zero), _mm_cmpgt_ps(zero, hiX));
        tnX = zero; tfX = b.big;
    } else {
        const __m128 t1 = _mm_mul_ps(loX, b.invX), t2 = _mm_mul_ps(hiX, b.invX);
        const __m128 sw = _mm_cmpgt_ps(t1, t2);
        tnX = _mm_max_ps(_mm_blendv_ps(t1, t2, sw), zero);
        tfX = _mm_blendv_ps(t2, t1, sw);
        rejX = _mm_cmpgt_ps(tnX, tfX);
    }
    if (b.parZ) {
        rejZ = _mm_or_ps(_mm_cmpgt_ps(loZ, zero), _mm_cmpgt_ps(zero, hiZ));
    } else {
        const __m128 t1 = _mm_mul_ps(loZ, b.invZ), t2 = _mm_mul_ps(hiZ, b.invZ);
        const __m128 sw = _mm_cmpgt_ps(t1, t2);
        const __m128 tn = _mm_blendv_ps(t1, t2, sw), tf = _mm_blendv_ps(t2, t1, sw);
        rejZ = _mm_cmpgt_ps(_mm_max_ps(tn, tnX), _mm_min_ps(tf, tfX));
    }
    return _mm_movemask_ps(_mm_or_ps(rejX, rejZ));
}

// Walks the triangles of one ICM call exactly as ICM does (material filter, in order) and hands them over 4 at a
// time with the X/Z decision of each lane: fn(P, idx, m, rej) with P[j][0..2] = vertex pointers and idx[j] = triangle
// index of lane j < m (lanes m..3 repeat lane 0 and must be ignored), rej bit j = lane j rejected in X/Z.
// Shared by the shipped detour (icm_batched) and the VERIFY build, so both see the same batches and decisions.
template <class Fn>
KERN_TARGET("sse4.1")
static inline void icm_batches(const uint8_t* tris, uint32_t count, uint64_t mask, uint64_t val, const float* const* vref,
                               const XzBatch& xb, Fn&& fn)
{
    uint32_t i = 0;
    for (;;) {
        uint32_t idx[4];
        int m = 0;
        while (m < 4 && i < count) {
            uint64_t mat;
            memcpy(&mat, tris + 12 * (size_t)i + 4, 8);
            const uint64_t x = mask & mat;
            if (val ? x == val : x != 0) idx[m++] = i;
            ++i;
        }
        if (m == 0) break;
        const float* vb = *vref;
        const float* P[4][3];
        for (int j = 0; j < 4; ++j) {
            const uint8_t* tr = tris + 12 * (size_t)idx[j < m ? j : 0];
            P[j][0] = vb + 3 * (size_t)tr[0]; P[j][1] = vb + 3 * (size_t)tr[1]; P[j][2] = vb + 3 * (size_t)tr[2];
        }
        const int rej = xz_reject4(xb,
            _mm_setr_ps(P[0][0][0], P[1][0][0], P[2][0][0], P[3][0][0]), _mm_setr_ps(P[0][0][2], P[1][0][2], P[2][0][2], P[3][0][2]),
            _mm_setr_ps(P[0][1][0], P[1][1][0], P[2][1][0], P[3][1][0]), _mm_setr_ps(P[0][1][2], P[1][1][2], P[2][1][2], P[3][1][2]),
            _mm_setr_ps(P[0][2][0], P[1][2][0], P[2][2][0], P[3][2][0]), _mm_setr_ps(P[0][2][2], P[1][2][2], P[2][2][2], P[3][2][2]));
        fn(P, idx, m, rej);
    }
}

static inline void icm_mask_val(const void* f, uint64_t* mask, uint64_t* val)
{
    memcpy(mask, (const uint8_t*)f + 0x10, 8);
    memcpy(val, (const uint8_t*)f + 0x18, 8);
}

// Drop-in replacement for ICM. 'sst' = the original SST (its trampoline when SST itself is hooked).
KERN_TARGET("sse4.1")
static inline uint32_t icm_batched(void* f, const uint8_t* tris, uint32_t count, const float* const* vref, const float* s,
                                   const float* d, void* a7, PFN_SSTk sst, const SstXzConst& k)
{
    if (count == 0) return 0xFFFFFFFFu;
    alignas(16) float n[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    float t = 0.0f;                      // original: uninitialised; SST writes it before any read and on every hit
    int32_t result = -1;
    uint64_t mask, val;
    icm_mask_val(f, &mask, &val);
    const PFN_IcmCb cb = (PFN_IcmCb)(*(void***)f)[1];
    XzBatch xb;
    xz_batch_setup(k, s, d, xb);
    icm_batches(tris, count, mask, val, vref, xb, [&](auto P, const uint32_t* idx, int m, int rej) {
        const int live = ~rej & ((1 << m) - 1);
        for (int j = 0; j < m; ++j)
            if ((live >> j) & 1)
                if (sst(s, d, P[j][0], P[j][1], P[j][2], n, &t)) cb(f, P[j][0], P[j][1], P[j][2], d, idx[j], n, t, a7, &result);
    });
    return (uint32_t)result;
}

} // namespace kern
