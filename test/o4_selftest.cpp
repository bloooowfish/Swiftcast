// o4_selftest.cpp - the two Original4 features (kernels_o4.h): cmd_sort and raytri_batch, installed by the DLL's own setup
// functions on a DONT_RESOLVE mapping of the stock exe (a private copy-on-write image; the file on disk is never
// written), then driven through the patched entry points. Every reference result is taken from the UNTOUCHED code of the
// same mapping before anything is installed.
// build.ps1 builds it twice:
//   o4_selftest_perf.exe    the shipped detours: every result must equal the original's, bit for bit
//   o4_selftest_verify.exe  the VERIFY_EQUIVALENCE detours: 0 mismatches on the same data, the game-facing result is the
//                           original's, and a deliberate corruption of each comparison must be detected (negative tests)
// Floating point runs under the default MXCSR and under FTZ|DAZ.
//   hooks      sst2 + icm installed first; then exactly 5 + 7 + 7 bytes of .text change, none of them in ICM or
//              GatherCommands; a loop that does not call the ray-triangle test is refused; half-installed = original
//   CrowdFix   what XivAlexander's GatherUsedCommands resolver relies on still holds on the patched image
//   cmd_sort   direct calls (7 key distributions, 24 sizes, guards) and the whole Context.GatherCommands on synthetic
//              command lists; runtime OFF; a second thread switching while the original is inside its recursion
//   raytri     single decisions (random, hits, edges, det ~ 0.001, degenerate, NaN/Inf), both whole loops with callbacks
//              that change the ray or the vertex array; runtime OFF; switching from a second thread
// usage: o4_selftest_{perf,verify} [bench|retail|path] [time]     time = perf build only: cost of both loops and the sort
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include "icm_gen.h"
#include <random>
#include <vector>
#include <algorithm>
#include <thread>
#include <string>
using icmgen::g_rng;
using icmgen::U;
using icmgen::bf;

__declspec(thread) static char g_tlsPad[0x40000];
static uint8_t* B;
static int g_fail;
static unsigned g_mx0;
static const unsigned kFtzDaz = 0x8040;
static const char* const kMxN[2] = {"default", "FTZ|DAZ"};

static void report(bool ok, const char* fmt, ...)
{
    char b[512];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    printf("  %-118s %s\n", b, ok ? "ok" : "FAIL");
    if (!ok) ++g_fail;
}
#ifdef VERIFY_EQUIVALENCE
static void show(const char* n, FStats& k)
{
    printf("  [verify counters] %-10s calls %lld verified %lld ok %lld mismatches %lld fallbacks %lld unverified %lld\n", n, k.calls.load(),
           k.verified.load(), k.ok.load(), k.mismatches.load(), k.fallbacks.load(), k.unverified.load());
}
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
static uint64_t mix(uint64_t h, const void* p, size_t n)   // order- and bit-sensitive, n multiple of 8
{
    for (size_t i = 0; i < n; i += 8) { uint64_t x; memcpy(&x, (const uint8_t*)p + i, 8); h = (h ^ x) * 0x9E3779B97F4A7C15ull; h ^= h >> 29; }
    return h;
}

// ================================================================ cmd_sort
using kern::Cmd;
enum { kSorted, kReverse, kNearly, kDup, kRandom, kRuns, kLow16, kDist };
static void gen_cmds(Cmd* v, int n, int dist)
{
    std::vector<uint32_t> k(n);
    for (int i = 0; i < n; ++i) k[i] = dist == kDup ? (uint32_t)(g_rng() % 8) * 0x01010101u : dist == kLow16 ? 0x00120000u | (uint32_t)(g_rng() & 0xFFFF) : (uint32_t)g_rng();
    if (dist == kSorted || dist == kNearly) std::sort(k.begin(), k.end());
    if (dist == kReverse) std::sort(k.begin(), k.end(), [](uint32_t a, uint32_t b) { return a > b; });
    if (dist == kNearly && n > 1) for (int s = 0; s < std::max(1, n / 32); ++s) { const int i = (int)(g_rng() % (n - 1)); std::swap(k[i], k[i + 1]); }
    if (dist == kRuns) for (int r = 0; r < 8; ++r) std::sort(k.begin() + (int64_t)n * r / 8, k.begin() + (int64_t)n * (r + 1) / 8);
    for (int i = 0; i < n; ++i) { v[i].key = k[i]; v[i].b = (uint32_t)i; v[i].c = g_rng(); }   // payload = original position: exposes instability
}
struct SortCase { std::vector<Cmd> in, ref; int lo, n; };
static std::vector<SortCase> g_sc;
static PFN_CmdSort g_sortEntry;
static void make_sort_cases()
{
    static const int Ns[] = {0, 1, 2, 3, 6, 7, 8, 9, 16, 24, 25, 31, 63, 64, 65, 100, 192, 193, 256, 777, 1024, 4096, 5000, 8192};
    for (int n : Ns) for (int d = 0; d < kDist; ++d) for (int rep = 0; rep < (n <= 256 ? 60 : 6); ++rep) {
        SortCase c; c.lo = rep % 3 == 0 ? 0 : (int)(g_rng() % 5); c.n = n;
        c.in.resize((size_t)c.lo + n + 3);                             // guard entries on both sides
        for (auto& x : c.in) { x.key = 0xEEEEEEEEu; x.b = 1; x.c = g_rng(); }
        if (n) gen_cmds(&c.in[c.lo], n, d);
        c.ref = c.in;
        std::vector<Cmd> src = c.in;
        g_sortEntry(c.ref.data(), src.data(), c.lo, c.lo + n - 1);
        g_sc.push_back(std::move(c));
    }
}
static long long run_sort_cases(size_t step = 1)                       // through the entry; returns the number of wrong cases
{
    long long bad = 0;
    for (size_t k = 0; k < g_sc.size(); k += step) {
        const SortCase& c = g_sc[k];
        std::vector<Cmd> d = c.in, s = c.in;
        if (c.n <= 7) for (int i = 0; i < c.n; ++i) d[c.lo + i].c ^= c.n > 1 ? 0x55 : 0;   // up to 7 entries the original reads src only
        g_sortEntry(d.data(), s.data(), c.lo, c.lo + c.n - 1);
        bool ok = memcmp(d.data(), c.ref.data(), d.size() * sizeof(Cmd)) == 0;
        for (size_t g = 0; g < s.size(); ++g) if ((g < (size_t)c.lo || g >= (size_t)(c.lo + c.n)) && memcmp(&s[g], &c.in[g], 16)) ok = false;
        bad += !ok;
    }
    return bad;
}

