// kernels_ext.h - F_Flip_Final kernels for FFXIV EVERCOLD BENCH (ffxiv_dx11.exe, TimeDateStamp 0x6B06A7AF).
// Shared by the proxy DLL (src/swiftcast.cpp) and the offline probes (proto/*_probe.cpp, test/hook_selftest.cpp), so the
// code verified offline is the code that ships. Part of source_hash (build.ps1).
// Same rules as kernels.h: same IEEE operations in the same operand order, no FMA contraction (-ffp-contract=off);
// any bit difference against the original in an observed output is a defect.
#pragma once
#include <atomic>
#include "kernels.h"

namespace kern {

// ---------------------------------------------------------------------------------------------
// ColliderMesh.Raycast (0x1421384D0) -> IntersectRaySphere (0x14213E0C0) at call site 0x14213859E.
// Original (o = ray origin, d = ray dir, s = {cx, cy, cz, r}, out = t):
//   my = o.y - s.y; mx = o.x - s.x; mz = o.z - s.z
//   b = (my*d.y + mx*d.x) + mz*d.z;  c = ((my*my + mx*mx) + mz*mz) - r*r
//   if (c > 0 && b > 0) return 0          // comiss c,0 / jbe; comiss b,0 / ja   (NaN: falls through)
//   disc = b*b - c
//   if (0 > disc) return 0                // comiss 0,disc / jbe -> hit; NaN -> hit
//   *out = max(-b - sqrt(disc), 0)-ish; return 1     // sqrtf error path unreachable (disc >= 0 or NaN here)
// The only caller of this site never reads *out ([rbp-0x70] is referenced by the lea alone) and reads only al, so
// the hit test alone is enough. Shipped form: kRaySphereCode below, copied into the executable stub page near the image
// and targeted directly by the call site's rel32 (no relay jump). b and c use the original's own instruction sequence
// (same operations and operand order; xmm6 -> xmm5); then disc = b*b - c is computed unconditionally and the two exits
// are folded into masks instead of branches:  miss = (0 < c & 0 < b) | (disc < 0)   (cmpltss: ordered, NaN -> 0,
// exactly the comiss/jbe/ja outcomes), eax = low dword of miss + 1 -> 0 or 1. No frame, no xmm6/7 spills, no sqrt, no
// store to *out: a leaf that touches no stack, rax and xmm0-5 only. The caller tests al.
// Measured (raysphere_probe): never slower than the original, whether the hit/miss sequence is learnable or not.
// raysphere_hit_br is the same decision in C with the original's branch order (reference for probes / verify build).
// ---------------------------------------------------------------------------------------------
static const uint8_t kRaySphereCode[144] = {
    0xf3, 0x0f, 0x10, 0x19,                     //   0 movss   xmm3, [rcx]        o.x
    0xf3, 0x0f, 0x10, 0x61, 0x04,               //   4 movss   xmm4, [rcx+4]      o.y
    0xf3, 0x41, 0x0f, 0x5c, 0x60, 0x04,         //   9 subss   xmm4, [r8+4]       my
    0xf3, 0x41, 0x0f, 0x5c, 0x18,               //  15 subss   xmm3, [r8]         mx
    0xf3, 0x0f, 0x10, 0x51, 0x08,               //  20 movss   xmm2, [rcx+8]
    0xf3, 0x41, 0x0f, 0x5c, 0x50, 0x08,         //  25 subss   xmm2, [r8+8]       mz
    0x0f, 0x28, 0xec,                           //  31 movaps  xmm5, xmm4
    0xf3, 0x0f, 0x59, 0x6a, 0x04,               //  34 mulss   xmm5, [rdx+4]      my*d.y
    0x0f, 0x28, 0xc3,                           //  39 movaps  xmm0, xmm3
    0xf3, 0x0f, 0x59, 0x02,                     //  42 mulss   xmm0, [rdx]        mx*d.x
    0xf3, 0x0f, 0x59, 0xe4,                     //  46 mulss   xmm4, xmm4
    0x0f, 0x28, 0xca,                           //  50 movaps  xmm1, xmm2
    0xf3, 0x0f, 0x59, 0x4a, 0x08,               //  53 mulss   xmm1, [rdx+8]      mz*d.z
    0xf3, 0x0f, 0x58, 0xe8,                     //  58 addss   xmm5, xmm0
    0xf3, 0x41, 0x0f, 0x10, 0x40, 0x0c,         //  62 movss   xmm0, [r8+0xc]     r
    0xf3, 0x0f, 0x59, 0xdb,                     //  68 mulss   xmm3, xmm3
    0xf3, 0x0f, 0x59, 0xd2,                     //  72 mulss   xmm2, xmm2
    0xf3, 0x0f, 0x58, 0xe9,                     //  76 addss   xmm5, xmm1         b
    0xf3, 0x0f, 0x58, 0xe3,                     //  80 addss   xmm4, xmm3
    0xf3, 0x0f, 0x59, 0xc0,                     //  84 mulss   xmm0, xmm0
    0xf3, 0x0f, 0x58, 0xe2,                     //  88 addss   xmm4, xmm2
    0xf3, 0x0f, 0x5c, 0xe0,                     //  92 subss   xmm4, xmm0         c
    0x0f, 0x57, 0xc0,                           //  96 xorps   xmm0, xmm0         0
    0x0f, 0x28, 0xcd,                           //  99 movaps  xmm1, xmm5
    0xf3, 0x0f, 0x59, 0xcd,                     // 102 mulss   xmm1, xmm5
    0xf3, 0x0f, 0x5c, 0xcc,                     // 106 subss   xmm1, xmm4         disc
    0x0f, 0x28, 0xd0,                           // 110 movaps  xmm2, xmm0
    0xf3, 0x0f, 0xc2, 0xd4, 0x01,               // 113 cmpltss xmm2, xmm4         0 < c
    0x0f, 0x28, 0xd8,                           // 118 movaps  xmm3, xmm0
    0xf3, 0x0f, 0xc2, 0xdd, 0x01,               // 121 cmpltss xmm3, xmm5         0 < b
    0x0f, 0x54, 0xd3,                           // 126 andps   xmm2, xmm3
    0xf3, 0x0f, 0xc2, 0xc8, 0x01,               // 129 cmpltss xmm1, xmm0         disc < 0
    0x0f, 0x56, 0xca,                           // 134 orps    xmm1, xmm2         miss mask
    0x66, 0x0f, 0x7e, 0xc8,                     // 137 movd    eax, xmm1          -1 / 0
    0xff, 0xc0,                                 // 141 inc     eax                0 / 1
    0xc3};                                      // 143 ret
// Same arithmetic, the original's branch structure (early-out on c > 0 && b > 0, then disc < 0), without the frame,
// the xmm6/7 spills and the sqrt of the hit path.
static inline char raysphere_hit_br(const float* o, const float* d, const float* s)
{
    const __m128 my = _mm_sub_ss(_mm_load_ss(o + 1), _mm_load_ss(s + 1));
    const __m128 mx = _mm_sub_ss(_mm_load_ss(o), _mm_load_ss(s));
    const __m128 mz = _mm_sub_ss(_mm_load_ss(o + 2), _mm_load_ss(s + 2));
    __m128 b = _mm_mul_ss(my, _mm_load_ss(d + 1));
    b = _mm_add_ss(b, _mm_mul_ss(mx, _mm_load_ss(d)));
    b = _mm_add_ss(b, _mm_mul_ss(mz, _mm_load_ss(d + 2)));
    __m128 c = _mm_mul_ss(my, my);
    c = _mm_add_ss(c, _mm_mul_ss(mx, mx));
    c = _mm_add_ss(c, _mm_mul_ss(mz, mz));
    const __m128 r = _mm_load_ss(s + 3);
    c = _mm_sub_ss(c, _mm_mul_ss(r, r));
    const float bf = _mm_cvtss_f32(b), cf = _mm_cvtss_f32(c);
    if (cf > 0.0f && bf > 0.0f) return 0;                               // ordered compares: NaN -> false
    return _mm_cvtss_f32(_mm_sub_ss(_mm_mul_ss(b, b), c)) < 0.0f ? 0 : 1;
}

// ---------------------------------------------------------------------------------------------
// hkaPose::setPoseLocalSpace (0x141FC0320) & setPoseModelSpace (0x141FC0390): 32 B AVX2 copies
//   ModelSpace=false: dst = pose->[+0x08], flag = 2, (uint16)pose->[+0x38] = 0x0100.
//   ModelSpace=true:  dst = pose->[+0x18], flag = 1, (uint16)pose->[+0x38] = 0x0001.
// ---------------------------------------------------------------------------------------------
template <bool ModelSpace>
KERN_TARGET("avx2")
static inline bool pose_set_space_avx2(uint8_t* pose, const uint8_t* arr, uint64_t* rax)
{
    const uint8_t* skel; memcpy(&skel, pose, 8);
    int32_t n; memcpy(&n, skel + 0x30, 4);
    const uint8_t* src; memcpy(&src, arr, 8);
    uint8_t* dst; memcpy(&dst, pose + (ModelSpace ? 0x18 : 0x08), 8);
    if (n < 0 || n > (1 << 20)) return false;
    const size_t bytes = (size_t)n * 48;
    if (bytes) {
        if (((uintptr_t)src | (uintptr_t)dst) & 15) return false;
        if (src != dst && src < dst + bytes && dst < src + bytes) return false;
        size_t i = 0;
        for (; i + 128 <= bytes; i += 128) {
            const __m256i a = _mm256_loadu_si256((const __m256i*)(src + i)), b = _mm256_loadu_si256((const __m256i*)(src + i + 32));
            const __m256i c = _mm256_loadu_si256((const __m256i*)(src + i + 64)), e = _mm256_loadu_si256((const __m256i*)(src + i + 96));
            _mm256_storeu_si256((__m256i*)(dst + i), a); _mm256_storeu_si256((__m256i*)(dst + i + 32), b);
            _mm256_storeu_si256((__m256i*)(dst + i + 64), c); _mm256_storeu_si256((__m256i*)(dst + i + 96), e);
        }
        for (; i + 32 <= bytes; i += 32) _mm256_storeu_si256((__m256i*)(dst + i), _mm256_loadu_si256((const __m256i*)(src + i)));
        if (i < bytes) _mm_store_si128((__m128i*)(dst + i), _mm_load_si128((const __m128i*)(src + i)));
    }
    uint8_t* fl; memcpy(&fl, pose + 0x28, 8);
    const uint32_t fval = ModelSpace ? 1u : 2u;
    if (n > 0) {
        if (fl < pose + 0x30 && fl + 4 * (size_t)n > pose + 0x28) {
            for (int32_t i = 0; i < n; ++i) { uint8_t* f; memcpy(&f, pose + 0x28, 8); memcpy(f + 4 * (size_t)i, &fval, 4); }
        } else if (n >= 8) {
            const __m256i fv = _mm256_set1_epi32((int)fval);
            int32_t i = 0;
            for (; i + 8 <= n; i += 8) _mm256_storeu_si256((__m256i*)(fl + 4 * (size_t)i), fv);
            if (i < n) _mm256_storeu_si256((__m256i*)(fl + 4 * ((size_t)n - 8)), fv);
        } else if (n >= 4) {
            const __m128i fv = _mm_set1_epi32((int)fval);
            _mm_storeu_si128((__m128i*)fl, fv);
            _mm_storeu_si128((__m128i*)(fl + 4 * ((size_t)n - 4)), fv);
        } else {
            for (int32_t i = 0; i < n; ++i) memcpy(fl + 4 * (size_t)i, &fval, 4);
        }
    }
    const uint16_t w = ModelSpace ? 0x0001u : 0x0100u; memcpy(pose + 0x38, &w, 2);
    *rax = n > 0 ? (uint64_t)(int64_t)n : 0;
    _mm256_zeroupper();
    return true;
}

KERN_TARGET("avx2")
static inline bool pose_set_local_avx2(uint8_t* pose, const uint8_t* arr, uint64_t* rax)
{
    return pose_set_space_avx2<false>(pose, arr, rax);
}

// ---------------------------------------------------------------------------------------------
// hkaPose::calculateBoneModelSpace (0x141FC1780 / Retail 0x141F0DDA0):
// Original sets dirty ancestor bit 0x08 and scans 0..boneIdx linearly; we walk ONLY the dirty
// ancestor chain on stack (preserving exact SSE evaluation order without FMA).
// ---------------------------------------------------------------------------------------------
KERN_TARGET("avx2")
static inline bool pose_calc_bone_model_space(uint8_t* pose, int32_t boneIdx, const float** outPtr)
{
    if (!pose || !outPtr || boneIdx < 0) return false;
    const uint8_t* skel = *(const uint8_t* const*)pose;
    if (!skel) return false;
    int32_t numBones = 0;
    memcpy(&numBones, skel + 0x30, 4);
    if (boneIdx >= numBones) return false;
    uint32_t* flags = *(uint32_t* const*)(pose + 0x28);
    uint8_t* modelPose = *(uint8_t* const*)(pose + 0x18);
    if (!flags || !modelPose || (((uintptr_t)modelPose) & 15)) return false;
    if ((flags[boneIdx] & 2u) == 0) {
        *outPtr = (const float*)(modelPose + (size_t)boneIdx * 48);
        return true;
    }
    const int16_t* parents = *(const int16_t* const*)(skel + 0x18);
    const uint8_t* localPose = *(const uint8_t* const*)(pose + 0x08);
    if (!parents || !localPose || (((uintptr_t)localPose) & 15)) return false;
    int32_t chain[256];
    int depth = 0;
    int32_t cur = boneIdx;
    int32_t dirtyRoot = -1;
    while (flags[cur] & 2u) {
        const int16_t par = parents[cur];
        if (par == -1) { dirtyRoot = cur; break; }
        if (par < 0 || par >= cur || depth >= 256) return false;
        chain[depth++] = cur;
        cur = par;
    }
    if (dirtyRoot >= 0) {
        const uint8_t* src = localPose + (size_t)dirtyRoot * 48;
        uint8_t* dst = modelPose + (size_t)dirtyRoot * 48;
        const __m128 r0 = _mm_load_ps((const float*)src);
        const __m128 r1 = _mm_load_ps((const float*)(src + 16));
        const __m128 r2 = _mm_load_ps((const float*)(src + 32));
        _mm_store_ps((float*)dst, r0);
        _mm_store_ps((float*)(dst + 16), r1);
        _mm_store_ps((float*)(dst + 32), r2);
        flags[dirtyRoot] &= ~2u;
    }
    const __m128 half = _mm_set1_ps(0.5f);
    for (int k = depth - 1; k >= 0; --k) {
        const int32_t b = chain[k];
        const int32_t p = parents[b];
        const uint8_t* parTf = modelPose + (size_t)p * 48;
        const uint8_t* locTf = localPose + (size_t)b * 48;
        uint8_t* outTf = modelPose + (size_t)b * 48;

        const __m128 lt = _mm_load_ps((const float*)locTf);
        const __m128 pq = _mm_load_ps((const float*)(parTf + 16));
        const __m128 prod = mul_o128_vex(lt, pq);
        __m128 cross = _mm_sub_ps(mul_o128_vex(_mm_shuffle_ps(lt, lt, 0xC9), pq),
                                  mul_o128_vex(_mm_shuffle_ps(pq, pq, 0xC9), lt));
        const __m128 pqw = _mm_shuffle_ps(pq, pq, 0xFF);
        cross = mul_o128_vex(_mm_shuffle_ps(cross, cross, 0xC9), pqw);
        __m128 dot = add_o128_vex(_mm_shuffle_ps(prod, prod, 0x55), _mm_shuffle_ps(prod, prod, 0x00));
        dot = add_o128_vex(dot, _mm_shuffle_ps(prod, prod, 0xAA));
        const __m128 wterm = mul_o128_vex(_mm_sub_ps(mul_o128_vex(pqw, pqw), half), lt);
        __m128 tr = add_o128_vex(add_o128_vex(mul_o128_vex(dot, pq), wterm), cross);
        tr = add_o128_vex(tr, tr);
        tr = add_o128_vex(tr, _mm_load_ps((const float*)parTf));
        _mm_store_ps((float*)outTf, tr);

        const __m128 lq = _mm_load_ps((const float*)(locTf + 16));
        const __m128 lqw = _mm_shuffle_ps(lq, lq, 0xFF);
        const __m128 pqxLq = mul_o128_vex(pq, lq);
        __m128 rvec = _mm_sub_ps(mul_o128_vex(_mm_shuffle_ps(lq, lq, 0xC9), pq),
                                 mul_o128_vex(_mm_shuffle_ps(pq, pq, 0xC9), lq));
        rvec = _mm_shuffle_ps(rvec, rvec, 0xC9);
        rvec = add_o128_vex(rvec, mul_o128_vex(lq, pqw));
        rvec = add_o128_vex(rvec, mul_o128_vex(pq, lqw));
        __m128 qdot = add_o128_vex(_mm_shuffle_ps(pqxLq, pqxLq, 0x55), _mm_shuffle_ps(pqxLq, pqxLq, 0x00));
        qdot = add_o128_vex(qdot, _mm_shuffle_ps(pqxLq, pqxLq, 0xAA));
        const __m128 rw = _mm_sub_ps(mul_o128_vex(lqw, pqw), qdot);
        const __m128 rhi = _mm_unpackhi_ps(rvec, rw);
        _mm_store_ps((float*)(outTf + 16), _mm_shuffle_ps(rvec, rhi, 0xC4));

        _mm_store_ps((float*)(outTf + 32),
                     mul_o128_vex(_mm_load_ps((const float*)(parTf + 32)), _mm_load_ps((const float*)(locTf + 32))));
        flags[b] &= ~0xAu;
    }
    *outPtr = (const float*)(modelPose + (size_t)boneIdx * 48);
    return true;
}

// ---------------------------------------------------------------------------------------------
// MeshPCB intersect wrapper (0x14213A3E0, MeshPCB vtable +0x20): zeroes a 3 KB stack vertex buffer (256 x 12 B,
// 16-byte aligned) with a 12-byte scalar store loop and passes it as the 5th argument to IntersectImpl (0x1421390F0);
// rcx/rdx/r8/r9 and rax pass through unchanged. Replacement: same buffer size, zeroed with 16-byte SSE stores.
// (IDA Q4: the leaf path fills [0, numRaw+numCompressed) before reading it with uint8 indices, so the zeroing is
// kept only as a guard against damaged data; pcb_skip_zero=1 drops it.)
// ---------------------------------------------------------------------------------------------
static const size_t kPcbBufBytes = 3072;
static inline void pcb_zero3k_sse(void* p)   // p: 16-byte aligned
{
    const __m128 z = _mm_setzero_ps();
    float* f = (float*)p;
    for (int i = 0; i < 768; i += 16) { _mm_store_ps(f + i, z); _mm_store_ps(f + i + 4, z); _mm_store_ps(f + i + 8, z); _mm_store_ps(f + i + 12, z); }
}

// ---------------------------------------------------------------------------------------------
// MeshPCB.IntersectImpl leaf decode (0x14213920B .. 0x1421392AE). Leaf node: +0x10 min xyz, +0x1C max xyz,
// +0x28 u16 numCompressed, +0x2C u16 numRaw, +0x30 float3 raw[numRaw], then u16[3] compressed[numCompressed].
// Original: memcpy(buf, node+0x30, 12*numRaw); scale = (max - min) / 65535 (subss, divss per axis);
//   for each compressed vertex: buf[numRaw + i] = float(u16) * scale + min   (cvtdq2ps, mulss, addss).
// pcb_decode_leaf does the same operations 4 vertices at a time (12 floats = 3 x 4 lanes, per-lane scale/min
// rotated to match). Only for numRaw + numCompressed <= 256 (the buffer); the patch falls back to the original loop
// otherwise (IDA Q1 guard).
// ---------------------------------------------------------------------------------------------
static const uint32_t kPcb65535Bits = 0x477FFF00u;   // 65535.0f at 0x14221735C
static inline bool pcb_decode_fits(const uint8_t* node)
{
    uint16_t nc, nr; memcpy(&nc, node + 0x28, 2); memcpy(&nr, node + 0x2C, 2);
    return (uint32_t)nc + nr <= 256;
}
static inline __m128 load3f(const float* p) { return _mm_movelh_ps(_mm_castpd_ps(_mm_load_sd((const double*)p)), _mm_load_ss(p + 2)); }
// Decodes the compressed vertices of 'node' into buf + 3*numRaw (raw vertices are the caller's memcpy).
KERN_TARGET("sse4.1")
static inline void pcb_decode_leaf(float* buf, const uint8_t* node, float k65535)
{
    uint16_t nc, nr; memcpy(&nc, node + 0x28, 2); memcpy(&nr, node + 0x2C, 2);
    const int ncomp = nc, nraw = nr;
    const __m128 M = load3f((const float*)(node + 0x10));
    const __m128 S = _mm_div_ps(_mm_sub_ps(load3f((const float*)(node + 0x1C)), M), _mm_set1_ps(k65535));   // lane-wise = subss/divss
    alignas(16) float s[4], m[4];
    _mm_store_ps(s, S); _mm_store_ps(m, M);
    const uint16_t* src = (const uint16_t*)(node + 0x30 + 12 * (size_t)nraw);
    float* dst = buf + 3 * (size_t)nraw;
    const __m128 S0 = _mm_setr_ps(s[0], s[1], s[2], s[0]), S1 = _mm_setr_ps(s[1], s[2], s[0], s[1]), S2 = _mm_setr_ps(s[2], s[0], s[1], s[2]);
    const __m128 M0 = _mm_setr_ps(m[0], m[1], m[2], m[0]), M1 = _mm_setr_ps(m[1], m[2], m[0], m[1]), M2 = _mm_setr_ps(m[2], m[0], m[1], m[2]);
    int i = 0;
    for (; i + 4 <= ncomp; i += 4) {
        const __m128i a = _mm_loadu_si128((const __m128i*)(src + 3 * i));        // 8 x u16
        const __m128i b = _mm_loadl_epi64((const __m128i*)(src + 3 * i + 8));     // 4 x u16
        const __m128 v0 = _mm_cvtepi32_ps(_mm_cvtepu16_epi32(a));
        const __m128 v1 = _mm_cvtepi32_ps(_mm_cvtepu16_epi32(_mm_srli_si128(a, 8)));
        const __m128 v2 = _mm_cvtepi32_ps(_mm_cvtepu16_epi32(b));
        // add: the product is the first operand, as in the original's addss (NaN min AND NaN max of one axis with
        // different payloads); mul: float(u16) is never NaN, so its order cannot matter
        _mm_storeu_ps(dst + 3 * i, add_o(_mm_mul_ps(v0, S0), M0));
        _mm_storeu_ps(dst + 3 * i + 4, add_o(_mm_mul_ps(v1, S1), M1));
        _mm_storeu_ps(dst + 3 * i + 8, add_o(_mm_mul_ps(v2, S2), M2));
    }
    for (; i < ncomp; ++i)
        for (int q = 0; q < 3; ++q) {
            const __m128 u = _mm_cvtepi32_ps(_mm_cvtsi32_si128(src[3 * i + q]));
            _mm_store_ss(dst + 3 * i + q, add_o_ss(_mm_mul_ss(u, _mm_set_ss(s[q])), _mm_set_ss(m[q])));
        }
}

// ---------------------------------------------------------------------------------------------
// unpackQuaternion32 (0x141FF5840) batch for its B-spline caller 0x141FE4760 (IDA Q3: degree 1..3 -> 2..4 keys,
// 16-byte aligned stack output). q32_pair runs the original's own instruction sequence lane for lane in 256-bit
// registers (quaternion A in the low 128 bits, B in the high 128 bits; every shuffle/unpack stays inside its 128-bit
// lane, rcpps/rsqrtps/sqrtps keep their VEX forms), reading the original's constants from the image.
// q32_probe: all 2^32 inputs bit-exact (default MXCSR and FTZ|DAZ).
// ---------------------------------------------------------------------------------------------
struct Q32K {
    float c1023, c511;
    const void *i1, *one, *big, *halfpi, *sgn, *fourpi, *k_a40, *dp1, *dp2, *dp3, *c0, *c1, *c2, *s0, *s1, *s2, *half, *sel, *tbl;
};
// ref = the rvas of the 21 constants, decoded by the resolver (aob.h) from unpackQuaternion32's own operands, in
// aob::kQ32KFieldName order. No build-specific offset lives here.
static inline void q32k_init(Q32K& K, const uint8_t* base, const uint32_t ref[21])
{
    memcpy(&K.c1023, base + ref[0], 4); memcpy(&K.c511, base + ref[1], 4);
    K.i1 = base + ref[2]; K.one = base + ref[3]; K.big = base + ref[4]; K.halfpi = base + ref[5];
    K.sgn = base + ref[6]; K.fourpi = base + ref[7]; K.k_a40 = base + ref[8];
    K.dp1 = base + ref[9]; K.dp2 = base + ref[10]; K.dp3 = base + ref[11];
    K.c0 = base + ref[12]; K.c1 = base + ref[13]; K.c2 = base + ref[14];
    K.s0 = base + ref[15]; K.s1 = base + ref[16]; K.s2 = base + ref[17];
    K.half = base + ref[18]; K.sel = base + ref[19]; K.tbl = base + ref[20];
}
#define KQ_B256(p) _mm256_broadcast_ps((const __m128*)(p))
#define KQ_B256I(p) _mm256_castps_si256(_mm256_broadcast_ps((const __m128*)(p)))
KERN_TARGET("avx2")
static inline __m256 q32_pair(const Q32K& K, uint32_t v0, uint32_t v1)
{
    const __m256i V = _mm256_setr_epi32((int)v0, (int)v0, (int)v0, (int)v0, (int)v1, (int)v1, (int)v1, (int)v1);
    const __m256 zero = _mm256_setzero_ps();
    const __m256i k = _mm256_and_si256(V, _mm256_set1_epi32(0x3FFFF));                       // ecx = v & 0x3ffff
    const __m256i e = _mm256_and_si256(_mm256_srli_epi32(V, 18), _mm256_set1_epi32(0x3FF));  // eax = (v >> 18) & 0x3ff
    const __m256 c1023 = _mm256_set1_ps(K.c1023);
    const __m256i x10a = KQ_B256I(K.i1);
    const __m256i x6 = _mm256_add_epi32(x10a, x10a);                                         // paddd xmm6, xmm10
    const __m256 x12 = KQ_B256(K.one);
    __m256 x0 = _mm256_mul_ps(_mm256_cvtepi32_ps(e), c1023);                                  // cvtsi2ss+shufps, mulps xmm0, xmm2
    __m256 x2 = KQ_B256(K.big);
    x0 = _mm256_mul_ps(x0, x0);
    __m256 x14 = _mm256_sub_ps(x12, x0);                                                     // v8 = 1 - t*t
    x0 = _mm256_cvtepi32_ps(k);                                                              // float(k)
    __m256 x1 = x0;
    x0 = _mm256_sqrt_ps(x0);
    x1 = _mm256_cmp_ps(x1, zero, _CMP_LE_OS);                                                // cmpleps xmm1, xmm13
    x1 = _mm256_andnot_ps(x1, x0);
    const __m256i iv = _mm256_cvttps_epi32(x1);                                              // i = trunc(sqrt k)
    __m256 x11 = _mm256_set1_ps(K.c511);
    __m256 x3 = _mm256_cvtepi32_ps(iv);                                                      // float(i)
    const __m256i kk = _mm256_sub_epi32(k, _mm256_mullo_epi32(iv, iv));                      // ecx = k - i*i
    x11 = _mm256_mul_ps(x11, x3);
    x3 = _mm256_add_ps(x3, x3);                                                              // 2i
    x11 = _mm256_mul_ps(x11, KQ_B256(K.halfpi));
    x0 = _mm256_castsi256_ps(_mm256_slli_epi32(_mm256_srli_epi32(_mm256_castps_si256(x3), 31), 31));
    x1 = x3;
    x2 = _mm256_xor_ps(x2, x0);
    x1 = _mm256_cmp_ps(x1, zero, _CMP_EQ_OQ);                                                // cmpeqps
    x2 = _mm256_and_ps(x2, x1);
    x11 = _mm256_unpacklo_ps(x11, x11);
    x0 = _mm256_rcp_ps(x3);
    x3 = KQ_B256(K.sgn);
    x1 = _mm256_andnot_ps(x1, x0);
    x2 = _mm256_or_ps(x2, x1);                                                               // inv(2i)
    x1 = _mm256_cmp_ps(x2, zero, _CMP_EQ_OQ);
    x0 = _mm256_mul_ps(_mm256_cvtepi32_ps(kk), x2);
    __m256i x2i = _mm256_add_epi32(x6, x6);                                                  // movdqa xmm2, xmm6; paddd
    x0 = _mm256_mul_ps(x0, KQ_B256(K.halfpi));
    x1 = _mm256_andnot_ps(x1, x0);
    x1 = _mm256_unpacklo_ps(x1, x1);
    x11 = _mm256_castpd_ps(_mm256_unpacklo_pd(_mm256_castps_pd(x11), _mm256_castps_pd(x1)));  // movlhps xmm11, xmm1
    x3 = _mm256_andnot_ps(x3, x11);                                                          // |angles|
    x0 = _mm256_mul_ps(x3, KQ_B256(K.fourpi));
    __m256 x4 = KQ_B256(K.k_a40);
    x11 = _mm256_and_ps(x11, KQ_B256(K.sgn));
    __m256i x1i = _mm256_cvttps_epi32(x0);
    x1i = _mm256_add_epi32(x1i, x10a);
    __m256i x10 = _mm256_andnot_si256(x10a, x1i);                                            // pandn xmm10, xmm1
    x1 = _mm256_cvtepi32_ps(x10);
    __m256i x7 = x10, x8 = x10;
    x8 = _mm256_and_si256(x8, x2i);
    __m256 x5 = _mm256_mul_ps(x1, KQ_B256(K.dp1));
    x0 = _mm256_mul_ps(x1, KQ_B256(K.dp2));
    x10 = _mm256_and_si256(x10, x6);
    x1 = _mm256_mul_ps(x1, KQ_B256(K.dp3));
    x7 = _mm256_sub_epi32(x7, x6);
    x5 = _mm256_add_ps(x5, x3);
    x8 = _mm256_slli_epi32(x8, 29);
    x7 = _mm256_andnot_si256(x7, x2i);
    x11 = _mm256_xor_ps(x11, _mm256_castsi256_ps(x8));
    x7 = _mm256_slli_epi32(x7, 29);
    x5 = _mm256_add_ps(x5, x0);
    x5 = _mm256_add_ps(x5, x1);
    x1 = _mm256_mul_ps(x5, x5);
    x3 = x1; x2 = x1;
    x3 = _mm256_mul_ps(x3, KQ_B256(K.c0));
    x0 = x1;
    x2 = _mm256_mul_ps(x2, KQ_B256(K.s0));
    x0 = _mm256_mul_ps(x0, KQ_B256(K.half));
    x3 = _mm256_add_ps(x3, KQ_B256(K.c1));
    x2 = _mm256_add_ps(x2, KQ_B256(K.s1));
    x3 = _mm256_mul_ps(x3, x1);
    x2 = _mm256_mul_ps(x2, x1);
    x3 = _mm256_add_ps(x3, KQ_B256(K.c2));
    x2 = _mm256_add_ps(x2, KQ_B256(K.s2));
    x3 = _mm256_mul_ps(x3, x1);
    x2 = _mm256_mul_ps(x2, x1);
    x3 = _mm256_mul_ps(x3, x1);
    x2 = _mm256_mul_ps(x2, x5);
    x3 = _mm256_sub_ps(x3, x0);
    __m256 x10f = _mm256_castsi256_ps(_mm256_cmpeq_epi32(x10, _mm256_setzero_si256()));     // pcmpeqd xmm10, 0
    x2 = _mm256_add_ps(x2, x5);
    x0 = x10f;
    x3 = _mm256_add_ps(x3, x4);
    x0 = _mm256_and_ps(x0, x2);
    x2 = _mm256_sub_ps(x2, x0);
    x10f = _mm256_andnot_ps(x10f, x3);
    x3 = _mm256_sub_ps(x3, x10f);
    x10f = _mm256_add_ps(x10f, x0);
    x0 = _mm256_mul_ps(x14, x14);
    x2 = _mm256_add_ps(x2, x3);
    x3 = KQ_B256(K.sel);
    x10f = _mm256_min_ps(x10f, x4);
    x2 = _mm256_min_ps(x2, x4);
    x10f = _mm256_xor_ps(x10f, x11);
    x10f = _mm256_and_ps(x10f, KQ_B256(K.sel));
    x2 = _mm256_xor_ps(x2, _mm256_castsi256_ps(x7));
    x3 = _mm256_andnot_ps(x3, x2);
    x2 = x12;
    x3 = _mm256_or_ps(x3, x10f);
    x2 = _mm256_sub_ps(x2, x0);                                                              // 1 - v8^2
    x1 = _mm256_shuffle_ps(x3, x3, 0x00);
    x4 = _mm256_shuffle_ps(x3, x3, 0xFF);
    x0 = _mm256_shuffle_ps(x3, x3, 0xAA);
    x4 = _mm256_mul_ps(x4, x1);
    x0 = _mm256_mul_ps(x0, x1);
    x1 = x2;
    x3 = _mm256_shuffle_ps(x3, x3, 0x55);
    x3 = _mm256_unpacklo_ps(x3, x12);
    x1 = _mm256_cmp_ps(x1, zero, _CMP_LE_OS);
    x4 = _mm256_unpacklo_ps(x4, x0);
    x4 = _mm256_castpd_ps(_mm256_unpacklo_pd(_mm256_castps_pd(x4), _mm256_castps_pd(x3)));  // movlhps xmm4, xmm3
    x0 = _mm256_rsqrt_ps(x2);
    x0 = _mm256_mul_ps(x0, x2);
    x1 = _mm256_andnot_ps(x1, x0);
    x4 = _mm256_mul_ps(x4, x1);
    const __m128 t0 = _mm_load_ps((const float*)((const uint8_t*)K.tbl + 16 * (v0 >> 28)));
    const __m128 t1 = _mm_load_ps((const float*)((const uint8_t*)K.tbl + 16 * (v1 >> 28)));
    x1 = _mm256_castsi256_ps(_mm256_slli_epi32(_mm256_srli_epi32(_mm256_castps_si256(_mm256_set_m128(t1, t0)), 31), 31));
    x0 = _mm256_unpackhi_ps(x4, x14);
    x4 = _mm256_shuffle_ps(x4, x0, 0xC4);
    return _mm256_xor_ps(x4, x1);
}
#undef KQ_B256
#undef KQ_B256I
// n packed quaternions at src (4-byte stride, any alignment) -> dst[0..n) (16-byte aligned, movaps like the original).
KERN_TARGET("avx2")
static inline void q32_batch(const Q32K& K, const uint8_t* src, __m128* dst, uint32_t n)
{
    uint32_t i = 0;
    for (; i + 2 <= n; i += 2) {
        uint32_t a, b; memcpy(&a, src + 4 * (size_t)i, 4); memcpy(&b, src + 4 * (size_t)i + 4, 4);
        const __m256 r = q32_pair(K, a, b);
        _mm_store_ps((float*)&dst[i], _mm256_castps256_ps128(r));
        _mm_store_ps((float*)&dst[i + 1], _mm256_extractf128_ps(r, 1));
    }
    if (i < n) {
        uint32_t a; memcpy(&a, src + 4 * (size_t)i, 4);
        _mm_store_ps((float*)&dst[i], _mm256_castps256_ps128(q32_pair(K, a, a)));
    }
    _mm256_zeroupper();
}

// ---------------------------------------------------------------------------------------------
// CullingManager occlusion matrices: PrepareOcclusion (0x14025BA30) writes mgr+0x25B0..0x263F (9 x float4) at
// 0x14025BC24..0x14025BCA3; SoftwareOcclusionInner (0x140258BF0) reads only those 144 bytes of mgr. A 64-byte aligned
// copy taken right after PrepareOcclusion returns lets the kernel read lines no other thread writes (+0x2630 shares a
// line with a lock-xadd counter when mgr & 63 is 16/32/48). IDA Q2: the occlusion jobs of a frame finish before the next
// PrepareOcclusion; the copy is double-buffered anyway and the kernel reads it only when the job's mgr is its owner.
// ---------------------------------------------------------------------------------------------
static const size_t kOcclSnapOff = 0x25B0, kOcclSnapLen = 144;

// ---------------------------------------------------------------------------------------------
// Culling::FrustumBatch: bit-exact AVX2 8-plane frustum batch test (0.1% diff-free vs SSE).
// Evaluates (cx*nx + d) + cy*ny + cz*nz in the exact SSE lane order (no FMA) for all 8 planes
// packed into one YMM [hi(4..7) | lo(0..3)]. Preserves SSE _CMP_LT_OS (0x01) NaN semantics.
// ---------------------------------------------------------------------------------------------
KERN_TARGET("avx2")
uint32_t frustum_cull_avx2(void* /*self*/, uint8_t* outFlags, uint8_t* outIndices,
                           const float* planes, uint32_t count, const float* sphere)
{
    if (!count) return 0;
    const __m256 vs  = _mm256_broadcast_ps((const __m128*)sphere);
    const __m256 vcx = _mm256_shuffle_ps(vs, vs, 0x00);
    const __m256 vcy = _mm256_shuffle_ps(vs, vs, 0x55);
    const __m256 vcz = _mm256_shuffle_ps(vs, vs, 0xAA);
    const __m256 vr  = _mm256_shuffle_ps(vs, vs, 0xFF);
    const __m256 vnr = _mm256_sub_ps(_mm256_setzero_ps(), vr);

    uint32_t outCount = 0;
    const float* p = planes;
    for (uint32_t i = 0; i < count; ++i, p += 32) {
        const __m256 nx = _mm256_set_m128(_mm_loadu_ps(p + 16), _mm_loadu_ps(p + 0));
        const __m256 d  = _mm256_set_m128(_mm_loadu_ps(p + 20), _mm_loadu_ps(p + 4));
        const __m256 ny = _mm256_set_m128(_mm_loadu_ps(p + 24), _mm_loadu_ps(p + 8));
        const __m256 nz = _mm256_set_m128(_mm_loadu_ps(p + 28), _mm_loadu_ps(p + 12));

        __m256 dist = _mm256_add_ps(_mm256_mul_ps(vcx, nx), d);
        dist = _mm256_add_ps(dist, _mm256_mul_ps(vcy, ny));
        dist = _mm256_add_ps(dist, _mm256_mul_ps(vcz, nz));

        const int outMask = _mm256_movemask_ps(_mm256_cmp_ps(vr, dist, _CMP_LT_OS));
        if (outMask == 0) {
            const int inMask = _mm256_movemask_ps(_mm256_cmp_ps(dist, vnr, _CMP_LT_OS));
            outFlags[outCount]   = (inMask == 0xFF) ? 3 : 1;
            outIndices[outCount] = (uint8_t)i;
            ++outCount;
        }
    }
    return outCount;
}

// ---------------------------------------------------------------------------------------------
// Culling::FrustumSphereSingle (0x140257CE0 / Retail 0x14024F330): single 8-plane sphere test.
// ---------------------------------------------------------------------------------------------
KERN_TARGET("avx2")
uint32_t frustum_sphere_avx2(void* /*self*/, const float* planes, const float* sphere)
{
    const __m256 vs  = _mm256_broadcast_ps((const __m128*)sphere);
    const __m256 vcx = _mm256_shuffle_ps(vs, vs, 0x00);
    const __m256 vcy = _mm256_shuffle_ps(vs, vs, 0x55);
    const __m256 vcz = _mm256_shuffle_ps(vs, vs, 0xAA);
    const __m256 vr  = _mm256_shuffle_ps(vs, vs, 0xFF);
    const __m256 nx  = _mm256_set_m128(_mm_loadu_ps(planes + 16), _mm_loadu_ps(planes + 0));
    const __m256 d   = _mm256_set_m128(_mm_loadu_ps(planes + 20), _mm_loadu_ps(planes + 4));
    const __m256 ny  = _mm256_set_m128(_mm_loadu_ps(planes + 24), _mm_loadu_ps(planes + 8));
    const __m256 nz  = _mm256_set_m128(_mm_loadu_ps(planes + 28), _mm_loadu_ps(planes + 12));

    __m256 dist = _mm256_add_ps(_mm256_mul_ps(vcx, nx), d);
    dist = _mm256_add_ps(dist, _mm256_mul_ps(vcy, ny));
    dist = _mm256_add_ps(dist, _mm256_mul_ps(vcz, nz));

    if (_mm256_movemask_ps(_mm256_cmp_ps(vr, dist, _CMP_LT_OS)) != 0) return 0u;
    const __m256 vnr = _mm256_sub_ps(_mm256_setzero_ps(), vr);
    return (_mm256_movemask_ps(_mm256_cmp_ps(dist, vnr, _CMP_LT_OS)) == 0xFF) ? 3u : 1u;
}

// ---------------------------------------------------------------------------------------------
// Culling::FrustumAABBSingle (0x140257EB0 / Retail 0x14024F500): single 8-plane AABB test.
// Exact evaluation order: dist = ((cx*nx + d) + cy*ny) + cz*nz, rad = (|ny|*ey + |nx|*ex) + |nz|*ez.
// ---------------------------------------------------------------------------------------------
KERN_TARGET("avx2")
uint32_t frustum_aabb_avx2(void* /*self*/, const float* planes, const float* center, const float* extent)
{
    const __m256 vc  = _mm256_broadcast_ps((const __m128*)center);
    const __m256 ve  = _mm256_broadcast_ps((const __m128*)extent);
    const __m256 vcx = _mm256_shuffle_ps(vc, vc, 0x00);
    const __m256 vcy = _mm256_shuffle_ps(vc, vc, 0x55);
    const __m256 vcz = _mm256_shuffle_ps(vc, vc, 0xAA);
    const __m256 vex = _mm256_shuffle_ps(ve, ve, 0x00);
    const __m256 vey = _mm256_shuffle_ps(ve, ve, 0x55);
    const __m256 vez = _mm256_shuffle_ps(ve, ve, 0xAA);

    const __m256 nx  = _mm256_set_m128(_mm_loadu_ps(planes + 16), _mm_loadu_ps(planes + 0));
    const __m256 d   = _mm256_set_m128(_mm_loadu_ps(planes + 20), _mm_loadu_ps(planes + 4));
    const __m256 ny  = _mm256_set_m128(_mm_loadu_ps(planes + 24), _mm_loadu_ps(planes + 8));
    const __m256 nz  = _mm256_set_m128(_mm_loadu_ps(planes + 28), _mm_loadu_ps(planes + 12));

    __m256 dist = _mm256_add_ps(_mm256_mul_ps(vcx, nx), d);
    dist = _mm256_add_ps(dist, _mm256_mul_ps(vcy, ny));
    dist = _mm256_add_ps(dist, _mm256_mul_ps(vcz, nz));

    const __m256 absMask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));
    const __m256 anx = _mm256_and_ps(nx, absMask);
    const __m256 any = _mm256_and_ps(ny, absMask);
    const __m256 anz = _mm256_and_ps(nz, absMask);
    __m256 rad = _mm256_add_ps(_mm256_mul_ps(any, vey), _mm256_mul_ps(anx, vex));
    rad = _mm256_add_ps(rad, _mm256_mul_ps(anz, vez));

    if (_mm256_movemask_ps(_mm256_cmp_ps(rad, dist, _CMP_LT_OS)) != 0) return 0u;
    const __m256 nrad = _mm256_sub_ps(_mm256_setzero_ps(), rad);
    return (_mm256_movemask_ps(_mm256_cmp_ps(dist, nrad, _CMP_LT_OS)) == 0xFF) ? 3u : 1u;
}

