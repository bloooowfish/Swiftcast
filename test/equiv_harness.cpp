// equiv_harness.cpp - offline differential equivalence test + micro-benchmark.
//
// Maps the stock C:\FFXIV EVERCOLD BENCH\game\ffxiv_dx11.exe with LoadLibraryEx(DONT_RESOLVE_DLL_REFERENCES)
// (no imports resolved, no code of the game runs except the leaf functions called below), then calls the
// ORIGINAL machine code of unpackQuaternion40, SoftwareOcclusionInner and IntersectSweptSphereTriangle on
// generated inputs and compares against src/kernels.h:
//   q40 / occl : must be bit-identical (outputs + return value), under default MXCSR and under FTZ|DAZ.
//   SST        : whenever the prefilter rejects, the original must return 0.
// Exit code 0 = all checks passed.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <intrin.h>
#include <stdio.h>
#include <stdint.h>
#include <math.h>
#include <limits.h>
#include <stdarg.h>
#include <algorithm>
#include <random>
#include <vector>
#include "../src/kernels.h"
#include "test_common_min.h"

__declspec(thread) static char g_tlsPad[0x40000];

static uint8_t* g_base;
static const uint64_t kImageBase = 0x140000000ull;
template <class T> static T at(uint64_t va) { return (T)(g_base + (va - kImageBase)); }

typedef char (*PFN_SST)(const float*, const float*, const float*, const float*, const float*, float*, float*);
typedef uint64_t (*PFN_Q40)(const uint8_t*, __m128*);
typedef void* (*PFN_OCCL)(const uint8_t*, __m128*, __m128*, const float*);
static PFN_SST o_SST;
static PFN_Q40 o_Q40;
static PFN_OCCL o_OCCL;

static FILE* g_rep;
static void say(const char* fmt, ...)
{
    char buf[2048];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof(buf), fmt, ap); va_end(ap);
    fputs(buf, stdout);
    if (g_rep) fputs(buf, g_rep);
}

static double now_s()
{
    static LARGE_INTEGER f = {};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}