// Context.GatherCommands(ctx, u32* count, u32 list, Cmd* out): list descriptor at ctx + 24 * (list + 1): first block,
// free slots +0x10, blocks +0x14; 16 KB blocks, next block at +0x3FF0. Uses out[0 .. 2 * blocks * 16 KB).
typedef Cmd* (*PFN_Gather)(uint8_t* ctx, uint32_t* count, uint32_t list, Cmd* out);
struct GatherCase { uint32_t blocks, n; std::vector<Cmd*> mem; std::vector<uint8_t> ref; uint32_t refCount; };
static std::vector<GatherCase> g_gc;
static PFN_Gather g_gather;
static const size_t kBlock = 0x4000;
static void gather_once(const GatherCase& c, std::vector<uint8_t>& out, uint32_t* count)
{
    alignas(16) uint8_t ctx[24 * 8] = {};
    const uint32_t list = 3;
    uint8_t* d = ctx + 24 * (list + 1);
    memcpy(d, &c.mem[0], 8);
    const uint32_t fr = c.blocks * 1024 - c.n; memcpy(d + 0x10, &fr, 4); memcpy(d + 0x14, &c.blocks, 4);
    out.assign(2 * c.blocks * kBlock, 0xA5);
    *count = 0xFFFFFFFFu;
    Cmd* r = g_gather(ctx, count, list, (Cmd*)out.data());
    if ((uint8_t*)r != out.data()) *count = 0xDEADu;
}
static void make_gather_cases()
{
    static const uint32_t Ns[] = {1, 2, 5, 7, 8, 9, 15, 16, 17, 33, 100, 130, 500, 1000, 1023, 1024, 1025, 1500, 2048, 2500, 5000, 9000};
    for (uint32_t n : Ns) for (int d = 0; d < kDist; ++d) {
        GatherCase c; c.n = n; c.blocks = (n + 1023) / 1024;
        std::vector<Cmd> e((size_t)c.blocks * 1024);
        gen_cmds(e.data(), (int)n, d);
        for (uint32_t b = 0; b < c.blocks; ++b) { Cmd* m = (Cmd*)_aligned_malloc(kBlock, 4096); memcpy(m, &e[(size_t)b * 1024], kBlock); c.mem.push_back(m); }
        for (uint32_t b = 0; b + 1 < c.blocks; ++b) memcpy((uint8_t*)c.mem[b] + 0x3FF0, &c.mem[b + 1], 8);   // the link is an entry like any other
        gather_once(c, c.ref, &c.refCount);
        g_gc.push_back(std::move(c));
    }
}
static long long run_gather_cases()
{
    long long bad = 0;
    for (const GatherCase& c : g_gc) {
        std::vector<uint8_t> out; uint32_t cnt;
        gather_once(c, out, &cnt);
        bad += cnt != c.refCount || cnt != c.n || out != c.ref;        // the whole output area, scratch half included
    }
    return bad;
}

// ================================================================ raytri
static kern::PFN_RayTri g_tri;
static PFN_RtLoop g_loop[2];                                           // entries: material loop, plain loop
struct LoopOut { uint32_t ret, n; uint64_t h; bool operator==(const LoopOut& o) const { return ret == o.ret && n == o.n && h == o.h; } };
static LoopOut g_lo;
static float g_best; static int g_mode; static float* g_ray; static const float** g_vref; static const float* g_vAlt; static const float* g_vAlt0;
static void cb_rec(void* f, const float* v0, const float* v1, const float* v2, const float* d, uint32_t i, float* n, float t, void* a7, int32_t* res)
{
    const bool alt = g_mode == 2 && *g_vref == g_vAlt0;                // deterministic: tracks whether L2 is currently bound
    uint32_t w[12] = {i, (uint32_t)(v0 - *g_vref), (uint32_t)(v1 - *g_vref), (uint32_t)(v2 - *g_vref), (uint32_t)alt, (uint32_t)*res, (uint32_t)(uintptr_t)a7, 0, 0, 0, 0, 0};
    memcpy(w + 7, n, 12); memcpy(w + 10, &t, 4); memcpy(w + 11, d, 4);
    g_lo.h = mix(g_lo.h, w, sizeof(w)); ++g_lo.n;
    if (t < g_best) { g_best = t; *res = (int32_t)i; }
    if (g_mode == 1 && (i % 3) == 0) { g_ray[0] = g_ray[0] * 0.75f + 0.1f; g_ray[2] = -g_ray[2]; }   // ray changed behind the loop's back
    if (g_mode == 2 && (i % 4) == 0) { const float* t2 = *g_vref; *g_vref = g_vAlt; g_vAlt = t2; }    // vertex array exchanged
}
static void* g_vtRec[2] = {nullptr, (void*)&cb_rec};
#ifndef VERIFY_EQUIVALENCE
static void cb_nop(void*, const float*, const float*, const float*, const float*, uint32_t i, float*, float, void*, int32_t* res) { *res = (int32_t)i; }
static void* g_vtNop[2] = {nullptr, (void*)&cb_nop};
#endif

