// icm_probe.cpp - offline kernel / sequence / cost check for the ICM caller-side batch prefilter (src/icm_batch.h). No game run.
//
// Maps the stock ffxiv_dx11.exe (DONT_RESOLVE, like sst_xz_probe) and calls the ORIGINAL
// RayIntersectFunctor.IntersectCheckMaterial (0x14213AA80) and kern::icm_batched on the same inputs.
//   1. Kernel: every lane of xz_reject4 vs the original SST's "returned 0 before writing any output" (sentinels),
//      natural / grid-mesh / edge (NaN, Inf, denormal, +-0, axis-parallel sweeps) inputs, default and FTZ|DAZ MXCSR.
//      Also checks that every SST hit writes n[0..2] and t (so the uninitialised t of ICM never reaches a callback).
//   2. ICM: a recording functor (vtbl[1] = recorder -> the game's own callback 0x14213BEB0, so result / bestT /
//      minDot evolve as in game). The full callback sequence (vertex pointers, d, index, n bits, t bits, running
//      result and bestT), the return value and the final bestT / minDot must be identical.
//   3. Cost per triangle on grid-mesh leaves, with the real delegate thunk 0x14213BB90 -> 0x14213BEB0:
//      original ICM + original SST | original ICM + SST v2 (ICM's call to SST re-pointed to the v2 shape, as the
//      DLL ships it) | batched ICM + original SST.
// Exit code 0 = no mismatch.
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
#include "../src/icm_batch.h"
#include "icm_gen.h"
using namespace icmgen;

__declspec(thread) static char g_tlsPad[0x40000];
static uint8_t* g_base;
static const uint64_t kImageBase = 0x140000000ull;
template <class T> static T at(uint64_t va) { return (T)(g_base + (va - kImageBase)); }
typedef char (*PFN_SST)(const float*, const float*, const float*, const float*, const float*, float*, float*);
typedef uint32_t (*PFN_ICM)(void*, const uint8_t*, uint32_t, const float* const*, const float*, const float*, void*);
static PFN_SST o_SST;
static PFN_ICM o_ICM;
static kern::PFN_IcmCb g_realCb;      // 0x14213BEB0 (query cases 1/5: closest hit with normal tie-break)
static void* g_realThunk;             // 0x14213BB90 (vtbl[1] of the swept-sphere functor: jmp [f+0x40], this += [f+0x48])
static kern::SstXzConst g_xz;