// ---------------------------------------------------------------------------------------------
// Culling::FrustumCullChunk (0x140256C20 / Retail 0x14024E290):
// Bit-exact AVX2 sphere + AABB 8-plane culling over a chunk of up to 60 objects against up to 64 frustums.
// C-C5: Fused single-pass loop reuses nx/ny/nz/d/dist already live in YMM registers when sphere straddles.
// If frustumCount > 64, caller falls back to original.
// ---------------------------------------------------------------------------------------------
KERN_TARGET("avx2")
static inline const float* frustum_cull_chunk_avx2(void* a1, const float* planes, const uint8_t* a3, const uint8_t* a4,
                                                   uint32_t frustumCount, const uint8_t* chunk)
{
    uint32_t objCount = 0;
    memcpy(&objCount, chunk + 2040, 2);
    if (!objCount || !frustumCount || objCount > 60 || frustumCount > 64) return planes;
    uint8_t* visBase = nullptr;
    memcpy(&visBase, (const uint8_t*)a1 + 32, 8);
    const __m256 zero = _mm256_setzero_ps();
    const __m256 absMask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7FFFFFFF));

    for (uint32_t v9 = 0; v9 < objCount; ++v9) {
        const float* sph = (const float*)(chunk + 16ULL * v9);
        const __m256 vs  = _mm256_broadcast_ps((const __m128*)sph);
        const __m256 vcx = _mm256_shuffle_ps(vs, vs, 0x00);
        const __m256 vcy = _mm256_shuffle_ps(vs, vs, 0x55);
        const __m256 vcz = _mm256_shuffle_ps(vs, vs, 0xAA);
        const __m256 vr  = _mm256_shuffle_ps(vs, vs, 0xFF);
        const __m256 vnr = _mm256_sub_ps(zero, vr);

        bool slotLoaded = false;
        bool extLoaded = false;
        uint32_t baseSlot = 0;
        __m256 vex = zero, vey = zero, vez = zero;

        const float* p = planes;
        for (uint32_t f = 0; f < frustumCount; ++f, p += 32) {
            const __m256 nx = _mm256_set_m128(_mm_loadu_ps(p + 16), _mm_loadu_ps(p + 0));
            const __m256 d  = _mm256_set_m128(_mm_loadu_ps(p + 20), _mm_loadu_ps(p + 4));
            const __m256 ny = _mm256_set_m128(_mm_loadu_ps(p + 24), _mm_loadu_ps(p + 8));
            const __m256 nz = _mm256_set_m128(_mm_loadu_ps(p + 28), _mm_loadu_ps(p + 12));
            __m256 dist = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(vcx, nx), d), _mm256_mul_ps(vcy, ny));
            dist = _mm256_add_ps(dist, _mm256_mul_ps(vcz, nz));
            if (_mm256_movemask_ps(_mm256_cmp_ps(vr, dist, _CMP_LT_OS)) != 0) continue;

            if (!slotLoaded) {
                uint16_t slotRaw = 0;
                memcpy(&slotRaw, chunk + 2ULL * v9 + 1920, 2);
                baseSlot = 4u * slotRaw;
                slotLoaded = true;
            }
            if (_mm256_movemask_ps(_mm256_cmp_ps(dist, vnr, _CMP_LT_OS)) == 0xFF) {
                uint32_t* dst = (uint32_t*)(visBase + 4ULL * (baseSlot + a3[f]));
                *dst |= 3u << a4[f];
                continue;
            }
            if (!extLoaded) {
                const float* ext = (const float*)(chunk + 16ULL * (v9 + 60));
                const __m256 ve  = _mm256_broadcast_ps((const __m128*)ext);
                vex = _mm256_shuffle_ps(ve, ve, 0x00);
                vey = _mm256_shuffle_ps(ve, ve, 0x55);
                vez = _mm256_shuffle_ps(ve, ve, 0xAA);
                extLoaded = true;
            }
            const __m256 anx = _mm256_and_ps(nx, absMask);
            const __m256 any = _mm256_and_ps(ny, absMask);
            const __m256 anz = _mm256_and_ps(nz, absMask);
            __m256 rad = _mm256_add_ps(_mm256_mul_ps(any, vey), _mm256_mul_ps(anx, vex));
            rad = _mm256_add_ps(rad, _mm256_mul_ps(anz, vez));
            if (_mm256_movemask_ps(_mm256_cmp_ps(rad, dist, _CMP_LT_OS)) == 0) {
                const uint32_t code = (_mm256_movemask_ps(_mm256_cmp_ps(dist, _mm256_sub_ps(zero, rad), _CMP_LT_OS)) == 0xFF) ? 3u : 1u;
                uint32_t* dst = (uint32_t*)(visBase + 4ULL * (baseSlot + a3[f]));
                *dst |= code << a4[f];
            }
        }
    }
    _mm256_zeroupper();
    return planes;
}