// the same cases for the same seed, whatever code runs behind the entry
static uint64_t g_trisRun, g_cbRun;
static void run_loops(int which, int mx, int calls, std::vector<LoopOut>& out)
{
    g_rng.seed(0x7A11ull + which * 17 + mx);
    icmgen::Functor fn = {}; fn.vtbl = g_vtRec;
    out.clear(); g_trisRun = g_cbRun = 0;
    for (int it = 0; it < calls; ++it) {
        icmgen::Leaf L, L2;
        const int G = 1 + (int)(g_rng() % 8); const bool edge = it % 4 == 3;
        fn.mask = (it % 3) ? 0xFF00FF00FF00FF00ull : ~0ull; fn.val = (it % 5 == 0) ? (0x1200340056007800ull & fn.mask) : 0;
        static const int P[4] = {100, 60, 25, 0};
        const int pass = P[g_rng() % 4];
        if (it & 1) icmgen::make_grid(L, G, 0.75f, pass, fn.mask, fn.val, edge); else icmgen::make_soup(L, 1 + (int)(g_rng() % 70), pass, fn.mask, fn.val, edge);
        if (it % 50 == 0) L.count = 0;
        L2 = L; for (float& x : L2.v) x += U(-0.2f, 0.2f);
        float s[3] = {L.cx + U(-2, L.ext + 2), L.cy + U(4, 12) * ((g_rng() & 1) ? 1 : -1), L.cz + U(-2, L.ext + 2)}, d[3] = {L.cx + U(0, L.ext) - s[0], L.cy - s[1], L.cz + U(0, L.ext) - s[2]};
        const float l = 1 / sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); for (float& x : d) x *= l;
        if (edge) for (float& x : d) if (g_rng() % 12 == 0) x = icmgen::special((int)(g_rng() % 64));
        const float* vref = L.v.data(); g_vref = &vref; g_vAlt = L2.v.data(); g_vAlt0 = g_vAlt; g_ray = d; g_mode = it % 3; g_best = 1e30f; g_lo = {0, 0, 1469598103934665603ull};
        _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
        g_lo.ret = (uint32_t)g_loop[which](&fn, L.tris.data(), L.count, &vref, s, d, (void*)0x1234);
        _mm_setcsr(g_mx0);
        g_trisRun += L.count; g_cbRun += g_lo.n;
        if (g_mode == 2) g_lo.h = g_lo.h;                              // (which array is current at the end follows from the hits)
        out.push_back(g_lo);
    }
}
static long long diff(const std::vector<LoopOut>& a, const std::vector<LoopOut>& b)
{
    long long n = a.size() != b.size();
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) n += !(a[i] == b[i]);
    return n;
}

