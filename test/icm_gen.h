// icm_gen.h - shared inputs for the offline ICM batch-prefilter tests (hook_selftest, icm_hook_selftest, o4_selftest).
// Leaves = up to 256 vertices + 12-byte triangle records, as ColliderMesh hands them to IntersectCheckMaterial.
#pragma once
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <random>
#include <vector>
#include <algorithm>

namespace icmgen {

static uint32_t fb(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float bf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static std::mt19937_64 g_rng(0x1C3B7u);
static float U(float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(g_rng); }
static float special(int i)
{
    static const uint32_t sp[] = {0x00000000u, 0x80000000u, 0x00000001u, 0x80400000u, 0x007FFFFFu, 0x3F800000u, 0xBF800000u,
                                  0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00001u, 0x7FA00001u,
                                  0x1E3CE508u, 0x9E3CE508u, 0x38D1B717u};
    return bf(sp[i % (sizeof(sp) / sizeof(sp[0]))]);
}
static void maybe_special(float* p, int pct)
{
    const uint64_t r = g_rng() % 100;
    if ((int)r < pct) *p = special((int)(g_rng() % 64));
    else if ((int)r < pct + 4) *p = -*p;
}

struct Sweep { alignas(16) float s[4]; alignas(16) float d[4]; };
// sphere radius 0.2-1.0, sweep length 0.05-1.5 m (same distribution as the original SST probe)
static Sweep gen_sweep(float cx, float cy, float cz, bool edge)
{
    Sweep w = {};
    w.s[0] = cx; w.s[1] = cy; w.s[2] = cz; w.s[3] = U(0.2f, 1.0f);
    float dx = U(-1, 1), dy = U(-0.3f, 0.3f), dz = U(-1, 1);
    const float L = U(0.05f, 1.5f) / std::max(1e-3f, sqrtf(dx * dx + dy * dy + dz * dz));
    w.d[0] = dx * L; w.d[1] = dy * L; w.d[2] = dz * L;
    if (g_rng() % 8 == 0) w.d[0] = 0.0f;                           // axis-parallel sweeps (replica's parallel lanes)
    if (g_rng() % 8 == 0) w.d[2] = (g_rng() & 1) ? -0.0f : bf(0x2E000000u);
    if (edge) { maybe_special(&w.s[0], 8); maybe_special(&w.s[2], 8); maybe_special(&w.s[3], 8); maybe_special(&w.d[0], 8); maybe_special(&w.d[2], 8); }
    return w;
}

// A leaf: up to 256 vertices (u8 indices) + 12-byte triangle records {i0,i1,i2,pad,u64 material}.
struct Leaf {
    std::vector<float> v;          // 3 floats per vertex
    std::vector<uint8_t> tris;     // 12 bytes per triangle
    uint32_t count = 0;
    const float* vb = nullptr;     // *vref
    float cx = 0, cy = 0, cz = 0, ext = 0;
};
static uint64_t gen_mat(int passPct, uint64_t mask, uint64_t val)
{
    if ((int)(g_rng() % 100) < passPct) return val ? (val | (g_rng() & ~mask)) : ((g_rng() & mask) | (1ull << (g_rng() % 64) & mask) | 1ull);
    return val ? ((g_rng() & mask) ^ val ? (g_rng() & mask) ^ val : 2ull) : (g_rng() & ~mask);
}
// grid mesh: G x G cells of size h, heights random, 2 triangles per cell with random vertex rotation
static bool g_fixedRot;   // true: no random vertex rotation (consistent winding/order, predictable min/max branches)
static void make_grid(Leaf& L, int G, float h, int passPct, uint64_t mask, uint64_t val, bool edge)
{
    L.cx = U(-300, 300); L.cy = U(-50, 50); L.cz = U(-300, 300); L.ext = G * h;
    const int nv = (G + 1) * (G + 1);
    L.v.assign((size_t)nv * 3 + 4, 0.0f);
    for (int z = 0; z <= G; ++z)
        for (int x = 0; x <= G; ++x) {
            float* p = &L.v[(size_t)(z * (G + 1) + x) * 3];
            p[0] = L.cx + (x + U(-0.3f, 0.3f)) * h; p[1] = L.cy + U(-0.5f, 0.5f) * h; p[2] = L.cz + (z + U(-0.3f, 0.3f)) * h;
            if (edge) { maybe_special(&p[0], 2); maybe_special(&p[2], 2); }
        }
    L.count = (uint32_t)(2 * G * G);
    L.tris.assign((size_t)L.count * 12, 0);
    uint32_t k = 0;
    for (int z = 0; z < G; ++z)
        for (int x = 0; x < G; ++x) {
            const int a = z * (G + 1) + x, b = a + 1, c = a + G + 1, d = c + 1;
            const int T[2][3] = {{a, c, b}, {b, c, d}};
            for (auto& t : T) {
                uint8_t* r = &L.tris[(size_t)k++ * 12];
                const int rot = g_fixedRot ? 0 : (int)(g_rng() % 3);
                r[0] = (uint8_t)t[rot]; r[1] = (uint8_t)t[(rot + 1) % 3]; r[2] = (uint8_t)t[(rot + 2) % 3]; r[3] = (uint8_t)g_rng();
                const uint64_t m = gen_mat(passPct, mask, val); memcpy(r + 4, &m, 8);
            }
        }
    // shuffle triangle order (leaf order is not spatial order in general)
    for (uint32_t i = L.count; i > 1; --i) { const uint32_t j = (uint32_t)(g_rng() % i); for (int q = 0; q < 12; ++q) std::swap(L.tris[(size_t)(i - 1) * 12 + q], L.tris[(size_t)j * 12 + q]); }
    L.vb = L.v.data();
}
// triangle soup like the original SST probe: independent random triangles around one centre
static void make_soup(Leaf& L, int count, int passPct, uint64_t mask, uint64_t val, bool edge)
{
    L.cx = U(-300, 300); L.cy = U(-50, 50); L.cz = U(-300, 300); L.ext = 16;
    count = std::min(count, 85);
    L.v.assign((size_t)count * 9 + 4, 0.0f);
    L.count = (uint32_t)count;
    L.tris.assign((size_t)count * 12, 0);
    for (int i = 0; i < count; ++i) {
        const float tx = L.cx + U(-8, 8), ty = L.cy + U(-3, 3), tz = L.cz + U(-8, 8);
        for (int j = 0; j < 3; ++j) {
            float* p = &L.v[(size_t)(i * 3 + j) * 3];
            p[0] = tx + U(-1.5f, 1.5f); p[1] = ty + U(-1.5f, 1.5f); p[2] = tz + U(-1.5f, 1.5f);
            if (edge) { maybe_special(&p[0], 6); maybe_special(&p[2], 6); }
        }
        uint8_t* r = &L.tris[(size_t)i * 12];
        r[0] = (uint8_t)(i * 3); r[1] = (uint8_t)(i * 3 + 1); r[2] = (uint8_t)(i * 3 + 2);
        if (edge && g_rng() % 10 == 0) r[1] = r[0];                    // degenerate (repeated vertex)
        const uint64_t m = gen_mat(passPct, mask, val); memcpy(r + 4, &m, 8);
    }
    L.vb = L.v.data();
}
static Sweep sweep_for(const Leaf& L, bool edge)
{
    return gen_sweep(L.cx + U(0, L.ext), L.cy + U(-1, 1), L.cz + U(0, L.ext), edge);
}
// sphere just outside the leaf's X or Z footprint: (nearly) every triangle is X/Z-rejected, as in a leaf that
// passed the PCB broadphase on its expanded AABB but whose triangles all miss the sweep
static Sweep sweep_outside(const Leaf& L)
{
    const float m = L.ext * 0.02f + 3.5f;
    const bool alongX = g_rng() & 1, before = g_rng() & 1;
    const float a = before ? -m : L.ext + m, b = U(0, L.ext);
    return gen_sweep(L.cx + (alongX ? a : b), L.cy + U(-1, 1), L.cz + (alongX ? b : a), false);
}

// one recorded callback (no padding: compared with memcmp)
struct Rec { const float *v0, *v1, *v2, *d; uint32_t idx, n0, n1, n2, t, res, best, zero; };   // no padding (memcmp)
// RayIntersectFunctor layout as far as ICM / the four delegate callbacks touch it (vtbl, mask +0x10, value +0x18,
// callback +0x40, this-adjust +0x48, minDot +0x58)
struct alignas(16) Functor { void** vtbl; uint64_t pad8; uint64_t mask, val; uint8_t pad20[0x20]; void* fn40; int32_t off48, pad4c; uint64_t pad50; float minDot; uint8_t tail[0x24]; };

} // namespace icmgen
