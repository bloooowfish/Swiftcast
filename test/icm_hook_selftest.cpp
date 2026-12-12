// icm_hook_selftest.cpp - the SHIPPED (perf build) IntersectCheckMaterial detour, offline. No game run.
// Installs the real hook engine of swiftcast.cpp on a DONT_RESOLVE mapping of the stock exe:
//   ICM 0x14213AA80 -> jmp rel32 -> relay -> hk_ICM -> kern::icm_batched -> survivors call SST
// and compares every call with the ORIGINAL ICM (its trampoline) on the same inputs:
//   * recorder functor: vtbl[1] = the game's delegate thunk 0x14213BB90, [f+0x40] = a recorder that forwards to one of
//     the four game callbacks (0x14213BE80 / BEB0 / BD30 / BDA0, rotated per leaf). The full callback sequence (vertex
//     pointers, d, triangle index, n bits, t bits, running result and bestT), the return value and the final bestT /
//     minDot must be identical;
//   * game functor: [f+0x40] = the game callback itself (exactly what the game passes) - return / bestT / minDot;
//   * functors outside the analysed family (callback directly in vtbl[1], or an unlisted [f+0x40]) must take the
//     original path: identical results and one fallback per call.
// Phase 1: SST not hooked (survivors call the original SST). Phase 2: SST v2 hooked as shipped (survivors call the SST
// trampoline; the original ICM's own SST call goes through hk_SST_v2 = the F_Flip_K2 configuration).
// Both phases run with the default MXCSR and with FTZ|DAZ. Finally a cost comparison K2 vs K3 through the real entry.
// Exit code 0 = PASS.
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include "icm_gen.h"
#include <float.h>
using namespace icmgen;

__declspec(thread) static char g_tlsPad[0x40000];

static uint8_t* g_base;
static PFN_ICM g_entry;                 // the hooked entry point (base + 0x213AA80)
static kern::PFN_IcmCb g_gameCb[4];
static kern::PFN_IcmCb g_fwd;
static std::vector<Rec>* g_rec;
static void recorder(void* f, const float* v0, const float* v1, const float* v2, const float* d, uint32_t idx, float* n, float t, void* a7, int32_t* res)
{
    g_rec->push_back({v0, v1, v2, d, idx, fb(n[0]), fb(n[1]), fb(n[2]), fb(t), (uint32_t)*res, fb(*(float*)a7), 0u});
    g_fwd(f, v0, v1, v2, d, idx, n, t, a7, res);
}
// a different function (not folded with recorder): not in the accepted set -> fallback
static void recorder_unlisted(void* f, const float* v0, const float* v1, const float* v2, const float* d, uint32_t idx, float* n, float t, void* a7,
                              int32_t* res)
{
    g_rec->push_back({v0, v1, v2, d, idx, fb(n[0]), fb(n[1]), fb(n[2]), fb(t), (uint32_t)*res, fb(*(float*)a7), 1u});
    g_fwd(f, v0, v1, v2, d, idx, n, t, a7, res);
}
static void* g_thunkVt[4];
static void* g_directVt[4];
// [f+0x30] = the collider's transform (read by GetTrianglePlaneNormalY 0x14213B4B0 from callback 0x14213BD30: rotation
// rows at +0x00/+0x10/+0x20, translation at +0x30), [f+0x38] = that callback's slope threshold
alignas(16) static float g_xform[16] = {0.8660254f, 0.0f, -0.5f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.5f, 0.0f, 0.8660254f, 0.0f, 12.5f, -3.0f, 40.0f, 1.0f};
static void set_collider(Functor& f, float slope)
{
    void* m = g_xform;
    memcpy((uint8_t*)&f + 0x30, &m, 8);
    memcpy((uint8_t*)&f + 0x38, &slope, 4);
}

enum Kind { kRecorder, kGame, kVtblDirect, kUnlisted };
static const char* const kKindName[] = {"recorder via thunk", "game callback via thunk", "callback in vtbl[1] (fallback)", "unlisted [f+0x40] (fallback)"};
static long long g_mism, g_calls, g_cbs, g_tris, g_fbErr;