// one ray, one triangle: the loop must call back exactly when the original triangle test returns 1, with its n and t
struct TriCase { float s[3], d[3], v[3][3]; };
enum { kRand, kAim, kEdge, kEps, kDegen, kCol, kSpec, kSpec1, kKinds };
static const char* const kKn[] = {"random", "aimed (hits)", "edge/vertex (u,v=0,det)", "det ~ 0.001", "degenerate", "collinear/coplanar ray", "special values", "one NaN/Inf"};
static void cross(const float* a, const float* b, float* o) { o[0] = a[1] * b[2] - a[2] * b[1]; o[1] = a[2] * b[0] - a[0] * b[2]; o[2] = a[0] * b[1] - a[1] * b[0]; }
static void gen_tri(TriCase& c, int kind)
{
    const float cx = U(-300, 300), cy = U(-50, 50), cz = U(-300, 300);
    for (int k = 0; k < 3; ++k) { c.v[k][0] = cx + U(-2, 2); c.v[k][1] = cy + U(-2, 2); c.v[k][2] = cz + U(-2, 2); }
    c.s[0] = cx + U(-10, 10); c.s[1] = cy + U(-10, 10); c.s[2] = cz + U(-10, 10);
    float t[3] = {cx + U(-3, 3), cy + U(-3, 3), cz + U(-3, 3)};
    if (kind == kDegen) { const int q = (int)(g_rng() % 4); if (q < 3) memcpy(c.v[q], c.v[(q + 1) % 3], 12); else { const float k = U(-1, 2); for (int i = 0; i < 3; ++i) c.v[2][i] = c.v[0][i] + k * (c.v[1][i] - c.v[0][i]); } }
    if (kind == kAim || kind == kEdge || kind == kEps || kind == kSpec1) {
        float a = U(0, 1), b = U(0, 1); if (a + b > 1) { a = 1 - a; b = 1 - b; }
        if (kind == kEdge) { const int q = (int)(g_rng() % 6); if (q == 0) a = 0; else if (q == 1) b = 0; else if (q == 2) b = 1 - a; else if (q == 3) a = b = 0; else if (q == 4) { a = 1; b = 0; } else { a = 0; b = 1; } }
        if (kind == kEdge && (g_rng() & 1)) for (auto& v : c.v) for (float& x : v) x = roundf(x * 2) * 0.5f;   // grid vertices: exact zeros
        if (kind == kEdge && (g_rng() & 1)) for (float& x : c.s) x = roundf(x * 2) * 0.5f;
        for (int i = 0; i < 3; ++i) t[i] = c.v[0][i] + a * (c.v[1][i] - c.v[0][i]) + b * (c.v[2][i] - c.v[0][i]);
    }
    for (int i = 0; i < 3; ++i) c.d[i] = t[i] - c.s[i];
    if (kind == kCol) { const int q = (int)(g_rng() % 3); for (int i = 0; i < 3; ++i) c.d[i] = c.v[(q + 1) % 3][i] - c.v[q][i]; if (g_rng() & 1) memcpy(c.s, c.v[q], 12); }
    const float l = sqrtf(c.d[0] * c.d[0] + c.d[1] * c.d[1] + c.d[2] * c.d[2]);
    if (l > 0 && kind != kEdge) for (float& x : c.d) x /= l;
    float e1[3], e2[3], p[3]; for (int i = 0; i < 3; ++i) { e1[i] = c.v[1][i] - c.v[0][i]; e2[i] = c.v[2][i] - c.v[0][i]; }
    cross(c.d, e2, p); float det = p[0] * e1[0] + p[1] * e1[1] + p[2] * e1[2];
    if (det < 0 && (kind != kRand || (g_rng() & 1))) { for (int i = 0; i < 3; ++i) std::swap(c.v[1][i], c.v[2][i]); det = -det; }   // the test is one-sided
    if (kind == kEps && det > 0) { const float k = 0.001f / det * (1.0f + (float)((int)(g_rng() % 9) - 4) * 6e-8f); for (float& x : c.d) x *= k; }
    if (kind == kSpec) for (int q = 0; q < 15; ++q) if (g_rng() % 5 == 0) ((float*)&c)[q] = icmgen::special((int)(g_rng() % 64));
    if (kind == kSpec1) { static const uint32_t S[6] = {0x7FC00000u, 0xFFC00001u, 0x7FA00001u, 0x7F800000u, 0xFF800000u, 0x7F7FFFFFu}; ((float*)&c)[g_rng() % 15] = bf(S[g_rng() % 6]); }
}
struct OneHit { uint32_t n, bits[4]; bool same; };
static OneHit g_one;
static void cb_one(void*, const float*, const float*, const float*, const float*, uint32_t i, float* n, float t, void*, int32_t* res)
{
    uint32_t b[4]; memcpy(b, n, 12); memcpy(b + 3, &t, 4);
    if (g_one.n == 0) memcpy(g_one.bits, b, 16); else g_one.same &= memcmp(g_one.bits, b, 16) == 0;
    g_one.same &= i == g_one.n;
    ++g_one.n; *res = (int32_t)i;
}
static void test_decisions(int perKind)
{
    static void* vt[2] = {nullptr, (void*)&cb_one};
    icmgen::Functor fn = {}; fn.vtbl = vt; fn.mask = ~0ull; fn.val = 0;
    for (int kind = 0; kind < kKinds; ++kind) {
        long long falseRej = 0, extra = 0, other = 0, hits = 0, n = 0;
        for (int mx = 0; mx < 2; ++mx) for (int it = 0; it < perKind; ++it) {
            TriCase c; gen_tri(c, kind);
            const uint32_t count = 1 + (uint32_t)(it % 11);            // 1..4: 4 wide; 5..8: 8 wide; 9..11: both
            uint8_t tris[12 * 11];
            for (uint32_t i = 0; i < count; ++i) { uint8_t* r = tris + 12 * i; r[0] = 0; r[1] = 1; r[2] = 2; r[3] = 0xCC; memset(r + 4, 0x11, 8); }
            const float* vref = c.v[0];
            float rn[4] = {0, 0, 0, 0}, rt = 0;
            _mm_setcsr(mx ? (g_mx0 | kFtzDaz) : g_mx0);
            const bool h = g_tri(c.s, c.d, c.v[0], c.v[1], c.v[2], rn, &rt) != 0;
            g_one = {0, {}, true};
            const int32_t ret = (int32_t)g_loop[it & 1](&fn, tris, count, &vref, c.s, c.d, nullptr);
            _mm_setcsr(g_mx0);
            uint32_t b[4]; memcpy(b, rn, 12); memcpy(b + 3, &rt, 4);
            ++n; hits += h;
            falseRej += h && g_one.n < count; extra += !h && g_one.n > 0;
            other += h && (!g_one.same || memcmp(b, g_one.bits, 16) || ret != (int32_t)count - 1);
            other += !h && ret != -1;
        }
        report(!falseRej && !extra && !other, "decision %-24s %8lld calls x 1..11 lanes, hits %5.1f%%: false rejects %lld, extra hits %lld, n/t/order/return %lld", kKn[kind], n,
               100.0 * hits / n, falseRej, extra, other);
    }
}

// ================================================================ image checks
static std::vector<uint8_t> g_text0;
struct Change { uint32_t rva, len; };
static std::vector<Change> text_changes()
{
    std::vector<Change> r;
    const uint8_t* t = B + g_res.im.textRva;
    for (uint32_t i = 0; i < g_res.im.textSize; ++i) {
        if (t[i] == g_text0[i]) continue;
        const uint32_t rva = g_res.im.textRva + i;
        if (!r.empty() && rva - (r.back().rva + r.back().len) < 8) r.back().len = rva - r.back().rva + 1; else r.push_back({rva, 1});
    }
    return r;
}
static std::string changes_str(const std::vector<Change>& c)
{
    std::string s; char b[48];
    for (const Change& x : c) { snprintf(b, sizeof(b), "%s+0x%X (%u B)", s.empty() ? "" : ", ", x.rva, x.len); s += b; }
    return s.empty() ? "none" : s;
}
static uint32_t pdata_size(uint32_t fn)
{
    for (uint32_t i = 0; i < g_res.im.npdata; ++i) if (g_res.im.pdata[i].BeginAddress == fn) return g_res.im.pdata[i].EndAddress - fn;
    return 0;
}
static int calls_to(uint32_t fn, uint32_t len, uint32_t target)       // E8 rel32 scan that skips a match, like CrowdFix's lookup
{
    int n = 0;
    for (uint32_t i = 0; i + 5 <= len;) {
        if (B[fn + i] == 0xE8) { n += aob::rel32_target(g_res.im, fn + i) == target; i += 5; } else ++i;
    }
    return n;
}
static void test_crowdfix(const char* when)
{
    const uint32_t g = g_res.gather, sort = g_res.rva[aob::T_CMDSORT], gl = pdata_size(g);
    uint32_t sLo = 0, sHi = 0; aob::pdata_extent(g_res.im, sort, &sLo, &sHi);
    const uint32_t sl = sHi - sort;
    const bool same = memcmp(B + g, &g_text0[g - g_res.im.textRva], gl) == 0 &&
                      (feat_intact(F_CMDSORT) && memcmp(B + sort + 5, &g_text0[sort + 5 - g_res.im.textRva], sl - 5) == 0);
    report(gl == 539 && aob::pdata_primary(g_res.im, sort) == sort && same && calls_to(g, gl, sort) == 2 && calls_to(sort, sl, sort) == 2,
           "CrowdFix GatherUsedCommands (%s): GatherCommands unmodified, calls the sort twice; the sort's body unmodified, calls itself twice", when);
}

