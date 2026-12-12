// sst_xz_probe.cpp - offline probe for the SST v2 "stage 0" idea (no game run needed).
//
// Maps the stock ffxiv_dx11.exe like equiv_harness.cpp and calls the ORIGINAL IntersectSweptSphereTriangle
// (0x141DCA8D0). In game, ~90% of its time is the prologue + X/Z slab test + epilogue (ETW IP samples), and the
// X/Z test computes its min/max with comiss+jbe branches. This probe answers, offline:
//   1. Is the original's early-out cost dominated by branch mispredictions? (same triangles, random vertex
//      order vs one fixed vertex order -> identical arithmetic, only branch predictability differs)
//   2. Does a branchless SSE replica of that X/Z test (minps/maxps with the original's operand order, so NaN and
//      +-0 behave identically) make exactly the same reject decision as the original, on every input?
//      "Original rejected in X/Z" == returned 0 without writing outNormal (its first output write is at
//      0x141DCAB19, right after the X/Z test; every later reject happens after that write).
//   3. Cost per call: original vs (replica, then original only if not rejected) = the v2 hook shape.
// Exit code 0 = no decision mismatch.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <intrin.h>
#include <immintrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <float.h>
#include <limits.h>
#include <math.h>
#include <random>
#include <vector>
#include <algorithm>
#include "../src/kernels.h"

__declspec(thread) static char g_tlsPad[0x40000];
static uint8_t* g_base;
static const uint64_t kImageBase = 0x140000000ull;
template <class T> static T at(uint64_t va) { return (T)(g_base + (va - kImageBase)); }
typedef char (*PFN_SST)(const float*, const float*, const float*, const float*, const float*, float*, float*);
static PFN_SST o_SST;