// ---------------------------------------------------------------------------------------------
// CullingManager TrimClear + BucketScan (bench_sub_140253BD0 tail + bench_sub_140254B70 loop):
// 1) cull_trim_clear_avx2: instead of memset-zeroing all 40960 x 16B = 640 KB of vis buffer every
//    frame, clears only slots set in (cur_mask | prev_mask) with AVX2 8-dword testz zero-skip.
// 2) cull_bucket_scan_avx2: replaces the 1280 x 32-unrolled scalar bit-test loop with AVX2
//    8-dword zero-skip + _tzcnt_u32 active-bit extraction, returning packed (c6 | c7<<16 | c8<<32).
// ---------------------------------------------------------------------------------------------
struct CullTrimShadow {
    std::atomic_flag lock = ATOMIC_FLAG_INIT;
    std::atomic<uint64_t> epoch{0};
    const void* lastMgr = nullptr;
    const void* lastBuf = nullptr;
    alignas(32) uint32_t prevMask[1280] = {};
};
static inline CullTrimShadow& cull_trim_state() { static CullTrimShadow s; return s; }
static inline void cull_trim_reset_shadow()
{
    CullTrimShadow& s = cull_trim_state();
    while (s.lock.test_and_set(std::memory_order_acquire)) {}
    s.epoch.fetch_add(1, std::memory_order_release);
    s.lastMgr = nullptr;
    s.lastBuf = nullptr;
    memset(s.prevMask, 0, sizeof(s.prevMask));
    s.lock.clear(std::memory_order_release);
}
KERN_TARGET("avx2")
static inline void cull_trim_clear_avx2(void* mgr)
{
    uint8_t* buf = nullptr;
    const uint32_t* cur = nullptr;
    if (mgr) {
        memcpy(&buf, (const uint8_t*)mgr + 0x20, 8);
        memcpy(&cur, (const uint8_t*)mgr + 0x18, 8);
    }
    if (!buf) return;
    CullTrimShadow& s = cull_trim_state();
    const uint64_t ep = s.epoch.load(std::memory_order_acquire);
    while (s.lock.test_and_set(std::memory_order_acquire)) {}
    if (s.epoch.load(std::memory_order_acquire) != ep) {
        memset(buf, 0, 40960ULL * 16ULL);
        s.lock.clear(std::memory_order_release);
        return;
    }
    if (!cur || s.lastMgr != mgr || s.lastBuf != buf) {
        memset(buf, 0, 40960ULL * 16ULL);
        if (cur) memcpy(s.prevMask, cur, sizeof(s.prevMask));
        else memset(s.prevMask, 0, sizeof(s.prevMask));
        s.lastMgr = mgr;
        s.lastBuf = buf;
        s.lock.clear(std::memory_order_release);
        return;
    }
    const __m128i z128 = _mm_setzero_si128();
    for (uint32_t i = 0; i < 1280; i += 8) {
        const __m256i vc = _mm256_loadu_si256((const __m256i*)(cur + i));
        const __m256i vp = _mm256_load_si256((const __m256i*)(s.prevMask + i));
        const __m256i vu = _mm256_or_si256(vc, vp);
        _mm256_store_si256((__m256i*)(s.prevMask + i), vc);
        if (_mm256_testz_si256(vu, vu)) continue;
        alignas(32) uint32_t uw[8];
        _mm256_store_si256((__m256i*)uw, vu);
        for (uint32_t k = 0; k < 8; ++k) {
            uint32_t w = uw[k];
            const uint32_t base = (i + k) << 5;
            while (w) {
                const uint32_t b = _tzcnt_u32(w);
                w &= w - 1;
                _mm_storeu_si128((__m128i*)(buf + ((size_t)(base + b) << 4)), z128);
            }
        }
    }
    s.lock.clear(std::memory_order_release);
    _mm256_zeroupper();
}
KERN_TARGET("avx2")
static inline uint64_t cull_bucket_scan_avx2(const void* mgr, uint32_t viewIdx,
                                             uint16_t* v104, uint16_t* v105, uint16_t* v106, int skipType3)
{
    const uint8_t* meta = nullptr;
    const uint32_t* mask = nullptr;
    const uint32_t* vis = nullptr;
    memcpy(&meta, (const uint8_t*)mgr + 0x10, 8);
    memcpy(&mask, (const uint8_t*)mgr + 0x18, 8);
    memcpy(&vis,  (const uint8_t*)mgr + 0x20, 8);
    uint16_t c6 = 0, c7 = 0, c8 = 0;
    for (uint32_t i = 0; i < 1280; i += 8) {
        const __m256i v = _mm256_loadu_si256((const __m256i*)(mask + i));
        if (_mm256_testz_si256(v, v)) continue;
        for (uint32_t k = 0; k < 8; ++k) {
            uint32_t w = mask[i + k];
            const uint32_t base = (i + k) << 5;
            while (w) {
                const uint32_t b = _tzcnt_u32(w);
                w &= w - 1;
                const uint32_t slot = base + b;
                if (vis[viewIdx + (slot << 2)] != 0) {
                    const uint8_t t = meta[(slot << 4) + 2];
                    if (t == 2) v104[c7++] = (uint16_t)slot;
                    else if (t == 1) v106[c8++] = (uint16_t)slot;
                    else if (!skipType3 || t != 3) v105[c6++] = (uint16_t)slot;
                }
            }
        }
    }
    _mm256_zeroupper();
    return (uint64_t)c6 | ((uint64_t)c7 << 16) | ((uint64_t)c8 << 32);
}