// ================================================================ cost (perf build, "time")
#ifndef VERIFY_EQUIVALENCE
static double now_ns() { LARGE_INTEGER f, q; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&q); return q.QuadPart * 1e9 / f.QuadPart; }
template <class F> static double best(F&& f, double per, int r = 9) { double b = 1e30; for (int i = 0; i < r; ++i) { const double t = now_ns(); f(); b = std::min(b, (now_ns() - t) / per); } return b; }
struct TimeRow { char name[64]; double ns; };
static std::vector<TimeRow> time_all()                                 // L2-resident pools; same seed = same data before and after the hooks
{
    std::vector<TimeRow> rows;
    g_rng.seed(0x71BEull);
    icmgen::Functor fn = {}; fn.vtbl = g_vtNop; fn.mask = 0xFFull; fn.val = 0;
    for (int pass : {100, 50}) for (int G : {1, 2, 3, 4, 8}) {
        const int per = 2 * G * G, nv = (G + 1) * (G + 1), bytes = nv * 12 + per * 12, K = std::max(8, (400 << 10) / bytes), RS = 16;
        std::vector<uint8_t> mem; std::vector<size_t> vo, to; std::vector<float> ray; uint64_t tested = 0;
        for (int k = 0; k < K; ++k) {
            icmgen::Leaf L; icmgen::make_grid(L, G, 1.0f, pass, fn.mask, fn.val, false);
            vo.push_back(mem.size()); mem.insert(mem.end(), (uint8_t*)L.v.data(), (uint8_t*)L.v.data() + (size_t)nv * 12);
            to.push_back(mem.size()); mem.insert(mem.end(), L.tris.begin(), L.tris.end());
            for (uint32_t i = 0; i < L.count; ++i) { uint64_t m; memcpy(&m, &L.tris[12 * (size_t)i + 4], 8); tested += (m & fn.mask) ? RS : 0; }
            for (int q = 0; q < RS; ++q) {                             // mostly misses, as in the game
                const float s[3] = {L.cx + U(-L.ext, 2 * L.ext), L.cy + U(1, 6) * ((g_rng() & 1) ? 1 : -1), L.cz + U(-L.ext, 2 * L.ext)};
                float d[3] = {U(-1, 1), (L.cy - s[1]) * 0.5f, U(-1, 1)}; const float l = 1 / sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
                for (float x : s) ray.push_back(x);
                for (float x : d) ray.push_back(x * l);
            }
        }
        volatile uint32_t sink = 0;
        TimeRow r; snprintf(r.name, sizeof(r.name), "ray loop, %3d triangles, %3d%% pass (ns/tri)", per, pass);
        r.ns = best([&] { uint32_t x = 0; for (int q = 0; q < RS; ++q) for (int k = 0; k < K; ++k) { const float* v = (const float*)&mem[vo[k]]; const float* y = &ray[((size_t)k * RS + q) * 6]; x += (uint32_t)g_loop[0](&fn, &mem[to[k]], per, &v, y, y + 3, nullptr); } sink = sink + x; },
                    (double)tested);
        rows.push_back(r);
    }
    for (int d : {(int)kSorted, (int)kNearly, (int)kRuns, (int)kRandom}) for (int n : {16, 64, 256, 1024}) {
        const int K = std::max(1, (int)((480 << 10) / (48ull * n)));
        std::vector<Cmd> M((size_t)K * n); for (int k = 0; k < K; ++k) gen_cmds(&M[(size_t)k * n], n, d);
        std::vector<Cmd> D(M.size()), S(M.size());
        static const char* const kDn[] = {"sorted", "reverse", "nearly sorted", "dup", "random", "8 sorted runs", "low16"};
        TimeRow r; snprintf(r.name, sizeof(r.name), "sort, %4d entries, %-13s (ns/call)", n, kDn[d]);
        double b = 1e30;
        for (int rep = 0; rep < std::max(9, 60 / K); ++rep) {
            memcpy(D.data(), M.data(), M.size() * 16); memcpy(S.data(), M.data(), M.size() * 16);
            const double t0 = now_ns(); for (int k = 0; k < K; ++k) g_sortEntry(&D[(size_t)k * n], &S[(size_t)k * n], 0, n - 1); b = std::min(b, (now_ns() - t0) / K);
        }
        r.ns = b; rows.push_back(r);
    }
    return rows;
}
#endif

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
    const char* exe = exe_kind(g_res.im.timeDateStamp, g_res.im.sizeOfImage);
    printf("o4 self-test (%s build, %s exe), image %p, avx2 %d\n", BUILD_KIND, exe, B, (int)avx2);
    if (!avx2) { printf("AVX2 required\n"); return 2; }
    [[maybe_unused]] bool timing = false;
    for (int i = 1; i < argc; ++i) timing |= _wcsicmp(argv[i], L"time") == 0;

    // the hit path normalises through a helper (call at RT_TRI+0x28F) whose fallback is a function-local static (0,1,0) that a
    // DONT_RESOLVE mapping never initialises: set it as the game's first use leaves it (the TLS epoch is primed already)
    {
        const uint32_t h = aob::rel32_target(g_res.im, g_res.rtTri + 0x28F);
        const uint32_t ax = aob::rip_target(g_res.im, h + 0xB5, 4, 8), ay = aob::rip_target(g_res.im, h + 0xC1, 4, 8), az = aob::rip_target(g_res.im, h + 0xCE, 4, 8);
        if (!h || !aob::data_ok(g_res.im, ax, 4, true) || !aob::data_ok(g_res.im, ay, 4, true) || !aob::data_ok(g_res.im, az, 4, true)) { printf("normalise helper not recognised\n"); return 2; }
        const float o = 0, i = 1; memcpy(B + ax, &o, 4); memcpy(B + ay, &i, 4); memcpy(B + az, &o, 4);
    }
    g_sortEntry = (PFN_CmdSort)(B + g_res.rva[aob::T_CMDSORT]);
    g_gather = (PFN_Gather)(B + g_res.gather);
    g_tri = (kern::PFN_RayTri)(B + g_res.rtTri);
    g_loop[0] = (PFN_RtLoop)(B + g_res.rtLoopMat); g_loop[1] = (PFN_RtLoop)(B + g_res.rtLoopAll);
    const uint8_t* text = B + g_res.im.textRva;
    g_text0.assign(text, text + g_res.im.textSize);