static uint32_t fb(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static float bf(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static bool setup(const wchar_t* exe)
{
    g_base = (uint8_t*)LoadLibraryExW(exe, nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!g_base) { printf("LoadLibraryEx failed: %lu\n", GetLastError()); return false; }
    auto nt = (IMAGE_NT_HEADERS64*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != 0x6B06A7AFu || nt->OptionalHeader.SizeOfImage != 0x3946000u) { printf("unexpected build\n"); return false; }
    uint8_t* block = ((uint8_t**)__readgsqword(0x58))[0];      // see equiv_harness.cpp: thread-safe static epoch
    uint8_t* epoch = block + 0x203C0;
    if (epoch < (uint8_t*)g_tlsPad || epoch + 4 > (uint8_t*)g_tlsPad + sizeof(g_tlsPad)) { printf("TLS pad does not cover +0x203C0\n"); return false; }
    *(int*)epoch = INT_MAX;
    const float upStatic[3] = {0.0f, 1.0f, 0.0f};              // normalize() fallback (0,1,0)
    memcpy(at<float*>(0x142BC2CC8), upStatic, 12);
    o_SST = at<PFN_SST>(0x141DCA8D0);
    return true;
}

// ---------------------------------------------------------------- branchless replica of 0x141DCA944..0x141DCAABD
// Constants are read from the mapped image (rip-relative operands of the original): 1.0 at 0x1421E5D08,
// epsilon at 0x14228C930, "no X limit" at 0x14220AAD0.
// The replica under test is the one the DLL ships: kern::sst_xz_reject (src/kernels.h).
static kern::SstXzConst g_xz;

static inline bool xz_reject(const float* s, const float* d, const float* a, const float* b, const float* c)
{
    return kern::sst_xz_reject(g_xz, s, d, a, b, c);
}

__declspec(noinline) static char v2_SST(const float* s, const float* d, const float* a, const float* b, const float* c, float* n, float* t)
{
    if (xz_reject(s, d, a, b, c)) return 0;
    return o_SST(s, d, a, b, c, n, t);
}
// v1 = the in-game PoC detour (hk_SST of the perf build), for calibration against the in-game 1.9x ratio
__declspec(noinline) static char v1_SST(const float* s, const float* d, const float* a, const float* b, const float* c, float* n, float* t)
{
    if (kern::sst_prefilter(s, d, a, b, c) != kern::SST_PASS) return 0;
    return o_SST(s, d, a, b, c, n, t);
}
__declspec(noinline) static char rep_only(const float* s, const float* d, const float* a, const float* b, const float* c, float*, float*)
{
    return xz_reject(s, d, a, b, c) ? 0 : 1;
}

// ---------------------------------------------------------------- inputs
struct alignas(16) Case { float s[4], d[4], a[4], b[4], c[4]; };
static std::mt19937_64 g_rng(0x5EED5u);
static float U(float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(g_rng); }

// natural: random vertex positions (random x/z order). fixed: every triangle is a scaled+translated copy of one
// template, so all min/max branches go the same way while positions, sizes and reject outcomes still vary.
static Case gen(bool fixedOrder)
{
    Case k = {};
    for (int i = 0; i < 3; ++i) k.s[i] = U(-300.0f, 300.0f);
    k.s[3] = U(0.2f, 1.0f);
    float dx = U(-1, 1), dy = U(-0.3f, 0.3f), dz = U(-1, 1);
    const float L = U(0.05f, 1.5f) / std::max(1e-3f, sqrtf(dx * dx + dy * dy + dz * dz));
    k.d[0] = dx * L; k.d[1] = dy * L; k.d[2] = dz * L;
    const float cx = k.s[0] + U(-8, 8), cy = k.s[1] + U(-3, 3), cz = k.s[2] + U(-8, 8);
    float* v[3] = {k.a, k.b, k.c};
    static const float T[3][3] = {{-1.0f, 0.0f, -0.6f}, {0.9f, 0.2f, -0.1f}, {0.1f, -0.3f, 1.0f}};
    const float sc = U(0.5f, 1.5f);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            v[i][j] = (j == 0 ? cx : j == 1 ? cy : cz) + (fixedOrder ? sc * T[i][j] : U(-1.5f, 1.5f));
    return k;
}

static float special(int i)
{
    static const uint32_t sp[] = {0x00000000u, 0x80000000u, 0x00000001u, 0x80400000u, 0x007FFFFFu, 0x3F800000u, 0xBF800000u,
                                  0x7F7FFFFFu, 0xFF7FFFFFu, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00001u, 0x7FA00001u,
                                  0x1E3CE508u, 0x9E3CE508u, 0x38D1B717u};
    return bf(sp[i % (sizeof(sp) / sizeof(sp[0]))]);
}
static Case gen_edge()
{
    Case k = gen(g_rng() & 1);
    float* f[] = {&k.s[0], &k.s[2], &k.s[3], &k.d[0], &k.d[2], &k.a[0], &k.a[2], &k.b[0], &k.b[2], &k.c[0], &k.c[2]};
    for (float* p : f) {
        const uint64_t r = g_rng() % 100;
        if (r < 12) *p = special((int)(g_rng() % 64));
        else if (r < 18) *p = *f[g_rng() % (sizeof(f) / sizeof(f[0]))];               // equal values
        else if (r < 22) *p = -*p;
    }
    if (g_rng() % 4 == 0) { k.d[0] = 0.0f; }                                         // axis-parallel sweeps
    if (g_rng() % 4 == 0) { k.d[2] = (g_rng() & 1) ? -0.0f : bf(0x2E000000u); }
    return k;
}

static const uint32_t kSentinel = 0x7FA0BEEFu;                                       // signalling NaN: never computed
static int orig_xz_reject(const Case& k, char* ret)
{
    alignas(16) float n[4] = {bf(kSentinel), bf(kSentinel), bf(kSentinel), 0}, t[4] = {bf(kSentinel), 0, 0, 0};
    *ret = o_SST(k.s, k.d, k.a, k.b, k.c, n, t);
    return (*ret == 0 && fb(n[0]) == kSentinel && fb(n[1]) == kSentinel && fb(n[2]) == kSentinel && fb(t[0]) == kSentinel) ? 1 : 0;
}

static long long g_mism;
static void check(const char* name, int count, Case (*g)())
{
    long long rej = 0, mism = 0, dz = 0;
    for (int i = 0; i < count; ++i) {
        const Case k = g();
        char r;
        const int o = orig_xz_reject(k, &r);
        _mm_setcsr(_mm_getcsr() & ~0x3Fu);                                           // clear sticky exception flags
        const int p = xz_reject(k.s, k.d, k.a, k.b, k.c) ? 1 : 0;
        dz += (_mm_getcsr() & 0x4u) != 0;                                            // ZE raised by the replica?
        rej += o;
        if (o != p && mism++ < 10)
            printf("  MISMATCH %s orig=%d replica=%d s=(%08x %08x %08x r %08x) d=(%08x %08x) a=(%08x %08x) b=(%08x %08x) c=(%08x %08x)\n", name, o, p,
                   fb(k.s[0]), fb(k.s[1]), fb(k.s[2]), fb(k.s[3]), fb(k.d[0]), fb(k.d[2]), fb(k.a[0]), fb(k.a[2]), fb(k.b[0]), fb(k.b[2]), fb(k.c[0]), fb(k.c[2]));
    }
    g_mism += mism + dz;
    printf("  %-26s %9d cases, original X/Z-rejects %5.1f%%, decision mismatches %lld, replica divide-by-zero flags %lld\n", name, count,
           100.0 * rej / count, mism, dz);
}

static double time_ns(PFN_SST f, const std::vector<Case>& v, int reps)
{
    alignas(16) float n[4], t[4];
    volatile PFN_SST vf = f;
    PFN_SST fn = vf;
    long long sink = 0;
    double best = 1e30;
    for (int round = 0; round < 5; ++round) {
        LARGE_INTEGER q0, q1, fq;
        QueryPerformanceFrequency(&fq);
        QueryPerformanceCounter(&q0);
        for (int r = 0; r < reps; ++r)
            for (const Case& k : v) sink += fn(k.s, k.d, k.a, k.b, k.c, n, t);
        QueryPerformanceCounter(&q1);
        best = std::min(best, (double)(q1.QuadPart - q0.QuadPart) * 1e9 / fq.QuadPart / ((double)reps * v.size()));
    }
    if (sink == 42) printf(" ");
    return best;
}

int main(int argc, char** argv)
{
    const size_t pool = argc > 1 ? (size_t)atoi(argv[1]) : 65536;
    const bool skipCheck = argc > 2;
    if (!setup(L"C:\\FFXIV EVERCOLD BENCH\\game\\ffxiv_dx11.exe")) return 2;
    g_xz = kern::sst_xz_const(*at<float*>(0x1421E5D08), *at<float*>(0x14228C930), *at<float*>(0x14220AAD0));
    if (fb(*at<float*>(0x1421E5D08)) != kern::kSstXzOneBits || fb(*at<float*>(0x14228C930)) != kern::kSstXzEpsBits ||
        fb(*at<float*>(0x14220AAD0)) != kern::kSstXzBigBits) { printf("unexpected X/Z constants in the image\n"); return 2; }
    printf("constants: one %08x (%g)  eps %08x (%g)  big %08x (%g)\n", fb(*at<float*>(0x1421E5D08)), *at<float*>(0x1421E5D08),
           fb(*at<float*>(0x14228C930)), *at<float*>(0x14228C930), fb(*at<float*>(0x14220AAD0)), *at<float*>(0x14220AAD0));
    SetThreadAffinityMask(GetCurrentThread(), 1ull << 4);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    printf("decision equivalence (replica vs original 'returned 0 before any output write'):\n");
    const unsigned mx = _mm_getcsr();
    for (int mode = 0; mode < (skipCheck ? 0 : 2); ++mode) {
        _mm_setcsr(mode ? (mx | 0x8040) : mx);
        printf(" MXCSR %s\n", mode ? "FTZ|DAZ" : "default");
        check("natural", 2000000, [] { return gen(false); });
        check("fixed-order", 1000000, [] { return gen(true); });
        check("edge (NaN/Inf/denorm/+-0)", 3000000, gen_edge);
    }
    _mm_setcsr(mx);

    printf("cost per call (best of 5, pool %zu cases = %zu KB, ns):\n", pool, pool * sizeof(Case) / 1024);
    printf("  %-34s %8s %8s %8s %8s %8s\n", "input set", "X/Z rej", "orig", "v2", "replica", "v1(PoC)");
    for (int set = 0; set < 4; ++set) {
        const bool fixedOrder = set & 1, rejOnly = set >= 2;
        std::vector<Case> v;
        long long rej = 0;
        while (v.size() < pool) {
            const Case k = gen(fixedOrder);
            char r;
            const int o = orig_xz_reject(k, &r);
            if (rejOnly && !o) continue;
            rej += o;
            v.push_back(k);
        }
        const int reps = (int)(2000000 / pool) + 1;
        const double to = time_ns(o_SST, v, reps), tv = time_ns(v2_SST, v, reps), tr = time_ns(rep_only, v, reps), t1 = time_ns(v1_SST, v, reps);
        printf("  %-34s %7.1f%% %8.2f %8.2f %8.2f %8.2f   v1/orig %.2fx  v2/orig %.2fx\n",
               set == 0 ? "natural (random vertex order)" : set == 1 ? "fixed vertex order" : set == 2 ? "natural, X/Z-rejected only" : "fixed order, X/Z-rejected only",
               100.0 * rej / v.size(), to, tv, tr, t1, t1 / to, tv / to);
    }
    printf("result: %s (%lld decision mismatches)\n", g_mism ? "FAIL" : "PASS", g_mism);
    return g_mism ? 1 : 0;
}