// ---------------------------------------------------------------------------------------------
// hkQsTransformf::get4x4ColumnMajor (0x142004930 / Retail 0x141F50F50):
// Bit-exact single-block XMM implementation (zero inner calls, zero stack spills).
// Preserves exact IEEE-754 operations & parenthesization of sub_142004460 + sub_14201D290 + sub_14201EC10,
// including 0.0f*rot terms (identical NaN/Inf/-0.0 output).
// ---------------------------------------------------------------------------------------------
#define KERN_QS_TO_MAT4_BODY(ADD, MUL)                                                                                          \
    const __m128 oneZero = _mm_set_ps(0.0f, 0.0f, 0.0f, 1.0f);                                                                  \
    const __m128 neg0 = _mm_castsi128_ps(_mm_set_epi32(int(0x80000000), int(0x80000000), int(0x80000000), 0));                  \
    const __m128 neg1 = _mm_castsi128_ps(_mm_set_epi32(int(0x80000000), int(0x80000000), 0, int(0x80000000)));                  \
    const __m128 v3 = ADD(a1, a1);                                                                                              \
    const __m128 v4_s = _mm_mul_ss(a1, v3);                                                                                     \
    const __m128 v5 = MUL(_mm_shuffle_ps(v3, v3, 165), _mm_shuffle_ps(a1, a1, 65));                                             \
    const __m128 diag2 = _mm_sub_ss(_mm_sub_ss(oneZero, v4_s), v5);                                                             \
    const __m128 v6 = _mm_move_ss(oneZero, diag2);                                                                              \
    __m128 v7 = _mm_xor_ps(neg0, v5);                                                                                           \
    __m128 v8 = _mm_xor_ps(MUL(_mm_shuffle_ps(a1, a1, 254), _mm_shuffle_ps(v3, v3, 26)), neg1);                                 \
    v8 = _mm_move_ss(v8, _mm_add_ss(v8, oneZero));                                                                              \
    const __m128 r0 = _mm_sub_ps(v8, v7);                                                                                       \
    v7 = _mm_move_ss(v7, v4_s);                                                                                                 \
    const __m128 r1_sub = _mm_sub_ps(_mm_xor_ps(neg0, v8), v7);                                                                 \
    const __m128 r1 = _mm_shuffle_ps(r1_sub, r1_sub, 177);                                                                      \
    const __m128 hi = _mm_movehl_ps(r1, r1);                                                                                    \
    const __m128 r0_mod = _mm_castpd_ps(_mm_move_sd(_mm_castps_pd(r0), _mm_castps_pd(hi)));                                     \
    const __m128 r2 = _mm_shuffle_ps(r0_mod, v6, 141);                                                                          \
    const __m128 kM0 = _mm_set_ps(0.0f, 0.0f, 0.0f, 1.0f);                                                                      \
    const __m128 kM1 = _mm_set_ps(0.0f, 0.0f, 1.0f, 0.0f);                                                                      \
    const __m128 kM2 = _mm_set_ps(0.0f, 1.0f, 0.0f, 0.0f);                                                                      \
    const __m128 s0 = MUL(a2, kM0);                                                                                             \
    const __m128 s1 = MUL(a2, kM1);                                                                                             \
    const __m128 s2 = MUL(a2, kM2);                                                                                             \
    const __m128 m0 = ADD(ADD(MUL(_mm_shuffle_ps(s0, s0, 0x55), r1), MUL(_mm_shuffle_ps(s0, s0, 0x00), r0)), MUL(_mm_shuffle_ps(s0, s0, 0xAA), r2)); \
    const __m128 m1 = ADD(ADD(MUL(_mm_shuffle_ps(s1, s1, 0x55), r1), MUL(_mm_shuffle_ps(s1, s1, 0x00), r0)), MUL(_mm_shuffle_ps(s1, s1, 0xAA), r2)); \
    const __m128 m2 = ADD(ADD(MUL(_mm_shuffle_ps(s2, s2, 0x55), r1), MUL(_mm_shuffle_ps(s2, s2, 0x00), r0)), MUL(_mm_shuffle_ps(s2, s2, 0xAA), r2)); \
    const __m128i sh0 = _mm_srli_si128(_mm_slli_si128(_mm_castps_si128(m0), 4), 4);                                              \
    const __m128i sh1 = _mm_srli_si128(_mm_slli_si128(_mm_castps_si128(m1), 4), 4);                                              \
    const __m128i sh2 = _mm_srli_si128(_mm_slli_si128(_mm_castps_si128(m2), 4), 4);                                              \
    const __m128 ones = _mm_set1_ps(1.0f);                                                                                      \
    out[0] = _mm_castsi128_ps(sh0);                                                                                             \
    out[1] = _mm_castsi128_ps(sh1);                                                                                             \
    out[2] = _mm_castsi128_ps(sh2);                                                                                             \
    out[3] = _mm_shuffle_ps(a0, _mm_unpackhi_ps(a0, ones), 196);