#ifndef VERIFY_EQUIVALENCE
    std::vector<TimeRow> t0;
    if (timing) { SetThreadAffinityMask(GetCurrentThread(), 1ull << 4); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); t0 = time_all(); }
#endif
    // ---- references from the untouched code
#ifdef VERIFY_EQUIVALENCE
    const int kLoops = 20000, kDecisions = 100000;
#else
    const int kLoops = 60000, kDecisions = 400000;
#endif
    make_sort_cases();
    make_gather_cases();
    std::vector<LoopOut> ref[2][2], got;
    uint64_t rtTris = 0, rtCbs = 0;
    for (int w = 0; w < 2; ++w) for (int mx = 0; mx < 2; ++mx) { run_loops(w, mx, kLoops, ref[w][mx]); rtTris += g_trisRun; rtCbs += g_cbRun; }
    { std::vector<LoopOut> again; run_loops(0, 0, kLoops, again); report(diff(ref[0][0], again) == 0, "harness: the same seed gives the same %d loop results", kLoops); }
    printf("  references: %zu sorts, %zu GatherCommands calls, 4 x %d loop calls (%llu triangles, %llu callbacks)\n", g_sc.size(), g_gc.size(), kLoops,
           (unsigned long long)rtTris, (unsigned long long)rtCbs);
    report(memcmp(text, g_text0.data(), g_text0.size()) == 0, "nothing installed yet: .text untouched");

    // ---- hooks
    printf("\n[hooks]\n");
    g_cfg.sst = 2; g_cfg.icm = 1; g_cfg.cmdSort = 1; g_cfg.rayTri = 1;
    g_feat[F_SST].requested = 2; g_feat[F_ICM].requested = g_feat[F_CMDSORT].requested = g_feat[F_RAYTRI].requested = 1;
    if (sst_v2_setup(B)) o_SST = (PFN_SST)install_hook(B, kHookSST, (void*)&hk_SST_v2);
    icm_setup(B, true);
    report(o_SST && o_ICM, "sst2 + icm hooks installed first, as in the DLL");
    const std::vector<Change> c0 = text_changes();
    // a loop that is not the ray loop (here: ICM itself, whose bytes are the same but for the call target) is refused
    const uint32_t keep = kHookRtMat.rva;
    kHookRtMat.rva = kHookICM.rva;
    report(!raytri_setup(B, true) && text_changes().size() == c0.size() && !g_feat[F_RAYTRI].installed, "raytri_setup pointed at IntersectCheckMaterial: refused, nothing written");
    kHookRtMat.rva = g_res.rva[aob::T_SST2];
    report(!raytri_setup(B, true) && text_changes().size() == c0.size() && !g_feat[F_RAYTRI].installed, "raytri_setup pointed at another function: refused, nothing written");
    kHookRtMat.rva = keep;
    report(!raytri_setup(B, false) && !cmdsort_setup(B, false) && text_changes().size() == c0.size(), "no AVX2: neither is installed");
    // second entry hook fails (stub page full): the first, already patched entry must run the original for good
    {
        const size_t used = g_stubUsed;
        g_stubUsed = kStubSize - 64;
        const bool r = raytri_setup(B, true);
        const std::vector<Change> c = text_changes();
        run_loops(0, 0, 2000, got); std::vector<LoopOut> head(ref[0][0].begin(), ref[0][0].begin() + 2000);
        report(!r && c.size() == c0.size() + 1 && !strcmp(feat_state(F_RAYTRI), "FAILED") && feature_set(F_RAYTRI, true) == 0 && diff(head, got) == 0,
               "half-installed raytri (2nd hook refused): reported FAILED, not switchable, the patched entry runs the original");
        patch_code(B + g_res.rtLoopMat, &g_text0[g_res.rtLoopMat - g_res.im.textRva], 7);
        FeatState& s = g_feat[F_RAYTRI]; s.nslot = s.npatch = 0; s.on = 0; o_RtMat = o_RtAll = nullptr;
        g_stubUsed = used;
    }
    const bool s1 = cmdsort_setup(B, avx2), s2 = raytri_setup(B, avx2);
    report(s1 && s2 && feat_intact(F_CMDSORT) && feat_intact(F_RAYTRI) && g_feat[F_CMDSORT].nslot == 1 && g_feat[F_RAYTRI].nslot == 2 && g_feat[F_CMDSORT].npatch == 1 && g_feat[F_RAYTRI].npatch == 2,
           "cmd_sort (1 entry) and raytri_batch (2 entries) installed, switchable, patch bytes registered");
    {
        std::vector<Change> c = text_changes(), extra;
        for (const Change& x : c) { bool old = false; for (const Change& y : c0) old |= x.rva == y.rva && x.len == y.len; if (!old) extra.push_back(x); }
        bool ok = extra.size() == 3;
        for (const Change& x : extra) {
            const uint32_t a[3] = {g_res.rva[aob::T_CMDSORT], g_res.rtLoopMat, g_res.rtLoopAll}; const uint32_t l[3] = {5, 7, 7};
            bool in = false; for (int i = 0; i < 3; ++i) in |= x.rva >= a[i] && x.rva + x.len <= a[i] + l[i];
            ok &= in;
        }
        report(ok, ".text bytes changed by the two features: %s", changes_str(extra).c_str());
        report(feat_intact(F_ICM) && g_res.rva[aob::T_ICM] != g_res.rtLoopMat, "IntersectCheckMaterial +0x%X keeps its own hook only (ray twin +0x%X)", g_res.rva[aob::T_ICM], g_res.rtLoopMat);
    }
    const size_t nc = text_changes().size();
    report(!cmdsort_setup(B, avx2) && !raytri_setup(B, avx2) && text_changes().size() == nc && feat_intact(F_CMDSORT) && feat_intact(F_RAYTRI) && g_feat[F_RAYTRI].nslot == 2,
           "a second setup refuses (entries no longer match): no double hook");
    o_CmdSort = (PFN_CmdSort)g_feat[F_CMDSORT].tramp[0]; o_RtMat = (PFN_RtLoop)g_feat[F_RAYTRI].tramp[0]; o_RtAll = (PFN_RtLoop)g_feat[F_RAYTRI].tramp[1];
    test_crowdfix("cmd_sort ON");
    {
        int callers = 0; const uint32_t sort = g_res.rva[aob::T_CMDSORT];
        for (uint32_t i = 0; i + 5 <= g_res.im.textSize; ++i) if (text[i] == 0xE8 && aob::rel32_target(g_res.im, g_res.im.textRva + i) == sort) ++callers;
        report(callers == 4, "callers of the sort in the whole .text: %d (2 in GatherCommands, 2 in the sort itself)", callers);
    }

    // ---- cmd_sort
    printf("\n[cmd_sort] entry +0x%X, GatherCommands +0x%X\n", g_res.rva[aob::T_CMDSORT], g_res.gather);
    long long bad = run_sort_cases();
    report(bad == 0, "hooked entry vs the untouched original: %zu sorts (all 16 bytes, guards, src outside the range), mismatches %lld", g_sc.size(), bad);
    bad = run_gather_cases();
    report(bad == 0, "Context.GatherCommands over synthetic lists (1..9000 commands, 1..9 blocks): %zu calls, whole output area, mismatches %lld", g_gc.size(), bad);
    {
        long long b = 0;                                               // CrowdFix's own call: both buffers filled, whole range
        for (size_t k = 0; k < g_sc.size(); k += 3) { const SortCase& c = g_sc[k]; if (c.lo) continue; std::vector<Cmd> d = c.in, s = c.in; g_sortEntry(d.data(), s.data(), 0, c.n - 1); b += memcmp(d.data(), c.ref.data(), d.size() * 16) != 0; }
        report(b == 0, "called as CrowdFix calls it (destination, scratch copy, 0, count - 1): mismatches %lld", b);
    }
