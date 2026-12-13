// kernels_o4.h - the two "Original4" kernels that passed the offline study (Offline_Original4_Report.md, section 4.2 / 4.3):
//   cmd_sort       stable sort of the 16-byte render commands (called by Context.GatherCommands)
//   raytri_batch   ray-vs-leaf triangle loops: batched pre-reject of IntersectRayTriangleWithNormal
// Shared by the proxy DLL and test/o4_selftest.cpp. Part of source_hash (build.ps1).
// Same rules as kernels.h: same IEEE operations, no FMA contraction (-ffp-contract=off); any observable difference
// against the original is a defect. VA comments are EVERCOLD BENCH addresses.
#pragma once
#include "kernels.h"
#include <intrin.h>

namespace kern {

// ---------------------------------------------------------------------------------------------
// [cmd_sort] 0x140216DF0  void sort(Cmd* dst, Cmd* src, int lo, int hi): dst[lo..hi] sorted by the first u32 (unsigned, stable)
// Original: recursive top-down merge sort that swaps dst and src per level and insertion-sorts (src -> dst) ranges of
// hi - lo < 7. Contract of its callers (GatherCommands 0x14023CEE0 copies every block into both buffers first; the
// sort's own recursion keeps it): for hi - lo >= 7 dst AND src hold the same input, because the original itself reads its
// leaves from either one depending on the depth. src is scratch afterwards: GatherCommands merges over it. For
// hi - lo < 7 the original reads src only, and so do we. A stable sort has one result, so equal order = equal bytes.
// Integer compares only: MXCSR does not matter. No allocation, no state, never calls the hooked entry.
// ---------------------------------------------------------------------------------------------
struct Cmd { uint32_t key, b; uint64_t c; };
static const int kCmdMergeMax = 64;                      // above: LSD radix (histogram cost pays off)

KERN_TARGET("avx2")
static inline bool cmd_sorted(const Cmd* a, int64_t n)
{
    int64_t i = 0;
    for (; i + 9 <= n; i += 8) {                         // 8 pairs (a[i+k], a[i+k+1])
        __m256i bad = _mm256_setzero_si256();
        for (int k = 0; k < 8; k += 2) {
            const __m256i p = _mm256_loadu_si256((const __m256i*)(a + i + k)), q = _mm256_loadu_si256((const __m256i*)(a + i + k + 1));
            bad = _mm256_or_si256(bad, _mm256_xor_si256(_mm256_max_epu32(p, q), q));   // != 0 in a key lane when p > q
        }
        if (!_mm256_testz_si256(bad, _mm256_setr_epi32(-1, 0, 0, 0, -1, 0, 0, 0))) return false;
    }
    for (; i + 1 < n; ++i) if (a[i].key > a[i + 1].key) return false;
    return true;
}
static inline __m128i cmd_load(const Cmd* p) { return _mm_loadu_si128((const __m128i*)p); }
static inline void cmd_store(Cmd* p, __m128i v) { _mm_storeu_si128((__m128i*)p, v); }

static inline void cmd_insertion(Cmd* d, const Cmd* s, int64_t n)      // s -> d, also correct for s == d
{
    for (int64_t i = 0; i < n; ++i) {
        const __m128i v = cmd_load(s + i);
        const uint32_t k = (uint32_t)_mm_cvtsi128_si32(v);
        int64_t j = i;
        while (j > 0 && d[j - 1].key > k) { cmd_store(d + j, cmd_load(d + j - 1)); --j; }
        cmd_store(d + j, v);
    }
}
// Bottom-up two-way merge from runs of 8 with a branch-free take. Starts in the buffer that makes the last pass land in dst.
static inline void cmd_merge(Cmd* dst, Cmd* src, int64_t n)
{
    int lv = 0;
    for (int64_t w = 8; w < n; w *= 2) ++lv;
    Cmd *a = (lv & 1) ? src : dst, *b = (lv & 1) ? dst : src;
    for (int64_t i = 0; i < n; i += 8) cmd_insertion(a + i, a + i, n - i < 8 ? n - i : 8);
    for (int64_t w = 8; w < n; w *= 2) {
        for (int64_t i = 0; i < n; i += 2 * w) {
            const Cmd *l = a + i, *le = a + (i + w < n ? i + w : n), *r = le, *re = a + (i + 2 * w < n ? i + 2 * w : n);
            Cmd* o = b + i;
            while (l < le && r < re) {
                const bool takeR = l->key > r->key;      // ties take the left run: stable
                const Cmd* s = r;
                __asm__("testb %2, %2\n\tcmoveq %1, %0" : "+r"(s) : "r"(l), "q"((uint8_t)takeR) : "cc");   // keep it a cmov
                cmd_store(o++, cmd_load(s));
                r += takeR; l += !takeR;
            }
            while (l < le) cmd_store(o++, cmd_load(l++));
            while (r < re) cmd_store(o++, cmd_load(r++));
        }
        Cmd* t = a; a = b; b = t;
    }
}
// LSD radix, 8 bits per pass; a pass whose byte is the same in every key is skipped. An even number of passes starts from
// dst, an odd one from src, so the result always ends in dst without a copy.
static inline void cmd_radix(Cmd* dst, Cmd* src, int64_t n)
{
    alignas(64) uint32_t h[4][256];
    memset(h, 0, sizeof(h));
    for (int64_t i = 0; i < n; ++i) { const uint32_t k = dst[i].key; ++h[0][k & 255]; ++h[1][(k >> 8) & 255]; ++h[2][(k >> 16) & 255]; ++h[3][k >> 24]; }
    int ps[4], np = 0;
    const uint32_t k0 = dst[0].key;
    for (int p = 0; p < 4; ++p) if (h[p][(k0 >> (8 * p)) & 255] != (uint32_t)n) ps[np++] = p;
    Cmd *a = (np & 1) ? src : dst, *b = (np & 1) ? dst : src;
    for (int q = 0; q < np; ++q) {
        uint32_t* c = h[ps[q]];
        const int sh = 8 * ps[q];
        uint32_t s = 0;
        for (int v = 0; v < 256; ++v) { const uint32_t t = c[v]; c[v] = s; s += t; }
        for (int64_t i = 0; i < n; ++i) {
            const __m128i v = cmd_load(a + i);
            cmd_store(b + c[((uint32_t)_mm_cvtsi128_si32(v) >> sh) & 255]++, v);
        }
        Cmd* t = a; a = b; b = t;
    }
}
KERN_TARGET("avx2")
static inline void cmd_sort(Cmd* dst, Cmd* src, int32_t lo, int32_t hi)
{
    if (lo >= hi) return;                                // the original writes nothing here either
    const int64_t n = (int64_t)hi - lo + 1;
    Cmd *d = dst + lo, *s = src + lo;
    if (n <= 7) { cmd_insertion(d, s, n); return; }
    if (cmd_sorted(d, n)) return;                        // already the result (contract: d == s)
    if (n <= kCmdMergeMax) cmd_merge(d, s, n); else cmd_radix(d, s, n);
}

// ---------------------------------------------------------------------------------------------
// [raytri_batch] the two leaf loops that call IntersectRayTriangleWithNormal (0x14213D3A0) per triangle:
//   0x14213AC20 (with the material filter; byte-for-byte twin of IntersectCheckMaterial) and 0x14213B300 (no filter).
//   uint32_t loop(functor* f, const Tri* tris /*12 B: 3 x u8 index, .., u64 material at +4*/, uint32_t count,
//                 const float* const* vref, const float* s, const float* d, void* a7)
// Triangle test: e1=v1-v0, e2=v2-v0, p=cross(d,e2), det=(p.y*e1.y+p.x*e1.x)+p.z*e1.z, rejects unless det > 0.001f;
//   S=s-v0, u=(S.y*p.y+S.x*p.x)+S.z*p.z, rejects 0>u or u>det; q=cross(S,e1), v=(q.y*d.y+q.x*d.x)+q.z*d.z,
//   rejects 0>v or v+u>det. A rejected triangle writes neither t nor n.
// The lanes evaluate the same IEEE operations with the same grouping, so each lane's decision is the original's, NaN
// cases included (only compare results are used, never a NaN payload). Survivors go to the original function in triangle
// order, which computes t and n itself; then the functor's callback (vtable slot 1) runs exactly as in the original.
// After a callback the rest of the batch is judged again from the next triangle on, so a callback that changes the ray,
// the vertices or *vref is followed too. No restriction on the functor, no state, re-entrant.
// ---------------------------------------------------------------------------------------------
typedef char (*PFN_RayTri)(const float* s, const float* d, const float* v0, const float* v1, const float* v2, float* n, float* t);
typedef void (*PFN_RayTriCb)(void* f, const float* v0, const float* v1, const float* v2, const float* d, uint32_t idx, float* n, float t, void* a7, int32_t* result);

#define RT_LIVE(T, set1, mul, add, sub, GT, OR, ANDN)                                                                                  \
    const T e1x = sub(bx, ax), e1y = sub(by, ay), e1z = sub(bz, az), e2x = sub(cx, ax), e2y = sub(cy, ay), e2z = sub(cz, az);          \
    const T px = sub(mul(e2z, dy), mul(e2y, dz)), py = sub(mul(e2x, dz), mul(e2z, dx)), pz = sub(mul(e2y, dx), mul(e2x, dy));          \
    const T det = add(add(mul(py, e1y), mul(px, e1x)), mul(pz, e1z));                                                                  \
    const T Sx = sub(sx, ax), Sy = sub(sy, ay), Sz = sub(sz, az);                                                                      \
    const T u = add(add(mul(Sy, py), mul(Sx, px)), mul(Sz, pz));                                                                       \
    const T qx = sub(mul(Sy, e1z), mul(Sz, e1y)), qy = sub(mul(Sz, e1x), mul(Sx, e1z)), qz = sub(mul(Sx, e1y), mul(Sy, e1x));          \
    const T v = add(add(mul(qy, dy), mul(qx, dx)), mul(qz, dz));                                                                       \
    const T zero = set1(0.0f);                                                                                                         \
    const T rej = OR(OR(GT(zero, u), GT(u, det)), OR(GT(zero, v), GT(add(v, u), det)));                                                \
    const T live = ANDN(rej, GT(det, set1(0.001f)));

struct Ray8 { __m256 sx, sy, sz, dx, dy, dz; };

// vertices are packed float3: a 16-byte load could run past the vertex array, these loads cannot
KERN_TARGET("avx2") static __forceinline __m128 rt_vtx(const float* vb, uint8_t i) { return _mm_maskload_ps(vb + 3 * (size_t)i, _mm_setr_epi32(-1, -1, -1, 0)); }
KERN_TARGET("avx2") static __forceinline __m128 rt_ld3(const float* p) { return _mm_insert_ps(_mm_castpd_ps(_mm_load_sd((const double*)p)), _mm_load_ss(p + 2), 0x28); }

KERN_TARGET("avx2")
static __forceinline void rt_load8(const float* vb, const uint8_t* const tr[8], int k, __m256& X, __m256& Y, __m256& Z)
{
    const __m256 a = _mm256_set_m128(rt_vtx(vb, tr[4][k]), rt_vtx(vb, tr[0][k])), b = _mm256_set_m128(rt_vtx(vb, tr[5][k]), rt_vtx(vb, tr[1][k]));
    const __m256 c = _mm256_set_m128(rt_vtx(vb, tr[6][k]), rt_vtx(vb, tr[2][k])), d = _mm256_set_m128(rt_vtx(vb, tr[7][k]), rt_vtx(vb, tr[3][k]));
    const __m256 t0 = _mm256_unpacklo_ps(a, b), t1 = _mm256_unpackhi_ps(a, b), t2 = _mm256_unpacklo_ps(c, d), t3 = _mm256_unpackhi_ps(c, d);
    X = _mm256_shuffle_ps(t0, t2, 0x44); Y = _mm256_shuffle_ps(t0, t2, 0xEE); Z = _mm256_shuffle_ps(t1, t3, 0x44);
}
// bit j = 1: triangle j reaches the hit path of the original
KERN_TARGET("avx2")
static __forceinline unsigned rt_live8(const Ray8& r, const float* vb, const uint8_t* const tr[8])
{
    __m256 ax, ay, az, bx, by, bz, cx, cy, cz;
    rt_load8(vb, tr, 0, ax, ay, az); rt_load8(vb, tr, 1, bx, by, bz); rt_load8(vb, tr, 2, cx, cy, cz);
    const __m256 sx = r.sx, sy = r.sy, sz = r.sz, dx = r.dx, dy = r.dy, dz = r.dz;
#define RT_GT8(a, b) _mm256_cmp_ps(a, b, _CMP_GT_OQ)
    RT_LIVE(__m256, _mm256_set1_ps, _mm256_mul_ps, _mm256_add_ps, _mm256_sub_ps, RT_GT8, _mm256_or_ps, _mm256_andnot_ps)
#undef RT_GT8
    return (unsigned)_mm256_movemask_ps(live);
}
KERN_TARGET("avx2")
static __forceinline unsigned rt_live4(const Ray8& r, const float* vb, const uint8_t* const tr[4])
{
    __m128 V[3][3];
    for (int k = 0; k < 3; ++k) {
        const __m128 a = rt_ld3(vb + 3 * (size_t)tr[0][k]), b = rt_ld3(vb + 3 * (size_t)tr[1][k]);
        const __m128 c = rt_ld3(vb + 3 * (size_t)tr[2][k]), d = rt_ld3(vb + 3 * (size_t)tr[3][k]);
        const __m128 t0 = _mm_unpacklo_ps(a, b), t1 = _mm_unpackhi_ps(a, b), t2 = _mm_unpacklo_ps(c, d), t3 = _mm_unpackhi_ps(c, d);
        V[k][0] = _mm_movelh_ps(t0, t2); V[k][1] = _mm_movehl_ps(t2, t0); V[k][2] = _mm_movelh_ps(t1, t3);
    }
    const __m128 ax = V[0][0], ay = V[0][1], az = V[0][2], bx = V[1][0], by = V[1][1], bz = V[1][2], cx = V[2][0], cy = V[2][1], cz = V[2][2];
    const __m128 sx = _mm256_castps256_ps128(r.sx), sy = _mm256_castps256_ps128(r.sy), sz = _mm256_castps256_ps128(r.sz);
    const __m128 dx = _mm256_castps256_ps128(r.dx), dy = _mm256_castps256_ps128(r.dy), dz = _mm256_castps256_ps128(r.dz);
    RT_LIVE(__m128, _mm_set1_ps, _mm_mul_ps, _mm_add_ps, _mm_sub_ps, _mm_cmpgt_ps, _mm_or_ps, _mm_andnot_ps)
    return (unsigned)_mm_movemask_ps(live);
}
#undef RT_LIVE

// Both loops. Mat: the material filter (mask f+0x10, value f+0x18; read once, like the original). Batches of up to 8
// filtered triangles; a batch of 5..8 is judged 8 wide, one of 1..4 is judged 4 wide (an 8-wide pass over 1..4 triangles
// costs as much as the original's own loop). Unused lanes repeat the first triangle and are masked off.
template <bool Mat>
KERN_TARGET("avx2")
static inline uint32_t raytri_loop(void* f, const uint8_t* tris, uint32_t count, const float* const* vref, const float* s, const float* d, void* a7, PFN_RayTri tri)
{
    if (!count) return 0xFFFFFFFFu;
    alignas(16) float n[4] = {0, 0, 0, 0};
    float t = 0.0f;
    int32_t result = -1;
    uint64_t mask = 0, val = 0;
    if (Mat) { memcpy(&mask, (const uint8_t*)f + 0x10, 8); memcpy(&val, (const uint8_t*)f + 0x18, 8); }
    uint32_t i = 0;
    const uint8_t* tr[8];
    uint32_t idx[8];
restart:
    const Ray8 ray = {_mm256_broadcast_ss(s), _mm256_broadcast_ss(s + 1), _mm256_broadcast_ss(s + 2), _mm256_broadcast_ss(d), _mm256_broadcast_ss(d + 1), _mm256_broadcast_ss(d + 2)};
    while (i < count) {
        unsigned m = 0;
        for (; m < 8 && i < count; ++i) {
            const uint8_t* p = tris + 12 * (size_t)i;
            idx[m] = i; tr[m] = p;
            if (Mat) { uint64_t mat; memcpy(&mat, p + 4, 8); mat &= mask; m += val ? mat == val : mat != 0; }
            else ++m;
        }
        if (!m) break;
        for (unsigned j = m, w = m > 4 ? 8 : 4; j < w; ++j) tr[j] = tr[0];
        unsigned live = (m > 4 ? rt_live8(ray, *vref, tr) : rt_live4(ray, *vref, tr)) & ((1u << m) - 1);
        while (live) {
            unsigned long j; _BitScanForward(&j, live); live &= live - 1;
            const float* vb = *vref;
            const float *v0 = vb + 3 * (size_t)tr[j][0], *v1 = vb + 3 * (size_t)tr[j][1], *v2 = vb + 3 * (size_t)tr[j][2];
            if (tri(s, d, v0, v1, v2, n, &t)) {
                (*(PFN_RayTriCb**)f)[1](f, v0, v1, v2, d, idx[j], n, t, a7, &result);
                i = idx[j] + 1;
                goto restart;
            }
        }
    }
    return (uint32_t)result;
}

} // namespace kern