static void run(const char* phase, int kind, int calls, bool grid, bool edge, int passPct, bool valMode)
{
    long long mism = 0, cbs = 0, tris = 0;
    const long long fb0 = g_icmFallbacks.load();
    std::vector<Rec> ra, rb;
    Leaf L;
    for (int c = 0; c < calls; ++c) {
        const uint64_t mask = valMode ? 0x00000000FFFF00F0ull : ~0ull, val = valMode ? 0x0000000012340030ull : 0;
        if (c % 8 == 0) {
            if (grid) make_grid(L, 2 + (int)(g_rng() % 9), U(0.3f, 4.0f), passPct, mask, val, edge);
            else make_soup(L, 1 + (int)(g_rng() % 85), passPct, mask, val, edge);
            g_fwd = g_gameCb[(c / 8) % 4];
        }
        const uint32_t count = (c % 37 == 0) ? 0 : (uint32_t)(1 + g_rng() % L.count);   // also partial and empty lists
        const Sweep w = (c % 4 == 3) ? sweep_outside(L) : sweep_for(L, edge);
        Functor fa = {};
        fa.mask = mask; fa.val = val; fa.minDot = U(-1, 1);
        set_collider(fa, U(0.2f, 0.95f));
        switch (kind) {
        case kRecorder: fa.vtbl = g_thunkVt; fa.fn40 = (void*)&recorder; break;
        case kGame: fa.vtbl = g_thunkVt; fa.fn40 = (void*)g_fwd; break;
        case kVtblDirect: fa.vtbl = g_directVt; break;
        default: fa.vtbl = g_thunkVt; fa.fn40 = (void*)&recorder_unlisted; break;
        }
        Functor fbx = fa;
        float bestA = (g_rng() & 1) ? FLT_MAX : U(0, 1.5f), bestB = bestA;
        const float* vref = L.vb;
        ra.clear(); rb.clear();
        g_rec = &ra; const uint32_t retA = o_ICM(&fa, L.tris.data(), count, &vref, w.s, w.d, &bestA);     // original
        g_rec = &rb; const uint32_t retB = g_entry(&fbx, L.tris.data(), count, &vref, w.s, w.d, &bestB);  // hooked
        bool same = retA == retB && fb(bestA) == fb(bestB) && fb(fa.minDot) == fb(fbx.minDot) && ra.size() == rb.size() &&
                    memcmp(&fa, &fbx, sizeof(Functor)) == 0;
        for (size_t i = 0; same && i < ra.size(); ++i) same = memcmp(&ra[i], &rb[i], sizeof(Rec)) == 0;
        cbs += (long long)ra.size(); tris += count;
        if (!same && mism++ < 5)
            printf("  MISMATCH %s call %d: ret %u/%u best %08x/%08x minDot %08x/%08x callbacks %zu/%zu\n", kKindName[kind], c, retA, retB, fb(bestA),
                   fb(bestB), fb(fa.minDot), fb(fbx.minDot), ra.size(), rb.size());
    }
    const long long fbd = g_icmFallbacks.load() - fb0, fbWant = (kind == kVtblDirect || kind == kUnlisted) ? calls : 0;
    if (fbd != fbWant) ++g_fbErr;
    g_mism += mism; g_calls += calls; g_cbs += cbs; g_tris += tris;
    printf("  %-12s %-32s %-18s %6d calls %8lld tris %7lld callbacks | fallbacks %6lld (want %6lld) | mismatches %lld\n", phase, kKindName[kind],
           grid ? (edge ? "grid, edge values" : "grid") : (edge ? "soup, edge values" : "soup"), calls, tris, cbs, fbd, fbWant, mism);
}

static void phase(const char* name)
{
    const unsigned mx = _mm_getcsr();
    for (int m = 0; m < 2; ++m) {
        _mm_setcsr(m ? (mx | 0x8040) : mx);
        char tag[32]; snprintf(tag, sizeof(tag), "%s%s", name, m ? "/FTZ" : "");
        run(tag, kRecorder, 20000, true, false, 100, false);
        run(tag, kRecorder, 20000, true, false, 60, true);
        run(tag, kRecorder, 20000, false, false, 80, false);
        run(tag, kRecorder, 20000, true, true, 90, false);
        run(tag, kRecorder, 20000, false, true, 70, true);
        run(tag, kGame, 20000, true, false, 100, false);
        run(tag, kVtblDirect, 4000, true, false, 100, false);
        run(tag, kUnlisted, 4000, false, false, 80, true);
    }
    _mm_setcsr(mx);
}