#ifdef VERIFY_EQUIVALENCE
    show("cmdSort", g_vSort);
    report(g_vSort.mismatches.load() == 0 && g_vSort.verified.load() == g_vSort.calls.load() && g_vSort.ok.load() == g_vSort.calls.load() && g_vSort.calls.load() > 0,
           "verify: every top-level sort compared, 0 mismatches (the original's self-calls are not counted)");
    negative("cmd_sort (one payload bit)", g_vSort, 32, [&] { run_sort_cases(7); });
    {
        const long long m0 = g_vSort.mismatches.load();
        const SortCase* c = nullptr; for (const SortCase& x : g_sc) if (x.n == 100) { c = &x; break; }
        std::vector<Cmd> d = c->in, s = c->in; s[c->lo + 50].c ^= 1;
        g_sortEntry(d.data(), s.data(), c->lo, c->lo + c->n - 1);
        report(g_vSort.mismatches.load() == m0 + 1, "negative test: a caller whose two buffers differ is reported");
        g_vSort.mismatches = m0; g_verifyFail.store(false);
    }
    const long long sc0 = g_vSort.calls.load();
#endif
    report(feature_set(F_CMDSORT, false) == 1 && *g_feat[F_CMDSORT].slot[0] == g_feat[F_CMDSORT].tramp[0], "runtime OFF: entry -> trampoline");
    bad = run_sort_cases() + run_gather_cases();
    report(bad == 0
#ifdef VERIFY_EQUIVALENCE
           && g_vSort.calls.load() == sc0
#endif
           , "runtime OFF: original code incl. its recursion through the patched entry: mismatches %lld", bad);
    test_crowdfix("cmd_sort OFF");
    report(feature_set(F_CMDSORT, true) == 1 && *g_feat[F_CMDSORT].slot[0] == g_feat[F_CMDSORT].detour[0], "runtime ON again");
    {
        HANDLE lg = g_log; g_log = INVALID_HANDLE_VALUE;               // no log line per switch
        std::atomic<bool> stop{false}; std::atomic<long long> sw{0};
        std::thread t([&] { bool on = false; while (!stop.load()) { feature_set(F_CMDSORT, on); on = !on; ++sw; for (int i = 0; i < 200; ++i) _mm_pause(); } });
        long long b = 0, n = 0;
        for (int r = 0; r < 4; ++r) { b += run_sort_cases(); b += run_gather_cases(); n += g_sc.size() + g_gc.size(); }
        stop = true; t.join(); g_log = lg;
        feature_set(F_CMDSORT, true);
        report(b == 0 && sw.load() > 1000, "switched by another thread while sorting (also inside the original's recursion): %lld sorts, %lld switches, mismatches %lld", n, sw.load(), b);
    }

    // ---- raytri
    printf("\n[raytri] loops +0x%X (material filter) / +0x%X, triangle test +0x%X\n", g_res.rtLoopMat, g_res.rtLoopAll, g_res.rtTri);
    test_decisions(kDecisions);
    for (int w = 0; w < 2; ++w) for (int mx = 0; mx < 2; ++mx) {
        run_loops(w, mx, kLoops, got);
        const long long d = diff(ref[w][mx], got);
        report(d == 0, "%-13s loop, MXCSR %-7s: %d calls, %llu triangles, %llu callbacks (args, order, result), mismatches %lld", w ? "plain" : "material", kMxN[mx], kLoops,
               (unsigned long long)g_trisRun, (unsigned long long)g_cbRun, d);
    }