static uint32_t fb(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

static bool setup(const wchar_t* exe)
{
    g_base = (uint8_t*)LoadLibraryExW(exe, nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!g_base) { say("LoadLibraryEx failed: %lu\n", GetLastError()); return false; }
    auto nt = (IMAGE_NT_HEADERS64*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    say("mapped %ls at %p (TimeDateStamp 0x%08X, SizeOfImage 0x%X)\n", exe, g_base, nt->FileHeader.TimeDateStamp, nt->OptionalHeader.SizeOfImage);
    if (nt->FileHeader.TimeDateStamp != 0x6B06A7AFu || nt->OptionalHeader.SizeOfImage != 0x3946000u) { say("unexpected build\n"); return false; }

    // The game's thread-safe statics read gs:[0x58][_tls_index] + 0x203C0 (the per-thread init epoch).
    // _tls_index of the mapped image is 0 (.bss), i.e. this harness's own TLS block. Make the epoch
    // INT_MAX so every guard counts as initialised, then initialise the two statics we can reach.
    uint8_t* block = ((uint8_t**)__readgsqword(0x58))[0];
    uint8_t* epoch = block + 0x203C0;
    if (epoch < (uint8_t*)g_tlsPad || epoch + 4 > (uint8_t*)g_tlsPad + sizeof(g_tlsPad)) { say("TLS pad does not cover +0x203C0\n"); return false; }
    *(int*)epoch = INT_MAX;
    const float occlStatic[4] = {1.0f, 1.0f, 0.0f, 0.0f};          // SoftwareOcclusionInner static {1,1,0,0}
    memcpy(at<float*>(0x142A27F30), occlStatic, 16);
    const float upStatic[3] = {0.0f, 1.0f, 0.0f};                  // normalize() fallback (0,1,0)
    memcpy(at<float*>(0x142BC2CC8), upStatic, 12);

    o_SST = at<PFN_SST>(0x141DCA8D0);
    o_Q40 = at<PFN_Q40>(0x141FF5B80);
    o_OCCL = at<PFN_OCCL>(0x140258BF0);
    return true;
}

static bool g_avx;
KERN_TARGET("xsave") static bool os_avx()
{
    int r[4]; __cpuid(r, 1);
    return (r[2] & (1 << 27)) && (r[2] & (1 << 28)) && ((_xgetbv(0) & 6) == 6);
}

// ------------------------------------------------------------------------------------------------ q40
static long long g_failures;

static bool q40_case(const uint8_t* p)
{
    alignas(16) float a[4], b[4];
    const uint64_t ra = o_Q40(p, (__m128*)a);
    const uint64_t rb = kern::q40(p, (__m128*)b);
    if (ra != rb || memcmp(a, b, 16) != 0) {
        if (g_failures++ < 20)
            say("  q40 MISMATCH bytes %02x %02x %02x %02x %02x: ret %llu/%llu orig(%08x %08x %08x %08x) opt(%08x %08x %08x %08x)\n",
                p[0], p[1], p[2], p[3], p[4], (unsigned long long)ra, (unsigned long long)rb, fb(a[0]), fb(a[1]), fb(a[2]), fb(a[3]),
                fb(b[0]), fb(b[1]), fb(b[2]), fb(b[3]));
        return false;
    }
    return true;
}

static void test_q40(std::mt19937_64& rng, const char* mode)
{
    const long long before = g_failures;
    long long n = 0;
    alignas(16) uint8_t p[16] = {};
    // (b0,b1,b2) exhaustive -> every (x,y) 12-bit pair; b3,b4 random.
    for (uint32_t v = 0; v < (1u << 24); ++v) {
        const uint64_t r = rng();
        p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)r; p[4] = (uint8_t)(r >> 8);
        p[5] = (uint8_t)(r >> 16); p[6] = (uint8_t)(r >> 24); p[7] = (uint8_t)(r >> 32);
        q40_case(p); ++n;
    }
    // (b3,b4) exhaustive -> every z value, sign bit and insert slot; 64 random (b0..b2) each.
    for (uint32_t v = 0; v < (1u << 16); ++v)
        for (int k = 0; k < 64; ++k) {
            const uint64_t r = rng();
            p[0] = (uint8_t)r; p[1] = (uint8_t)(r >> 8); p[2] = (uint8_t)(r >> 16); p[3] = (uint8_t)v; p[4] = (uint8_t)(v >> 8);
            q40_case(p); ++n;
        }
    // fully random 40-bit
    for (int k = 0; k < 20000000; ++k) {
        const uint64_t r = rng();
        memcpy(p, &r, 8);
        q40_case(p); ++n;
    }
    say("q40  [%s] %lld cases, %lld mismatches\n", mode, n, g_failures - before);
}

// ------------------------------------------------------------------------------------------------ occl
static float rnd(std::mt19937_64& rng, float lo, float hi) { return lo + (hi - lo) * (float)((rng() >> 11) * (1.0 / 9007199254740992.0)); }

static float special(std::mt19937_64& rng)
{
    static const uint32_t sp[] = {0x00000000u, 0x80000000u, 0x00000001u, 0x80000001u, 0x007FFFFFu, 0x7F800000u, 0xFF800000u,
                                  0x7FC00000u, 0x7F800001u, 0xFFC00001u, 0x7F7FFFFFu, 0x00800000u, 0x3F800000u, 0xBF800000u};
    uint32_t u = sp[rng() % (sizeof(sp) / sizeof(sp[0]))];
    float f; memcpy(&f, &u, 4); return f;
}

static int g_occlMode;   // 0 = realistic, 1 = wide random, 2 = with specials
static void fill_occl(std::mt19937_64& rng, float* mgrF, float* corners)
{
    // mgr floats: [0..15] M1, [16..31] M2, [32..35] scale (relative to +0x25B0)
    for (int i = 0; i < 36; ++i) {
        float v;
        if (g_occlMode == 0) v = rnd(rng, -2.0f, 2.0f);
        else v = rnd(rng, -1000.0f, 1000.0f) * (float)((rng() & 1) ? 1.0 : 1e-3);
        if (g_occlMode == 2 && (rng() % 40) == 0) v = special(rng);
        mgrF[i] = v;
    }
    if (g_occlMode == 0) { mgrF[3] = 0; mgrF[7] = 0; mgrF[11] = rnd(rng, 0.5f, 1.5f); mgrF[15] = rnd(rng, 0.1f, 50.0f); }
    for (int i = 0; i < 32; ++i) {
        float v = (g_occlMode == 0) ? rnd(rng, -500.0f, 500.0f) : rnd(rng, -1e4f, 1e4f);
        if (g_occlMode == 2 && (rng() % 30) == 0) v = special(rng);
        corners[i] = v;
    }
    if (g_occlMode == 2 && (rng() % 8) == 0) {   // force w == 0 for one corner of the clip transform
        const int k = (int)(rng() % 8);
        corners[4 * k] = corners[4 * k + 1] = corners[4 * k + 2] = 0.0f;
        mgrF[15] = 0.0f;
    }
}

static long long g_nanPayloadOnly;
static bool occl_compare(const char* which, const float* a, const float* b, void* ra, void* rb)
{
    if (ra != rb || memcmp(a, b, 64 * 4) != 0) {
        bool nanOnly = ra == rb;
        for (int i = 0; i < 64 && nanOnly; ++i) if (fb(a[i]) != fb(b[i]) && !(a[i] != a[i] && b[i] != b[i])) nanOnly = false;
        if (nanOnly) { ++g_nanPayloadOnly; return true; }
        if (g_failures++ < 20) {
            int k = 0; while (k < 64 && fb(a[k]) == fb(b[k])) ++k;
            say("  occl[%s] MISMATCH ret %p/%p float #%d orig %08x (%.9g) opt %08x (%.9g)\n", which, ra, rb, k, k < 64 ? fb(a[k]) : 0,
                k < 64 ? a[k] : 0.f, k < 64 ? fb(b[k]) : 0, k < 64 ? b[k] : 0.f);
        }
        return false;
    }
    return true;
}

static void test_occl(std::mt19937_64& rng, const char* mode)
{
    const long long before = g_failures, nanBefore = g_nanPayloadOnly;
    uint8_t* mgr = (uint8_t*)_aligned_malloc(0x2640 + 64, 64);
    memset(mgr, 0, 0x2640 + 64);
    alignas(32) float corners[32 + 8];
    alignas(16) float o[64], s[64], x[64];   // [0..31] screen, [32..63] clip
    long long n = 0;
    for (g_occlMode = 0; g_occlMode < 3; ++g_occlMode) {
        for (int it = 0; it < 1000000; ++it) {
            fill_occl(rng, (float*)(mgr + 0x25B0), corners);
            void* ro = o_OCCL(mgr, (__m128*)o, (__m128*)(o + 32), corners);
            void* rs = kern::occl_sse(mgr, (__m128*)s, (__m128*)(s + 32), corners);
            occl_compare("sse", o, s, ro, rs);
            if (g_avx) {
                void* rx = kern::occl_avx(mgr, (__m128*)x, (__m128*)(x + 32), corners);
                occl_compare("avx", o, x, ro, rx);
            }
            ++n;
        }
    }
    _aligned_free(mgr);
    say("occl [%s] %lld cases x %s, %lld mismatches, %lld differ only in NaN payload\n", mode, n, g_avx ? "{sse,avx}" : "{sse}",
        g_failures - before, g_nanPayloadOnly - nanBefore);
}

// ------------------------------------------------------------------------------------------------ SST
struct SstIn { float s[4], d[4], v0[4], v1[4], v2[4]; };

static void unit(std::mt19937_64& rng, float* d)
{
    for (;;) {
        float x = rnd(rng, -1, 1), y = rnd(rng, -1, 1), z = rnd(rng, -1, 1);
        float l = x * x + y * y + z * z;
        if (l > 1e-4f && l <= 1.0f) { l = 1.0f / sqrtf(l); d[0] = x * l; d[1] = y * l; d[2] = z * l; return; }
    }
}

static void gen_sst(std::mt19937_64& rng, int kind, SstIn& in)
{
    const float W[3] = {rnd(rng, -3000, 3000), rnd(rng, -200, 400), rnd(rng, -3000, 3000)};
    const float size = (rng() % 4 == 0) ? rnd(rng, 0.01f, 1.0f) : rnd(rng, 0.5f, 60.0f);
    for (int a = 0; a < 3; ++a) {
        in.v0[a] = W[a] + rnd(rng, -size, size);
        in.v1[a] = W[a] + rnd(rng, -size, size);
        in.v2[a] = W[a] + rnd(rng, -size, size);
    }
    if (kind == 4) {   // degenerate: sliver / collinear / repeated vertex
        const float t = rnd(rng, -2, 2);
        for (int a = 0; a < 3; ++a) in.v2[a] = in.v0[a] + (in.v1[a] - in.v0[a]) * t + ((rng() & 1) ? rnd(rng, -1e-4f, 1e-4f) : 0.0f);
        if (rng() % 3 == 0) memcpy(in.v2, in.v1, 12);
    }
    const float r = (rng() % 8 == 0) ? 0.0f : rnd(rng, 0.05f, 3.0f);
    in.s[3] = r;
    unit(rng, in.d);
    if (rng() % 10 == 0) { const int z = (int)(rng() % 3); in.d[z] = 0.0f; }               // axis-parallel motion
    if (rng() % 20 == 0) { in.d[0] = 0; in.d[1] = (rng() & 1) ? 1.0f : -1.0f; in.d[2] = 0; } // pure vertical
    // point on the triangle
    float u = rnd(rng, 0, 1), v = rnd(rng, 0, 1);
    if (u + v > 1) { u = 1 - u; v = 1 - v; }
    float P[3], n[3];
    for (int a = 0; a < 3; ++a) P[a] = in.v0[a] + u * (in.v1[a] - in.v0[a]) + v * (in.v2[a] - in.v0[a]);
    const float e0[3] = {in.v1[0] - in.v0[0], in.v1[1] - in.v0[1], in.v1[2] - in.v0[2]};
    const float e1[3] = {in.v2[0] - in.v1[0], in.v2[1] - in.v1[1], in.v2[2] - in.v1[2]};
    n[0] = e0[1] * e1[2] - e0[2] * e1[1]; n[1] = e0[2] * e1[0] - e0[0] * e1[2]; n[2] = e0[0] * e1[1] - e0[1] * e1[0];
    float nl = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (nl > 0) { n[0] /= nl; n[1] /= nl; n[2] /= nl; } else { n[0] = 0; n[1] = 1; n[2] = 0; }
    const float m = 1.0e-3f + 1.0e-4f * 3500.0f;
    switch (kind) {
    case 0: {  // near: centre around the triangle, a few radii away, moving anywhere
        const float off = rnd(rng, -4, 4) * (r + 0.1f);
        for (int a = 0; a < 3; ++a) in.s[a] = P[a] + n[a] * off + rnd(rng, -2, 2) * (r + 0.1f);
        break;
    }
    case 1: {  // aimed: moving toward the triangle from in front / behind
        const float dist = rnd(rng, 0, 30);
        float aim[3]; unit(rng, aim);
        for (int a = 0; a < 3; ++a) in.s[a] = P[a] + aim[a] * dist;
        for (int a = 0; a < 3; ++a) in.d[a] = -aim[a];
        if (rng() % 3 == 0) for (int a = 0; a < 3; ++a) in.d[a] += rnd(rng, -0.05f, 0.05f);
        break;
    }
    case 2: {  // boundary: just behind the plane by about r + margin, receding or grazing
        const float k = rnd(rng, 0.0f, 2.5f);
        for (int a = 0; a < 3; ++a) in.s[a] = P[a] - n[a] * (r + m * k);
        float t[3]; unit(rng, t);
        const float tn = t[0] * n[0] + t[1] * n[1] + t[2] * n[2];
        for (int a = 0; a < 3; ++a) t[a] -= tn * n[a];
        const float g = (rng() & 1) ? rnd(rng, -1e-3f, 1e-3f) : rnd(rng, -0.5f, 0.1f);
        for (int a = 0; a < 3; ++a) in.d[a] = t[a] + n[a] * g;
        break;
    }
    case 3: {  // slab boundary: outside the AABB on one axis by r + margin*k, moving parallel / away
        const int ax = (int)(rng() % 3);
        float lo = std::min(std::min(in.v0[ax], in.v1[ax]), in.v2[ax]), hi = std::max(std::max(in.v0[ax], in.v1[ax]), in.v2[ax]);
        for (int a = 0; a < 3; ++a) in.s[a] = P[a];
        const float k = rnd(rng, 0.0f, 2.5f);
        in.s[ax] = (rng() & 1) ? hi + r + m * k : lo - r - m * k;
        in.d[ax] = (rng() & 1) ? 0.0f : ((in.s[ax] > hi) ? 1.0f : -1.0f) * rnd(rng, 0.0f, 0.2f);
        break;
    }
    default: {  // far / random
        for (int a = 0; a < 3; ++a) in.s[a] = W[a] + rnd(rng, -40, 40);
        break;
    }
    }
    in.s[3] = r;
}

static long long g_sstCrash;
static int call_sst(const SstIn& in, float* nrm, float* t)
{
    __try {
        return (int)(unsigned char)o_SST(in.s, in.d, in.v0, in.v1, in.v2, nrm, t);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static const char* kKinds[] = {"near", "aimed", "behind-boundary", "slab-boundary", "degenerate", "random"};
struct SstAgg { long long n, hits, rej[4], bad, crash; };

static void test_sst(std::mt19937_64& rng, const char* mode, std::vector<SstIn>* keep)
{
    const long long before = g_failures;
    SstAgg tot = {};
    for (int kind = 0; kind < 6; ++kind) {
        SstAgg agg = {};
        for (int it = 0; it < 1000000; ++it) {
            SstIn in = {};
            gen_sst(rng, kind, in);
            if (keep && it < 20000) keep->push_back(in);
            const int pf = kern::sst_prefilter(in.s, in.d, in.v0, in.v1, in.v2);
            float nrm[4] = {}, t = -1.0f;
            const int ro = call_sst(in, nrm, &t);
            ++agg.n; agg.rej[pf]++;
            if (ro < 0) { ++agg.crash; continue; }
            if (ro) ++agg.hits;
            if (pf != kern::SST_PASS && ro != 0) {
                ++agg.bad;
                if (g_failures++ < 20)
                    say("  SST MISMATCH kind=%s reason=%d orig=1 t=%.9g | s=(%.9g,%.9g,%.9g,%.9g) d=(%.9g,%.9g,%.9g) v0=(%.9g,%.9g,%.9g) v1=(%.9g,%.9g,%.9g) v2=(%.9g,%.9g,%.9g)\n",
                        kKinds[kind], pf, t, in.s[0], in.s[1], in.s[2], in.s[3], in.d[0], in.d[1], in.d[2], in.v0[0], in.v0[1], in.v0[2],
                        in.v1[0], in.v1[1], in.v1[2], in.v2[0], in.v2[1], in.v2[2]);
            }
        }
        say("SST  [%s] %-15s n=%lld origHits=%lld | pass=%lld rejAABB=%lld rejFacing=%lld rejBehind=%lld | unsafe=%lld origCrash=%lld\n", mode,
            kKinds[kind], agg.n, agg.hits, agg.rej[0], agg.rej[1], agg.rej[2], agg.rej[3], agg.bad, agg.crash);
        tot.n += agg.n; tot.hits += agg.hits; tot.bad += agg.bad; tot.crash += agg.crash;
        for (int i = 0; i < 4; ++i) tot.rej[i] += agg.rej[i];
    }
    g_sstCrash += tot.crash;
    say("SST  [%s] total n=%lld origHits=%lld rejected=%lld (%.1f%%) unsafe rejections=%lld\n", mode, tot.n, tot.hits,
        tot.rej[1] + tot.rej[2] + tot.rej[3], 100.0 * (tot.rej[1] + tot.rej[2] + tot.rej[3]) / (double)tot.n, g_failures - before);
}

// ------------------------------------------------------------------------------------------------ micro-benchmarks
static volatile uint64_t g_sink;
template <class F> static double best_ns(F f, long long calls)
{
    double best = 1e30;
    for (int rep = 0; rep < 7; ++rep) {
        const double t0 = now_s();
        f();
        const double dt = (now_s() - t0) * 1e9 / (double)calls;
        if (dt < best) best = dt;
    }
    return best;
}

static void bench(std::mt19937_64& rng, const std::vector<SstIn>& sstSet)
{
    say("\nmicro-benchmark (best of 7, single thread, ns/call):\n");
    const int N = 1 << 20;
    std::vector<uint8_t> qin((size_t)N * 8);
    for (auto& b : qin) b = (uint8_t)rng();
    alignas(16) float qo[4];
    const double q0 = best_ns([&] { for (int i = 0; i < N; ++i) g_sink += o_Q40(&qin[(size_t)i * 8], (__m128*)qo); }, N);
    const double q1 = best_ns([&] { for (int i = 0; i < N; ++i) g_sink += kern::q40(&qin[(size_t)i * 8], (__m128*)qo); }, N);
    say("  unpackQuaternion40      original %7.2f   new %7.2f   speedup x%.2f\n", q0, q1, q0 / q1);

    uint8_t* mgr = (uint8_t*)_aligned_malloc(0x2640 + 64, 64);
    memset(mgr, 0, 0x2640 + 64);
    const int M = 4096;
    std::vector<float> corners((size_t)M * 32 + 8);
    g_occlMode = 0;
    for (int i = 0; i < M; ++i) fill_occl(rng, (float*)(mgr + 0x25B0), &corners[(size_t)i * 32]);
    alignas(32) float scr[32], clip[32];
    const double o0 = best_ns([&] { for (int r = 0; r < 64; ++r) for (int i = 0; i < M; ++i) g_sink += (uintptr_t)o_OCCL(mgr, (__m128*)scr, (__m128*)clip, &corners[(size_t)i * 32]); }, 64LL * M);
    const double o1 = best_ns([&] { for (int r = 0; r < 64; ++r) for (int i = 0; i < M; ++i) g_sink += (uintptr_t)kern::occl_sse(mgr, (__m128*)scr, (__m128*)clip, &corners[(size_t)i * 32]); }, 64LL * M);
    say("  SoftwareOcclusionInner  original %7.2f   new(sse) %7.2f  speedup x%.2f\n", o0, o1, o0 / o1);
    if (g_avx) {
        const double o2 = best_ns([&] { for (int r = 0; r < 64; ++r) for (int i = 0; i < M; ++i) g_sink += (uintptr_t)kern::occl_avx(mgr, (__m128*)scr, (__m128*)clip, &corners[(size_t)i * 32]); }, 64LL * M);
        say("  SoftwareOcclusionInner  original %7.2f   new(avx) %7.2f  speedup x%.2f\n", o0, o2, o0 / o2);
    }
    _aligned_free(mgr);

    // SST: per generator kind (20k inputs each, kept from the equivalence run).
    for (int kind = 0; kind < 6; ++kind) {
        std::vector<SstIn> v(sstSet.begin() + (size_t)kind * 20000, sstSet.begin() + (size_t)(kind + 1) * 20000);
        float nrm[4], t;
        long long rejected = 0;
        for (auto& in : v) rejected += kern::sst_prefilter(in.s, in.d, in.v0, in.v1, in.v2) != 0;
        const double s0 = best_ns([&] { for (auto& in : v) { if (call_sst(in, nrm, &t) > 0) g_sink = g_sink + 1; } }, (long long)v.size());
        const double s1 = best_ns([&] {
            for (auto& in : v) {
                if (kern::sst_prefilter(in.s, in.d, in.v0, in.v1, in.v2) != 0) continue;
                if (call_sst(in, nrm, &t) > 0) g_sink = g_sink + 1;
            }
        }, (long long)v.size());
        say("  SweptSphereTri %-15s original %7.2f   prefilter+orig %7.2f   speedup x%.2f   (rejected %.1f%%)\n", kKinds[kind], s0, s1, s0 / s1,
            100.0 * rejected / (double)v.size());
    }
}

int wmain(int argc, wchar_t** argv)
{
    const wchar_t* exe = argc > 1 ? argv[1] : swiftcast_bench_exe();
    const wchar_t* report = argc > 2 ? argv[2] : nullptr;
    if (report) _wfopen_s(&g_rep, report, L"w");
    SetThreadAffinityMask(GetCurrentThread(), 1ull << 2);
    if (!setup(exe)) return 2;
    g_avx = os_avx();
    say("cpu avx=%d\n", (int)g_avx);
    std::mt19937_64 rng(0x5EED0F14ull);
    std::vector<SstIn> keep;

    const unsigned int mx = _mm_getcsr();
    test_q40(rng, "mxcsr default");
    test_occl(rng, "mxcsr default");
    test_sst(rng, "mxcsr default", &keep);
    _mm_setcsr(mx | 0x8040);   // FTZ | DAZ
    test_q40(rng, "FTZ|DAZ");
    test_occl(rng, "FTZ|DAZ");
    test_sst(rng, "FTZ|DAZ", nullptr);
    _mm_setcsr(mx);

    bench(rng, keep);
    say("\nRESULT: %s (%lld mismatches, %lld SST cases skipped because the original faulted outside its normal path)\n",
        g_failures ? "FAIL" : "PASS", g_failures, g_sstCrash);
    if (g_rep) fclose(g_rep);
    return g_failures ? 1 : 0;
}