// ---------------------------------------------------------------- cost: F_Flip_K2 vs F_Flip_K3 through the real entry
struct Call { const Leaf* L; Sweep w; };
static uint32_t g_sink;
static double time_calls(PFN_ICM fn, const std::vector<Call>& calls, int reps)
{
    LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
    double best = 1e30;
    for (int r = 0; r < reps; ++r) {
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        for (const Call& c : calls) {
            Functor f = {};
            f.vtbl = g_thunkVt; f.fn40 = (void*)g_gameCb[1]; f.mask = ~0ull; f.minDot = -1.0f;
            set_collider(f, 0.7f);
            float bestT = FLT_MAX;
            const float* vref = c.L->vb;
            g_sink += fn(&f, c.L->tris.data(), c.L->count, &vref, c.w.s, c.w.d, &bestT);
        }
        QueryPerformanceCounter(&b);
        best = std::min(best, (double)(b.QuadPart - a.QuadPart) * 1e9 / (double)fq.QuadPart);
    }
    return best / (double)calls.size();
}
static void cost_row(const char* name, int G, float hLo, float hHi, bool outside)
{
    std::vector<Leaf> leaves(96);
    std::vector<Call> calls;
    for (Leaf& L : leaves) {
        make_grid(L, G, U(hLo, hHi), 100, ~0ull, 0, false);
        for (int k = 0; k < 200; ++k) calls.push_back({&L, outside ? sweep_outside(L) : sweep_for(L, false)});
    }
    const double k2 = time_calls(o_ICM, calls, 5), k3 = time_calls(g_entry, calls, 5);
    printf("  %-32s %4d tris/call  K2 (orig ICM + SST v2 hook) %7.1f ns/call  K3 (hooked ICM) %7.1f ns/call  K3/K2 %.2f\n", name, 2 * G * G, k2, k3, k3 / k2);
}

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    g_base = test_map_and_resolve(test_exe_path(argc, argv), true, g_tlsPad, sizeof(g_tlsPad));
    if (!g_base) return 2;
    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    g_cfg.icm = 1;

    for (int i = 0; i < 4; ++i) g_gameCb[i] = (kern::PFN_IcmCb)(g_base + g_res.icmCb[i]);   // the resolver's 4 callbacks
    g_thunkVt[1] = g_base + g_res.icmThunk;
    g_directVt[1] = (void*)&recorder;
    g_icmTestCb = (void*)&recorder;
    g_entry = (PFN_ICM)(g_base + kHookICM.rva);
    SetThreadAffinityMask(GetCurrentThread(), 1ull << 4);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);

    // phase 1: ICM hooked alone (survivors call the original SST)
    if (!icm_setup(g_base, true) || !o_ICM || g_icmSst != (PFN_SST)(g_base + kHookSST.rva) || g_base[kHookICM.rva] != 0xE9) { printf("ICM hook install failed\n"); return 4; }
    printf("phase 1: ICM hooked, SST not hooked\n");
    phase("ICM");

    // phase 2: + SST v2 hooked, survivors call its trampoline (what startup() sets up for F_Flip_K3)
    if (!sst_v2_setup(g_base)) { printf("sst v2 constants check failed\n"); return 4; }
    o_SST = (PFN_SST)install_hook(g_base, kHookSST, (void*)&hk_SST_v2);
    if (!o_SST) { printf("SST hook install failed\n"); return 4; }
    g_icmSst = o_SST;
    printf("phase 2: ICM hooked + SST v2 hooked (survivors -> SST trampoline; original ICM -> hk_SST_v2)\n");
    phase("ICM+SST2");

    printf("cost per call (best of 5), 96 grid leaves x 200 sweeps, game callback 0x14213BEB0 via the delegate thunk:\n");
    cost_row("8x8 cells, h 1-2 m", 8, 1.0f, 2.0f, false);
    cost_row("8x8 cells, h 0.5-1 m", 8, 0.5f, 1.0f, false);
    cost_row("4x4 cells, h 1-2 m", 4, 1.0f, 2.0f, false);
    cost_row("8x8, sweep outside leaf", 8, 0.5f, 2.0f, true);
    cost_row("4x4, sweep outside leaf", 4, 0.5f, 2.0f, true);

    const bool pass = g_mism == 0 && g_fbErr == 0 && g_cbs > 0;
    printf("icm hook self-test (perf build, %s): %lld calls, %lld triangles, %lld callbacks compared, sequence mismatches %lld, fallback count errors %lld -> %s\n",
           exe_kind(g_res.im.timeDateStamp, g_res.im.sizeOfImage), g_calls, g_tris, g_cbs, g_mism, g_fbErr, pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