#ifdef VERIFY_EQUIVALENCE
    show("raytri", g_vRt);
    report(g_vRt.mismatches.load() == 0 && g_vRt.verified.load() == g_vRt.calls.load() && g_vRt.ok.load() == g_vRt.calls.load() && g_vRt.calls.load() > 0,
           "verify: every loop call compared (hit list, normals, t, result), 0 mismatches");
    negative("raytri (hit list)", g_vRt, 64, [&] { run_loops(0, 0, 300, got); });
    {
        const long long m0 = g_vRt.mismatches.load();                  // a wrong decision: the kernel's "survivor" test replaced by one that loses hits
        const kern::PFN_RayTri real = g_rtTri;
        g_rtTri = [](const float*, const float*, const float*, const float*, const float*, float*, float*) -> char { return 0; };
        run_loops(1, 0, 300, got);
        g_rtTri = real;
        report(g_vRt.mismatches.load() > m0, "negative test: lost hits are reported (%lld)", g_vRt.mismatches.load() - m0);
        g_vRt.mismatches = m0; g_verifyFail.store(false);
    }
    const long long rc0 = g_vRt.calls.load();
#endif
    report(feature_set(F_RAYTRI, false) == 1 && *g_feat[F_RAYTRI].slot[0] == g_feat[F_RAYTRI].tramp[0] && *g_feat[F_RAYTRI].slot[1] == g_feat[F_RAYTRI].tramp[1],
           "runtime OFF: both entries -> trampolines");
    bad = 0;
    for (int w = 0; w < 2; ++w) for (int mx = 0; mx < 2; ++mx) { run_loops(w, mx, kLoops / 4, got); std::vector<LoopOut> h(ref[w][mx].begin(), ref[w][mx].begin() + kLoops / 4); bad += diff(h, got); }
    report(bad == 0
#ifdef VERIFY_EQUIVALENCE
           && g_vRt.calls.load() == rc0
#endif
           , "runtime OFF: both loops run the original: mismatches %lld", bad);
    report(feature_set(F_RAYTRI, true) == 1 && *g_feat[F_RAYTRI].slot[0] == g_feat[F_RAYTRI].detour[0] && *g_feat[F_RAYTRI].slot[1] == g_feat[F_RAYTRI].detour[1], "runtime ON again: both entries");
    {
        HANDLE lg = g_log; g_log = INVALID_HANDLE_VALUE;
        std::atomic<bool> stop{false}; std::atomic<long long> sw{0};
        std::thread t([&] { bool on = false; while (!stop.load()) { feature_set(F_RAYTRI, on); on = !on; ++sw; for (int i = 0; i < 200; ++i) _mm_pause(); } });
        long long b = 0;
        for (int w = 0; w < 2; ++w) { run_loops(w, 0, kLoops, got); b += diff(ref[w][0], got); }
        stop = true; t.join(); g_log = lg;
        feature_set(F_RAYTRI, true);
        report(b == 0 && sw.load() > 1000, "switched by another thread while the loops run: %d calls, %lld switches, mismatches %lld", 2 * kLoops, sw.load(), b);
    }

    // ---- integrity / status
    printf("\n[integrity]\n");
    {
        const uint32_t e = g_res.rtLoopAll; uint8_t keepB = B[e + 2], x = (uint8_t)(keepB ^ 0x5A);
        patch_code(B + e + 2, &x, 1);
        const bool ow = !strcmp(feat_state(F_RAYTRI), "OVERWRITTEN") && !strcmp(feat_state(F_CMDSORT), "ON");
        patch_code(B + e + 2, &keepB, 1);
        report(ow && !strcmp(feat_state(F_RAYTRI), "ON"), "another mod rewriting the second raytri entry -> raytri OVERWRITTEN only; restored -> ON");
    }
    char st[8192]; status_json(st, sizeof(st));
    char wantRes[32]; snprintf(wantRes, sizeof(wantRes), "\"resolved\": %d", (int)aob::T_COUNT);
    report(strstr(st, "\"key\": \"cmd_sort\", \"state\": \"ON\"") && strstr(st, "\"key\": \"raytri_batch\", \"state\": \"ON\"") && strstr(st, wantRes) &&
               feature_index("cmd_sort") == F_CMDSORT && feature_index("raytri_batch") == F_RAYTRI, "status json / swiftcast_set_feature keys (%d resolved, %zu bytes)", (int)aob::T_COUNT, strlen(st));
    printf("  near stub page: %zu of %zu bytes used\n", g_stubUsed, kStubSize);
#ifdef VERIFY_EQUIVALENCE
    report(fin_mismatches() == 0, "verify mismatches (negative tests excluded): %lld", fin_mismatches());
#else
    if (timing) {
        const std::vector<TimeRow> t1 = time_all();
        printf("\n[cost] untouched original vs hooked entry, pool in L2, pinned to core 4, best of 9\n");
        for (size_t i = 0; i < t0.size(); ++i) printf("  %-48s %9.2f -> %9.2f  %5.2fx\n", t0[i].name, t0[i].ns, t1[i].ns, t0[i].ns / t1[i].ns);
    }
#endif
    if (GetEnvironmentVariableW(L"SWIFTCAST_SELFTEST_JSON_DIR", g_cfg.logDir, MAX_PATH)) write_result_json(true);
    printf("o4 self-test (%s, %s exe): %s (%d failed checks)\n", BUILD_KIND, exe, g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