static bool setup(const wchar_t* exe)
{
    g_base = (uint8_t*)LoadLibraryExW(exe, nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!g_base) { printf("LoadLibraryEx failed: %lu\n", GetLastError()); return false; }
    auto nt = (IMAGE_NT_HEADERS64*)(g_base + ((IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    if (nt->FileHeader.TimeDateStamp != 0x6B06A7AFu || nt->OptionalHeader.SizeOfImage != 0x3946000u) { printf("unexpected build\n"); return false; }
    uint8_t* block = ((uint8_t**)__readgsqword(0x58))[0];
    uint8_t* epoch = block + 0x203C0;
    if (epoch < (uint8_t*)g_tlsPad || epoch + 4 > (uint8_t*)g_tlsPad + sizeof(g_tlsPad)) { printf("TLS pad does not cover +0x203C0\n"); return false; }
    *(int*)epoch = INT_MAX;
    const float upStatic[3] = {0.0f, 1.0f, 0.0f};
    memcpy(at<float*>(0x142BC2CC8), upStatic, 12);
    o_SST = at<PFN_SST>(0x141DCA8D0);
    o_ICM = at<PFN_ICM>(0x14213AA80);
    g_realCb = at<kern::PFN_IcmCb>(0x14213BEB0);
    g_realThunk = at<void*>(0x14213BB90);
    // the ICM body this prototype replaces, byte for byte up to its SST call (guards against a different build)
    static const uint8_t head[] = {0x48, 0x8b, 0xc4, 0x4c, 0x89, 0x48, 0x20, 0x44, 0x89, 0x40, 0x18, 0x55, 0x56, 0x57};
    static const uint8_t call[] = {0xe8, 0x6d, 0xfd, 0xc8, 0xff, 0x84, 0xc0, 0x74, 0x4b};
    if (memcmp(at<uint8_t*>(0x14213AA80), head, sizeof(head)) || memcmp(at<uint8_t*>(0x14213AB5E), call, sizeof(call))) {
        printf("ICM bytes differ\n"); return false;
    }
    uint32_t one, eps, big;
    memcpy(&one, at<void*>(0x1421E5D08), 4); memcpy(&eps, at<void*>(0x14228C930), 4); memcpy(&big, at<void*>(0x14220AAD0), 4);
    if (one != kern::kSstXzOneBits || eps != kern::kSstXzEpsBits || big != kern::kSstXzBigBits) { printf("X/Z constants differ\n"); return false; }
    g_xz = kern::sst_xz_const(bf(one), bf(eps), bf(big));
    return true;
}


// ---------------------------------------------------------------- 1. kernel check
static const uint32_t kSentinel = 0x7FA0BEEFu;
static long long g_mism, g_hitNoWrite;
static int orig_xz(const float* s, const float* d, const float* a, const float* b, const float* c)
{
    alignas(16) float n[4] = {bf(kSentinel), bf(kSentinel), bf(kSentinel), 0}, t[4] = {bf(kSentinel), 0, 0, 0};
    const char r = o_SST(s, d, a, b, c, n, t);
    const bool untouched = fb(n[0]) == kSentinel && fb(n[1]) == kSentinel && fb(n[2]) == kSentinel && fb(t[0]) == kSentinel;
    if (r && (fb(n[0]) == kSentinel || fb(n[1]) == kSentinel || fb(n[2]) == kSentinel || fb(t[0]) == kSentinel)) ++g_hitNoWrite;
    return (r == 0 && untouched) ? 1 : 0;
}
static void kernel_check(const char* name, int calls, bool grid, bool edge)
{
    long long lanes = 0, rej = 0, mism = 0;
    Leaf L;
    for (int c = 0; c < calls; ++c) {
        if (c % 16 == 0) { if (grid) make_grid(L, 4 + (int)(g_rng() % 5), U(0.3f, 4.0f), 100, ~0ull, 0, edge); else make_soup(L, 64, 100, ~0ull, 0, edge); }
        const Sweep w = sweep_for(L, edge);
        kern::XzBatch xb;
        kern::xz_batch_setup(g_xz, w.s, w.d, xb);
        for (uint32_t i = 0; i + 4 <= L.count; i += 4) {
            const float* P[4][3];
            for (int j = 0; j < 4; ++j) { const uint8_t* r = &L.tris[(size_t)(i + j) * 12]; for (int q = 0; q < 3; ++q) P[j][q] = L.vb + 3 * (size_t)r[q]; }
            const int m = kern::xz_reject4(xb,
                _mm_setr_ps(P[0][0][0], P[1][0][0], P[2][0][0], P[3][0][0]), _mm_setr_ps(P[0][0][2], P[1][0][2], P[2][0][2], P[3][0][2]),
                _mm_setr_ps(P[0][1][0], P[1][1][0], P[2][1][0], P[3][1][0]), _mm_setr_ps(P[0][1][2], P[1][1][2], P[2][1][2], P[3][1][2]),
                _mm_setr_ps(P[0][2][0], P[1][2][0], P[2][2][0], P[3][2][0]), _mm_setr_ps(P[0][2][2], P[1][2][2], P[2][2][2], P[3][2][2]));
            for (int j = 0; j < 4; ++j) {
                const int o = orig_xz(w.s, w.d, P[j][0], P[j][1], P[j][2]);
                const int p = (m >> j) & 1;
                const int sc = kern::sst_xz_reject(g_xz, w.s, w.d, P[j][0], P[j][1], P[j][2]) ? 1 : 0;
                ++lanes; rej += o;
                if ((o != p || sc != p) && mism++ < 8)
                    printf("  MISMATCH %s orig=%d batch=%d scalar=%d s=(%08x %08x r %08x) d=(%08x %08x) a=(%08x %08x) b=(%08x %08x) c=(%08x %08x)\n",
                           name, o, p, sc, fb(w.s[0]), fb(w.s[2]), fb(w.s[3]), fb(w.d[0]), fb(w.d[2]), fb(P[j][0][0]), fb(P[j][0][2]),
                           fb(P[j][1][0]), fb(P[j][1][2]), fb(P[j][2][0]), fb(P[j][2][2]));
            }
        }
    }
    g_mism += mism;
    printf("  %-30s %9lld lanes, original X/Z-rejects %5.1f%%, mismatches %lld\n", name, lanes, 100.0 * rej / std::max(1ll, lanes), mism);
}

// ---------------------------------------------------------------- 2. ICM sequence check
static std::vector<Rec>* g_rec;
static void recorder(void* f, const float* v0, const float* v1, const float* v2, const float* d, uint32_t idx, float* n, float t, void* a7, int32_t* res)
{
    g_rec->push_back({v0, v1, v2, d, idx, fb(n[0]), fb(n[1]), fb(n[2]), fb(t), (uint32_t)*res, fb(*(float*)a7), 0u});
    g_realCb(f, v0, v1, v2, d, idx, n, t, a7, res);
}
static void* g_recVt[4];
static void* g_realVt[4];

static long long g_seqMism, g_calls, g_cbs, g_tris;
static void icm_check(const char* name, int calls, bool grid, bool edge, int passPct, bool valMode)
{
    long long mism = 0, cbs = 0, tris = 0;
    std::vector<Rec> ra, rb;
    Leaf L;
    for (int c = 0; c < calls; ++c) {
        const uint64_t mask = valMode ? 0x00000000FFFF00F0ull : ~0ull, val = valMode ? 0x0000000012340030ull : 0;
        if (c % 8 == 0) { if (grid) make_grid(L, 2 + (int)(g_rng() % 9), U(0.3f, 4.0f), passPct, mask, val, edge); else make_soup(L, 1 + (int)(g_rng() % 85), passPct, mask, val, edge); }
        const uint32_t count = (c % 37 == 0) ? 0 : (uint32_t)(1 + g_rng() % L.count);       // also partial and empty lists
        const Sweep w = sweep_for(L, edge);
        Functor fa = {}, fbx = {};
        fa.vtbl = g_recVt; fa.mask = mask; fa.val = val; fa.minDot = U(-1, 1); fbx = fa;
        float bestA = (g_rng() & 1) ? FLT_MAX : U(0, 1.5f), bestB = bestA;
        const float* vref = L.vb;
        ra.clear(); rb.clear();
        g_rec = &ra; const uint32_t retA = o_ICM(&fa, L.tris.data(), count, &vref, w.s, w.d, &bestA);
        g_rec = &rb; const uint32_t retB = kern::icm_batched(&fbx, L.tris.data(), count, &vref, w.s, w.d, &bestB, o_SST, g_xz);
        bool same = retA == retB && fb(bestA) == fb(bestB) && fb(fa.minDot) == fb(fbx.minDot) && ra.size() == rb.size();
        for (size_t i = 0; same && i < ra.size(); ++i) same = memcmp(&ra[i], &rb[i], sizeof(Rec)) == 0;
        cbs += (long long)ra.size(); tris += count;
        if (!same && mism++ < 5)
            printf("  MISMATCH %s call %d: ret %u/%u best %08x/%08x minDot %08x/%08x callbacks %zu/%zu\n", name, c, retA, retB, fb(bestA), fb(bestB),
                   fb(fa.minDot), fb(fbx.minDot), ra.size(), rb.size());
    }
    g_seqMism += mism; g_calls += calls; g_cbs += cbs; g_tris += tris;
    printf("  %-30s %7d calls, %9lld triangles, %7lld callbacks, sequence mismatches %lld\n", name, calls, tris, cbs, mism);
}

// ---------------------------------------------------------------- 3. cost
static uint8_t* alloc_near(uint8_t* base)
{
    for (uintptr_t a = ((uintptr_t)base & ~0xFFFFull) - 0x10000; a > (uintptr_t)base - 0x7FF00000ull; a -= 0x10000)
        if (void* p = VirtualAlloc((void*)a, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)) return (uint8_t*)p;
    return nullptr;
}
__declspec(noinline) static char v2_SST(const float* s, const float* d, const float* a, const float* b, const float* c, float* n, float* t)
{
    if (kern::sst_xz_reject(g_xz, s, d, a, b, c)) return 0;
    return o_SST(s, d, a, b, c, n, t);
}
// re-point ICM's "call SST" (0x14213AB5E) to a relay -> v2_SST, or back to the original
static uint8_t* g_relay;
static void set_icm_sst(bool v2)
{
    uint8_t* site = at<uint8_t*>(0x14213AB5E);
    const uint8_t* target = v2 ? g_relay : (uint8_t*)o_SST;
    const int32_t rel = (int32_t)((intptr_t)target - (intptr_t)(site + 5));
    DWORD old; VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &old);
    memcpy(site + 1, &rel, 4);
    VirtualProtect(site, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
}

struct Call { const Leaf* L; Sweep w; };
static uint32_t g_sink;
static double time_icm(int impl, const std::vector<Call>& calls, int reps, double* nsPerTri)
{
    LARGE_INTEGER fq, q0, q1; QueryPerformanceFrequency(&fq);
    Functor f = {};
    f.vtbl = g_realVt; f.mask = ~0ull; f.val = 0; f.fn40 = (void*)g_realCb; f.off48 = 0;
    double best = 1e30;
    long long tri = 0;
    for (const Call& c : calls) tri += c.L->count;
    set_icm_sst(impl == 1);
    for (int pass = 0; pass < 5; ++pass) {
        QueryPerformanceCounter(&q0);
        for (int r = 0; r < reps; ++r)
            for (const Call& c : calls) {
                float bestT = FLT_MAX; f.minDot = 1.0f;
                const float* vref = c.L->vb;
                g_sink += impl == 2 ? kern::icm_batched(&f, c.L->tris.data(), c.L->count, &vref, c.w.s, c.w.d, &bestT, o_SST, g_xz)
                                    : o_ICM(&f, c.L->tris.data(), c.L->count, &vref, c.w.s, c.w.d, &bestT);
            }
        QueryPerformanceCounter(&q1);
        best = std::min(best, (double)(q1.QuadPart - q0.QuadPart) * 1e9 / fq.QuadPart / reps);
    }
    set_icm_sst(false);
    *nsPerTri = best / (double)tri;
    return best / (double)calls.size();
}
static void cost_row(const char* name, int G, float hLo, float hHi, int passPct, int nLeaves, bool outside = false)
{
    std::vector<Leaf> leaves(nLeaves);
    for (Leaf& L : leaves) make_grid(L, G, U(hLo, hHi), passPct, ~0ull, 0, false);
    std::vector<Call> calls;
    for (const Leaf& L : leaves) for (int k = 0; k < 4; ++k) calls.push_back({&L, outside ? sweep_outside(L) : sweep_for(L, false)});
    long long filt = 0, xzr = 0, hits = 0;
    for (const Call& c : calls) {
        for (uint32_t i = 0; i < c.L->count; ++i) {
            const uint8_t* r = &c.L->tris[(size_t)i * 12];
            uint64_t m; memcpy(&m, r + 4, 8);
            if (!m) continue;
            ++filt;
            const float *a = c.L->vb + 3 * r[0], *b = c.L->vb + 3 * r[1], *cc = c.L->vb + 3 * r[2];
            if (kern::sst_xz_reject(g_xz, c.w.s, c.w.d, a, b, cc)) { ++xzr; continue; }
            alignas(16) float n[4], t[4];
            hits += o_SST(c.w.s, c.w.d, a, b, cc, n, t) != 0;
        }
    }
    long long tri = 0; for (const Call& c : calls) tri += c.L->count;
    const int reps = (int)(3000000 / std::max(1ll, tri)) + 1;
    double p0, p1, p2;
    time_icm(0, calls, reps, &p0);
    time_icm(1, calls, reps, &p1);
    time_icm(2, calls, reps, &p2);
    // saving of batched over the v2 hook, per X/Z-rejected triangle (survivors cost the same in both)
    const double savePerRej = (p1 - p2) * (double)tri / std::max(1ll, xzr);
    printf("  %-30s %4u %6.1f%% %6.1f%% %5.2f | %7.2f %7.2f %7.2f | %5.2fx %5.2fx | %5.2f\n", name, calls[0].L->count, 100.0 * filt / tri,
           100.0 * xzr / std::max(1ll, filt), (double)hits / calls.size(), p0, p1, p2, p2 / p0, p2 / p1, savePerRej);
}

int main(int argc, char** argv)
{
    const bool skipCheck = argc > 1 && !strcmp(argv[1], "skip");
    if (!setup(L"C:\\FFXIV EVERCOLD BENCH\\game\\ffxiv_dx11.exe")) return 2;
    g_recVt[0] = nullptr; g_recVt[1] = (void*)&recorder;
    g_realVt[0] = nullptr; g_realVt[1] = g_realThunk;
    g_relay = alloc_near(g_base);
    if (!g_relay) { printf("no near memory for the relay\n"); return 2; }
    g_relay[0] = 0xFF; g_relay[1] = 0x25; memset(g_relay + 2, 0, 4); void* tgt = (void*)&v2_SST; memcpy(g_relay + 6, &tgt, 8);
    FlushInstructionCache(GetCurrentProcess(), g_relay, 14);
    SetThreadAffinityMask(GetCurrentThread(), 1ull << 4);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    const unsigned mx = _mm_getcsr();
    for (int mode = 0; mode < (skipCheck ? 0 : 2); ++mode) {
        _mm_setcsr(mode ? (mx | 0x8040) : mx);
        printf("MXCSR %s\n 1. batch X/Z kernel vs original SST decision (and vs the scalar replica):\n", mode ? "FTZ|DAZ" : "default");
        kernel_check("grid mesh", 60000, true, false);
        kernel_check("soup (sst_xz_probe-like)", 30000, false, false);
        kernel_check("grid mesh, edge values", 60000, true, true);
        kernel_check("soup, edge values", 30000, false, true);
        printf(" 2. ICM: original vs batched, full callback sequence:\n");
        icm_check("grid, all pass", 40000, true, false, 100, false);
        icm_check("grid, 60% pass, val mode", 40000, true, false, 60, true);
        icm_check("soup, 80% pass", 40000, false, false, 80, false);
        icm_check("grid, edge values", 40000, true, true, 90, false);
        icm_check("soup, edge values, val mode", 40000, false, true, 70, true);
    }
    _mm_setcsr(mx);
    if (!skipCheck)
        printf("SST hits that left n or t unwritten: %lld (must be 0: ICM's uninitialised t never reaches a callback)\n", g_hitNoWrite);

    printf("cost per triangle (best of 5, ns), grid-mesh leaves, real callback path 0x14213BB90 -> 0x14213BEB0:\n");
    printf("  %-30s %4s %7s %7s %5s | %7s %7s %7s | %6s %6s | %s\n", "leaf set", "tris", "filter", "X/Z rej", "hits", "orig", "v2 hook", "batched",
           "b/orig", "b/v2", "saved vs v2 per X/Z-rejected tri (ns)");
    cost_row("8x8 cells, h 0.5-1 m", 8, 0.5f, 1.0f, 100, 96);
    cost_row("8x8 cells, h 1-2 m", 8, 1.0f, 2.0f, 100, 96);
    cost_row("8x8 cells, h 2-4 m", 8, 2.0f, 4.0f, 100, 96);
    cost_row("8x8 cells, h 4-8 m", 8, 4.0f, 8.0f, 100, 96);
    cost_row("4x4 cells, h 1-2 m", 4, 1.0f, 2.0f, 100, 256);
    cost_row("4x4 cells, h 0.25-0.5 m", 4, 0.25f, 0.5f, 100, 256);
    cost_row("8x8 cells, h 1-2 m, 60% pass", 8, 1.0f, 2.0f, 60, 96);
    cost_row("8x8, sweep outside leaf", 8, 0.5f, 2.0f, 100, 96, true);
    cost_row("4x4, sweep outside leaf", 4, 0.5f, 2.0f, 100, 256, true);
    cost_row("2x2, sweep outside leaf", 2, 0.5f, 2.0f, 100, 1024, true);
    cost_row("8x8, outside, 60% pass", 8, 0.5f, 2.0f, 60, 96, true);
    g_fixedRot = true;
    cost_row("8x8 h 1-2 m, fixed vtx order", 8, 1.0f, 2.0f, 100, 96);
    cost_row("8x8 outside, fixed vtx order", 8, 0.5f, 2.0f, 100, 96, true);
    g_fixedRot = false;
    const bool fail = g_mism || g_seqMism || g_hitNoWrite;
    printf("result: %s (kernel mismatches %lld, ICM sequence mismatches %lld, hits without output write %lld)\n", fail ? "FAIL" : "PASS", g_mism, g_seqMism,
           g_hitNoWrite);
    return fail ? 1 : 0;
}