static inline void qs_to_mat4_regs(__m128 a0, __m128 a1, __m128 a2, __m128 out[4])
{
    KERN_QS_TO_MAT4_BODY(add_o, mul_o)
}
KERN_TARGET("avx")
static inline void qs_to_mat4_regs_vex(__m128 a0, __m128 a1, __m128 a2, __m128 out[4])
{
    KERN_QS_TO_MAT4_BODY(add_o128_vex, mul_o128_vex)
}
#undef KERN_QS_TO_MAT4_BODY
static inline void qs_to_mat4_sse(const float* qs, float* out4x4)
{
    __m128 c[4];
    qs_to_mat4_regs(_mm_loadu_ps(qs), _mm_loadu_ps(qs + 4), _mm_loadu_ps(qs + 8), c);
    _mm_storeu_ps(out4x4 + 0, c[0]);
    _mm_storeu_ps(out4x4 + 4, c[1]);
    _mm_storeu_ps(out4x4 + 8, c[2]);
    _mm_storeu_ps(out4x4 + 12, c[3]);
}

// ---------------------------------------------------------------------------------------------
// C-C4: 2-bone 256-bit AVX2 qs_to_mat4 (two independent 128-bit lanes, bit-exact with qs_to_mat4_regs_vex).
// ---------------------------------------------------------------------------------------------
KERN_TARGET("avx2")
static inline void qs_to_mat4_2x_avx2(__m256 a0, __m256 a1, __m256 a2, __m256 out[4])
{
    const __m256 oneZero = _mm256_set_ps(0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f);
    const __m256 neg0 = _mm256_castsi256_ps(_mm256_set_epi32(
        int(0x80000000), int(0x80000000), int(0x80000000), 0,
        int(0x80000000), int(0x80000000), int(0x80000000), 0));
    const __m256 neg1 = _mm256_castsi256_ps(_mm256_set_epi32(
        int(0x80000000), int(0x80000000), 0, int(0x80000000),
        int(0x80000000), int(0x80000000), 0, int(0x80000000)));
    const __m256 v3 = add_o256(a1, a1);
    const __m256 v4_s = mul_o256(a1, v3); // lane 0 & 4 match _mm_mul_ss(a1, v3)
    const __m256 v5 = mul_o256(_mm256_shuffle_ps(v3, v3, 165), _mm256_shuffle_ps(a1, a1, 65));
    const __m256 diag2 = sub_o256(sub_o256(oneZero, v4_s), v5);
    const __m256 v6 = _mm256_blend_ps(oneZero, diag2, 0x11);
    __m256 v7 = _mm256_xor_ps(neg0, v5);
    __m256 v8 = _mm256_xor_ps(mul_o256(_mm256_shuffle_ps(a1, a1, 254), _mm256_shuffle_ps(v3, v3, 26)), neg1);
    v8 = _mm256_blend_ps(v8, add_o256(v8, oneZero), 0x11);
    const __m256 r0 = sub_o256(v8, v7);
    v7 = _mm256_blend_ps(v7, v4_s, 0x11);
    const __m256 r1_sub = sub_o256(_mm256_xor_ps(neg0, v8), v7);
    const __m256 r1 = _mm256_shuffle_ps(r1_sub, r1_sub, 177);
    const __m256 hi = _mm256_shuffle_ps(r1, r1, 0xEE);
    const __m256 r0_mod = _mm256_blend_ps(r0, hi, 0x33);
    const __m256 r2 = _mm256_shuffle_ps(r0_mod, v6, 141);
    const __m256 kM0 = _mm256_set_ps(0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f);
    const __m256 kM1 = _mm256_set_ps(0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    const __m256 kM2 = _mm256_set_ps(0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
    const __m256 s0 = mul_o256(a2, kM0);
    const __m256 s1 = mul_o256(a2, kM1);
    const __m256 s2 = mul_o256(a2, kM2);
    const __m256 m0 = add_o256(add_o256(mul_o256(_mm256_shuffle_ps(s0, s0, 0x55), r1), mul_o256(_mm256_shuffle_ps(s0, s0, 0x00), r0)), mul_o256(_mm256_shuffle_ps(s0, s0, 0xAA), r2));
    const __m256 m1 = add_o256(add_o256(mul_o256(_mm256_shuffle_ps(s1, s1, 0x55), r1), mul_o256(_mm256_shuffle_ps(s1, s1, 0x00), r0)), mul_o256(_mm256_shuffle_ps(s1, s1, 0xAA), r2));
    const __m256 m2 = add_o256(add_o256(mul_o256(_mm256_shuffle_ps(s2, s2, 0x55), r1), mul_o256(_mm256_shuffle_ps(s2, s2, 0x00), r0)), mul_o256(_mm256_shuffle_ps(s2, s2, 0xAA), r2));
    const __m256 ones = _mm256_set1_ps(1.0f);
    out[0] = _mm256_castsi256_ps(_mm256_srli_si256(_mm256_slli_si256(_mm256_castps_si256(m0), 4), 4));
    out[1] = _mm256_castsi256_ps(_mm256_srli_si256(_mm256_slli_si256(_mm256_castps_si256(m1), 4), 4));
    out[2] = _mm256_castsi256_ps(_mm256_srli_si256(_mm256_slli_si256(_mm256_castps_si256(m2), 4), 4));
    out[3] = _mm256_shuffle_ps(a0, _mm256_unpackhi_ps(a0, ones), 196);
}

// ---------------------------------------------------------------------------------------------
// Batched bone skinning loop (bench_sub_140271440 @ 0x140271753 / Retail 0x140268E30):
// C-C4 v2: 2-bone 256-bit AVX2 fast path (qs_to_mat4_2x_avx2 + YMM world/invBind muls) with
// hoisted world broadcasts, cached (poseIdx, pose, flags, ms), and software prefetch ahead.
// Bit-exact IEEE-754 against original Bench (transpose4x3=0) and Retail (transpose4x3=1).
// ---------------------------------------------------------------------------------------------
struct SkinLoopArgs {
    const uint16_t* boneIdx;
    const uint8_t*  skelObj;
    const float*    invBind;
    float*          dst;
    uint64_t        count;
    const float*    defaultTf;
    const float*    (*calcBoneFn)(uint8_t*, int32_t);
    int32_t         transpose4x3;
    int32_t         pad;
    __m128          worldRows[3];     // v17 (xmm11), v18 (xmm12), v19 (xmm13)
};
KERN_TARGET("avx2")
static inline void skinning_build_loop(const SkinLoopArgs* a)
{
    const __m128 w0 = a->worldRows[0], w1 = a->worldRows[1], w2 = a->worldRows[2];
    const __m128 zero = _mm_setzero_ps();
    const __m128 one0 = _mm_set_ss(1.0f);
    const __m128 ib3  = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);

    const __m256 w0_256 = _mm256_set_m128(w0, w0);
    const __m256 w1_256 = _mm256_set_m128(w1, w1);
    const __m256 w2_256 = _mm256_set_m128(w2, w2);
    const __m256 w0x = _mm256_shuffle_ps(w0_256, w0_256, 0x00), w0y = _mm256_shuffle_ps(w0_256, w0_256, 0x55);
    const __m256 w0z = _mm256_shuffle_ps(w0_256, w0_256, 0xAA), w0w = _mm256_shuffle_ps(w0_256, w0_256, 0xFF);
    const __m256 w1x = _mm256_shuffle_ps(w1_256, w1_256, 0x00), w1y = _mm256_shuffle_ps(w1_256, w1_256, 0x55);
    const __m256 w1z = _mm256_shuffle_ps(w1_256, w1_256, 0xAA), w1w = _mm256_shuffle_ps(w1_256, w1_256, 0xFF);
    const __m256 w2x = _mm256_shuffle_ps(w2_256, w2_256, 0x00), w2y = _mm256_shuffle_ps(w2_256, w2_256, 0x55);
    const __m256 w2z = _mm256_shuffle_ps(w2_256, w2_256, 0xAA), w2w = _mm256_shuffle_ps(w2_256, w2_256, 0xFF);
    const __m256 zero256 = _mm256_setzero_ps();
    const __m256 one0_256 = _mm256_set_ps(0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f);
    const __m256 ib3_256 = _mm256_set_m128(ib3, ib3);

    const uint16_t* bidx = a->boneIdx;
    const uint8_t* skel = a->skelObj;
    const float* inv = a->invBind;
    float* dst = a->dst;
    const uint64_t count = a->count;
    const int transpose4x3 = a->transpose4x3;

    uint32_t cachedPoseIdx = 0xFFFFFFFFu;
    uint8_t* cachedPose = nullptr;
    const uint8_t* cachedFlags = nullptr;
    const uint8_t* cachedMs = nullptr;

    auto ensure_pose = [&](uint32_t poseIdx) {
        if (poseIdx != cachedPoseIdx) {
            cachedPoseIdx = poseIdx;
            memcpy(&cachedPose, skel + 560ULL * poseIdx + 328, 8);
            if (cachedPose) {
                memcpy(&cachedFlags, cachedPose + 40, 8);
                memcpy(&cachedMs, cachedPose + 24, 8);
            } else {
                cachedFlags = nullptr;
                cachedMs = nullptr;
            }
        }
    };

    auto store_1 = [&](float* outDst, __m128 r0, __m128 r1, __m128 r2) {
        if (!transpose4x3) {
            _mm_storeu_ps(outDst + 0, r0);
            _mm_storeu_ps(outDst + 4, r1);
            _mm_storeu_ps(outDst + 8, r2);
        } else {
            __m128 c0 = r0, c1 = r1, c2 = r2, c3 = zero;
            _MM_TRANSPOSE4_PS(c0, c1, c2, c3);
            const __m128 tA = _mm_shuffle_ps(c0, c1, _MM_SHUFFLE(0, 0, 2, 2));
            const __m128 o0 = _mm_shuffle_ps(c0, tA, _MM_SHUFFLE(2, 0, 1, 0));
            const __m128 o1 = _mm_shuffle_ps(c1, c2, _MM_SHUFFLE(1, 0, 2, 1));
            const __m128 tB = _mm_shuffle_ps(c2, c3, _MM_SHUFFLE(0, 0, 2, 2));
            const __m128 o2 = _mm_shuffle_ps(tB, c3, _MM_SHUFFLE(2, 1, 2, 0));
            _mm_storeu_ps(outDst + 0, o0);
            _mm_storeu_ps(outDst + 4, o1);
            _mm_storeu_ps(outDst + 8, o2);
        }
    };

    uint64_t k = 0;
    while (k < count) {
        if (k + 3 < count) {
            _mm_prefetch((const char*)(inv + 36), _MM_HINT_T0);
            if (cachedMs) {
                const uint16_t pk = bidx[4];
                if ((uint32_t)(pk >> 12) == cachedPoseIdx)
                    _mm_prefetch((const char*)(cachedMs + 48ULL * (pk & 0xFFF)), _MM_HINT_T0);
            }
        }
        const uint16_t pA = bidx[0];
        const uint32_t piA = pA >> 12;
        const uint32_t bA = pA & 0xFFF;
        ensure_pose(piA);
        const bool dirtyA = (cachedPose != nullptr) && ((cachedFlags[4ULL * bA] & 2u) != 0u);

        if (k + 1 < count && !dirtyA) {
            const float* tfA = cachedPose ? (const float*)(cachedMs + 48ULL * bA) : a->defaultTf;
            const uint16_t pB = bidx[1];
            const uint32_t piB = pB >> 12;
            const uint32_t bB = pB & 0xFFF;
            ensure_pose(piB);
            const bool dirtyB = (cachedPose != nullptr) && ((cachedFlags[4ULL * bB] & 2u) != 0u);
            if (!dirtyB) {
                const float* tfB = cachedPose ? (const float*)(cachedMs + 48ULL * bB) : a->defaultTf;
                const __m256 a0 = _mm256_set_m128(_mm_loadu_ps(tfB + 0), _mm_loadu_ps(tfA + 0));
                const __m256 a1 = _mm256_set_m128(_mm_loadu_ps(tfB + 4), _mm_loadu_ps(tfA + 4));
                const __m256 a2 = _mm256_set_m128(_mm_loadu_ps(tfB + 8), _mm_loadu_ps(tfA + 8));
                __m256 col[4];
                qs_to_mat4_2x_avx2(a0, a1, a2, col);

                const __m256 t0a = _mm256_blend_ps(_mm256_shuffle_ps(col[0], col[0], 0x1B), zero256, 0x11);
                const __m256 t1a = _mm256_blend_ps(_mm256_shuffle_ps(col[1], col[1], 0x1B), zero256, 0x11);
                const __m256 t2a = _mm256_blend_ps(_mm256_shuffle_ps(col[2], col[2], 0x1B), zero256, 0x11);
                const __m256 t3a = _mm256_blend_ps(_mm256_shuffle_ps(col[3], col[3], 0x1B), one0_256, 0x11);
                const __m256 u0 = _mm256_unpacklo_ps(t0a, t1a);
                const __m256 u1 = _mm256_unpackhi_ps(t0a, t1a);
                const __m256 u2 = _mm256_unpacklo_ps(t2a, t3a);
                const __m256 u3 = _mm256_unpackhi_ps(t2a, t3a);
                const __m256 tr0 = _mm256_shuffle_ps(u0, u2, _MM_SHUFFLE(1, 0, 1, 0));
                const __m256 tr1 = _mm256_shuffle_ps(u0, u2, _MM_SHUFFLE(3, 2, 3, 2));
                const __m256 tr2 = _mm256_shuffle_ps(u1, u3, _MM_SHUFFLE(1, 0, 1, 0));
                const __m256 tr3 = _mm256_shuffle_ps(u1, u3, _MM_SHUFFLE(3, 2, 3, 2));

                const __m256 vr0 = add_o256(
                    add_o256(mul_o256(tr0, w0x), mul_o256(tr1, w0y)),
                    add_o256(mul_o256(tr2, w0z), mul_o256(tr3, w0w)));
                const __m256 vr1 = add_o256(
                    add_o256(mul_o256(tr0, w1x), mul_o256(tr1, w1y)),
                    add_o256(mul_o256(tr2, w1z), mul_o256(tr3, w1w)));
                const __m256 vr2 = add_o256(
                    add_o256(mul_o256(tr0, w2x), mul_o256(tr1, w2y)),
                    add_o256(mul_o256(tr2, w2z), mul_o256(tr3, w2w)));

                const __m256 ib0 = _mm256_set_m128(_mm_loadu_ps(inv + 12), _mm_loadu_ps(inv + 0));
                const __m256 ib1 = _mm256_set_m128(_mm_loadu_ps(inv + 16), _mm_loadu_ps(inv + 4));
                const __m256 ib2 = _mm256_set_m128(_mm_loadu_ps(inv + 20), _mm_loadu_ps(inv + 8));
                const __m256 r0 = add_o256(
                    add_o256(mul_o256(ib0, _mm256_shuffle_ps(vr0, vr0, 0x00)), mul_o256(ib1, _mm256_shuffle_ps(vr0, vr0, 0x55))),
                    add_o256(mul_o256(ib2, _mm256_shuffle_ps(vr0, vr0, 0xAA)), mul_o256(ib3_256, _mm256_shuffle_ps(vr0, vr0, 0xFF))));
                const __m256 r1 = add_o256(
                    add_o256(mul_o256(ib0, _mm256_shuffle_ps(vr1, vr1, 0x00)), mul_o256(ib1, _mm256_shuffle_ps(vr1, vr1, 0x55))),
                    add_o256(mul_o256(ib2, _mm256_shuffle_ps(vr1, vr1, 0xAA)), mul_o256(ib3_256, _mm256_shuffle_ps(vr1, vr1, 0xFF))));
                const __m256 r2 = add_o256(
                    add_o256(mul_o256(ib0, _mm256_shuffle_ps(vr2, vr2, 0x00)), mul_o256(ib1, _mm256_shuffle_ps(vr2, vr2, 0x55))),
                    add_o256(mul_o256(ib2, _mm256_shuffle_ps(vr2, vr2, 0xAA)), mul_o256(ib3_256, _mm256_shuffle_ps(vr2, vr2, 0xFF))));

                store_1(dst + 0,  _mm256_castps256_ps128(r0), _mm256_castps256_ps128(r1), _mm256_castps256_ps128(r2));
                store_1(dst + 12, _mm256_extractf128_ps(r0, 1), _mm256_extractf128_ps(r1, 1), _mm256_extractf128_ps(r2, 1));
                k += 2; bidx += 2; inv += 24; dst += 24;
                continue;
            }
            // Fall through: restore pose A for 1-bone path since ensure_pose switched to B
            ensure_pose(piA);
        }

        const float* tf;
        if (!cachedPose) {
            tf = a->defaultTf;
        } else if (cachedFlags[4ULL * bA] & 2u) {
            tf = a->calcBoneFn(cachedPose, (int32_t)bA);
            cachedPoseIdx = 0xFFFFFFFFu; // calcBoneFn may mutate flags/modelPose
        } else {
            tf = (const float*)(cachedMs + 48ULL * bA);
        }
        __m128 col[4];
        qs_to_mat4_regs_vex(_mm_loadu_ps(tf), _mm_loadu_ps(tf + 4), _mm_loadu_ps(tf + 8), col);

        __m128 t0 = _mm_move_ss(_mm_shuffle_ps(col[0], col[0], 0x1B), zero);
        __m128 t1 = _mm_move_ss(_mm_shuffle_ps(col[1], col[1], 0x1B), zero);
        __m128 t2 = _mm_move_ss(_mm_shuffle_ps(col[2], col[2], 0x1B), zero);
        __m128 t3 = _mm_move_ss(_mm_shuffle_ps(col[3], col[3], 0x1B), one0);
        _MM_TRANSPOSE4_PS(t0, t1, t2, t3);

        auto mul_world = [&](__m128 w) -> __m128 {
            return add_o128_vex(
                add_o128_vex(mul_o128_vex(t0, _mm_shuffle_ps(w, w, 0x00)), mul_o128_vex(t1, _mm_shuffle_ps(w, w, 0x55))),
                add_o128_vex(mul_o128_vex(t2, _mm_shuffle_ps(w, w, 0xAA)), mul_o128_vex(t3, _mm_shuffle_ps(w, w, 0xFF))));
        };
        const __m128 vr0 = mul_world(w0);
        const __m128 vr1 = mul_world(w1);
        const __m128 vr2 = mul_world(w2);

        const __m128 ib0 = _mm_loadu_ps(inv + 0);
        const __m128 ib1 = _mm_loadu_ps(inv + 4);
        const __m128 ib2 = _mm_loadu_ps(inv + 8);
        auto mul_inv = [&](__m128 vr) -> __m128 {
            return add_o128_vex(
                add_o128_vex(mul_o128_vex(ib0, _mm_shuffle_ps(vr, vr, 0x00)), mul_o128_vex(ib1, _mm_shuffle_ps(vr, vr, 0x55))),
                add_o128_vex(mul_o128_vex(ib2, _mm_shuffle_ps(vr, vr, 0xAA)), mul_o128_vex(ib3, _mm_shuffle_ps(vr, vr, 0xFF))));
        };
        store_1(dst, mul_inv(vr0), mul_inv(vr1), mul_inv(vr2));
        ++k; ++bidx; inv += 12; dst += 12;
    }
    _mm256_zeroupper();
}

} // namespace kern
