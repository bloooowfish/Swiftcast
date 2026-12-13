// hook_selftest.cpp - installs the real hook engine of swiftcast.cpp (VERIFY_EQUIVALENCE build) on a
// DONT_RESOLVE mapping of the stock exe, then calls the hooked entry points. Every call goes
// target -> jmp rel32 -> relay -> verify detour -> trampoline (relocated prologue) -> original,
// and the detour compares the new kernel against the original result.
// SST runs twice: v1 (sst_prefilter=1) and v2 (sst_prefilter=2, X/Z replica + output-snapshot check).
// PostTick: the three loop heads of DeviceDX11.PostTick are patched in the mapped image and EXECUTED on fake
// Notifier lists (entry thunk -> patched site -> stub -> walk -> landing pad); the test checks the call order and
// slot, rbx == 0 and preserved non-volatile registers on exit, and that the VERIFY order check catches a callback
// that does change the list.
// ICM batch prefilter: IntersectCheckMaterial is hooked (VERIFY detour) and called through its real entry with the game's
// delegate thunk 0x14213BB90 -> callback 0x14213BEB0; every batch lane is checked against the scalar replica and the
// original SST, the game gets the original ICM. Functors outside the analysed family must fall back. A negative test
// (sphere radius halved inside the lane computation only) must be caught by both the replica and the original-SST check.
// Argument: bench (default) | retail | exe path. Every address comes from the AOB resolver; SST / q40 / occl run under the
// default MXCSR and FTZ|DAZ (alternating blocks of 1024 calls).
#define SWIFTCAST_SELFTEST
#define VERIFY_EQUIVALENCE
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include "icm_gen.h"
#include <random>
#include <vector>
#include <algorithm>

__declspec(thread) static char g_tlsPad[0x40000];

static void reset_kstats(KStats& k)
{
    k.calls = 0; k.compared = 0; k.bitExact = 0; k.withinTol = 0; k.mismatches = 0; k.logged = 0; k.sideEffects = 0; k.rejXz = 0;
    for (auto& r : k.rej) r = 0;
}

// ---------------------------------------------------------------- PostTick fixtures
struct FakeNode { void** vtbl; FakeNode* prev; FakeNode* next; uint32_t pad18, id; uint8_t rest[0x80]; };
static std::vector<std::pair<int, uint32_t>> g_calls;
static FakeNode* g_unlinkVictimOf = nullptr;   // negative test: this node's callback unlinks its successor
static void fake_s1(void* p) { g_calls.push_back({1, ((FakeNode*)p)->id}); }
static void fake_s2(void* p)
{
    FakeNode* n = (FakeNode*)p;
    g_calls.push_back({2, n->id});
    if (n == g_unlinkVictimOf && n->next) { FakeNode* v = n->next; n->next = v->next; if (v->next) v->next->prev = n; }
}
static void* g_fakeVt[3] = {nullptr, (void*)&fake_s1, (void*)&fake_s2};

typedef uint64_t (*PFN_Thunk)();
static uint8_t* g_code;
static uint8_t* emit(uint8_t* p, std::initializer_list<uint8_t> b) { for (uint8_t x : b) *p++ = x; return p; }
static uint8_t* emit64(uint8_t* p, uint64_t v) { memcpy(p, &v, 8); return p + 8; }

// landing: rax = (rbp ^ 0x2222..) | rbx  -> 0 iff rbp was preserved and the stub left rbx == 0
static uint8_t* build_landing(uint8_t* p)
{
    p = emit(p, {0x48, 0xB8}); p = emit64(p, 0x2222222222222222ull);   // mov rax, imm64
    p = emit(p, {0x48, 0x31, 0xE8});                                  // xor rax, rbp
    p = emit(p, {0x48, 0x09, 0xD8});                                  // or rax, rbx
    p = emit(p, {0x48, 0x83, 0xC4, 0x28, 0x5D, 0x5B, 0xC3});          // add rsp,0x28; pop rbp; pop rbx; ret
    return p;
}
// entry: same frame shape as a function body (rsp 16-aligned), garbage rbx, marked rbp, then jmp to the patched site
static uint8_t* build_entry(uint8_t* p, const void* site)
{
    p = emit(p, {0x53, 0x55, 0x48, 0x83, 0xEC, 0x28});                // push rbx; push rbp; sub rsp, 0x28
    p = emit(p, {0x48, 0xBB}); p = emit64(p, 0x1111111111111111ull);   // mov rbx, imm64
    p = emit(p, {0x48, 0xBD}); p = emit64(p, 0x2222222222222222ull);   // mov rbp, imm64
    p = emit(p, {0xFF, 0x25, 0, 0, 0, 0}); p = emit64(p, (uint64_t)site);  // jmp [rip]
    return p;
}

static std::vector<FakeNode*> make_list(std::vector<FakeNode>& pool, std::mt19937_64& rng, size_t n)
{
    std::vector<FakeNode*> order;
    for (size_t i = 0; i < n; ++i) order.push_back(&pool[i]);
    std::shuffle(order.begin(), order.end(), rng);          // list order != memory order
    for (size_t i = 0; i < n; ++i) {
        FakeNode* x = order[i];
        x->vtbl = g_fakeVt; x->id = (uint32_t)(x - pool.data());
        x->prev = i ? order[i - 1] : nullptr; x->next = i + 1 < n ? order[i + 1] : nullptr;
    }
    return order;
}

static int g_ptFail;
static void expect_walk(const char* what, PFN_Thunk th, int slot, const std::vector<FakeNode*>& order)
{
    g_calls.clear();
    const uint64_t r = th();
    bool ok = r == 0 && g_calls.size() == order.size();
    for (size_t i = 0; ok && i < order.size(); ++i) ok = g_calls[i].first == slot && g_calls[i].second == order[i]->id;
    if (!ok) ++g_ptFail;
    printf("posttick %-40s nodes=%5zu calls=%5zu regs=%s -> %s\n", what, order.size(), g_calls.size(), r ? "CLOBBERED" : "ok", ok ? "ok" : "FAIL");
}

static PFN_Thunk g_thA, g_thC, g_thB;
static uint8_t* g_landing;
static void posttick_selftest(uint8_t* base)
{
    g_cfg.posttick = 1; g_cfg.ptDist = 4; g_cfg.ptLines = 2;
    g_code = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    uint8_t* landing = g_landing = g_code;
    uint8_t* p = build_landing(landing);
    if (posttick_setup(base, landing) != 3) { printf("posttick: patching failed\n"); ++g_ptFail; return; }
    PFN_Thunk thA = g_thA = (PFN_Thunk)p; p = build_entry(p, base + kSiteA.rva);
    PFN_Thunk thC = g_thC = (PFN_Thunk)p; p = build_entry(p, base + kSiteC.rva);
    PFN_Thunk thB = g_thB = (PFN_Thunk)p; p = build_entry(p, base + kSiteB.rva);
    FlushInstructionCache(GetCurrentProcess(), g_code, 4096);

    void** head = (void**)(base + kNotifierHeadRva);
    std::mt19937_64 rng(7);
    std::vector<FakeNode> pool(5000);
    std::vector<FakeNode*> order = make_list(pool, rng, 3000);
    *head = order[0];
    expect_walk("A vtbl[2], first walk (no hints)", thA, 2, order);
    expect_walk("B vtbl[1], hints from walk A", thB, 1, order);
    expect_walk("B vtbl[1] again", thB, 1, order);
    // churn like Notifier.Link/Unlink between walks: unlink 50 nodes, prepend 20 new ones -> stale hints
    for (int k = 0; k < 50; ++k) {
        FakeNode* x = order[1 + (rng() % (order.size() - 2))];
        x->prev->next = x->next; if (x->next) x->next->prev = x->prev;
        order.erase(std::find(order.begin(), order.end(), x));
    }
    for (int k = 0; k < 20; ++k) {
        FakeNode* x = &pool[3000 + k]; x->vtbl = g_fakeVt; x->id = 3000 + k;
        x->prev = nullptr; x->next = order[0]; order[0]->prev = x; order.insert(order.begin(), x);
    }
    *head = order[0];
    expect_walk("C vtbl[2] after churn (stale hints)", thC, 2, order);
    std::vector<FakeNode*> longer = make_list(pool, rng, 5000);   // longer than the previous walk
    *head = longer[0];
    expect_walk("A vtbl[2], longer list", thA, 2, longer);
    std::vector<FakeNode*> none;
    *head = nullptr;
    expect_walk("A vtbl[2], empty list", thA, 2, none);
    std::vector<FakeNode*> one = make_list(pool, rng, 1);
    *head = one[0];
    expect_walk("B vtbl[1], single node", thB, 1, one);
    const long long om = g_nt.orderMismatch.load();
    printf("posttick walks=%lld nodes=%lld hint hits=%lld order mismatches=%lld\n", g_nt.walks.load(), g_nt.nodes.load(), g_nt.hits.load(), om);
    if (om) ++g_ptFail;

    // negative test: a callback that unlinks a node must be caught by the VERIFY order check
    std::vector<FakeNode*> neg = make_list(pool, rng, 100);
    *head = neg[0];
    g_unlinkVictimOf = neg[10];
    g_calls.clear();
    thA();
    g_unlinkVictimOf = nullptr;
    const bool caught = g_nt.orderMismatch.load() > 0;
    printf("posttick negative test (callback unlinks its successor): %s\n", caught ? "detected -> ok" : "NOT detected -> FAIL");
    if (!caught) ++g_ptFail;
    g_nt.orderMismatch.store(0);
    *head = nullptr;
}

// ---------------------------------------------------------------- ICM batch prefilter (VERIFY detour)
static void reset_icm()
{
    g_vICM.calls = 0; g_vICM.tris = 0; g_vICM.rejXz = 0; g_vICM.compared = 0; g_vICM.hits = 0;
    g_vICM.laneMismatch = 0; g_vICM.origMismatch = 0; g_vICM.hitNoWrite = 0; g_vICM.inputChanged = 0; g_vICM.logged = 0;
}
static void icm_drive(uint8_t* base, int calls, bool family)
{
    using namespace icmgen;
    auto pICM = (PFN_ICM)(base + kHookICM.rva);
    void* vt[4] = {nullptr, base + g_res.icmThunk, nullptr, nullptr};     // delegate thunk -> [f+0x40]
    void* vtOther[4] = {nullptr, base + g_res.icmCb[1], nullptr, nullptr};  // callback directly in vtbl[1]: not the analysed family
    const unsigned mx = _mm_getcsr();
    Leaf L;
    uint64_t mask = ~0ull, val = 0;
    bool edge = false;
    for (int c = 0; c < calls; ++c) {
        if (c % 8 == 0) {
            const int leaf = c / 8;
            const bool valMode = leaf % 3 == 0, grid = leaf % 2 == 0;
            edge = leaf % 5 == 1;
            mask = valMode ? 0x00000000FFFF00F0ull : ~0ull; val = valMode ? 0x0000000012340030ull : 0;
            if (grid) make_grid(L, 2 + (int)(g_rng() % 9), U(0.3f, 4.0f), 85, mask, val, edge);
            else make_soup(L, 1 + (int)(g_rng() % 85), 85, mask, val, edge);
            _mm_setcsr(leaf % 4 == 3 ? (mx | 0x8040) : mx);
        }
        const uint32_t count = (c % 37 == 0) ? 0 : (uint32_t)(1 + g_rng() % L.count);
        const Sweep w = (c % 4 == 3) ? sweep_outside(L) : sweep_for(L, edge);
        Functor f = {};
        f.vtbl = family ? vt : vtOther; f.fn40 = base + g_res.icmCb[1]; f.mask = mask; f.val = val; f.minDot = U(-1, 1);
        float best = (g_rng() & 1) ? FLT_MAX : U(0, 1.5f);
        const float* vref = L.vb;
        pICM(&f, L.tris.data(), count, &vref, w.s, w.d, &best);
    }
    _mm_setcsr(mx);
}
static int g_icmFail;
static void icm_selftest(uint8_t* base)
{
    if (!icm_setup(base, true) || g_icmSst != o_SST) { printf("icm: hook install failed\n"); ++g_icmFail; return; }
    icm_drive(base, 200000, true);
    printf("icm  calls=%lld fallbacks=%lld tris=%lld X/Z-rejected in batches=%lld (%.1f%%) SST hits=%lld | verified=%lld lane=%lld orig=%lld "
           "hitNoWrite=%lld inputChanged=%lld\n", g_vICM.calls.load(), g_icmFallbacks.load(), g_vICM.tris.load(), g_vICM.rejXz.load(),
           100.0 * g_vICM.rejXz.load() / std::max(1ll, g_vICM.tris.load()), g_vICM.hits.load(), g_vICM.compared.load(), g_vICM.laneMismatch.load(),
           g_vICM.origMismatch.load(), g_vICM.hitNoWrite.load(), g_vICM.inputChanged.load());
    if (icm_mismatches() || g_vICM.compared.load() == 0 || g_vICM.hits.load() == 0 || g_icmFallbacks.load() != 0) ++g_icmFail;

    const long long verified = g_vICM.compared.load();
    icm_drive(base, 5000, false);
    const bool fbOk = g_icmFallbacks.load() == 5000 && g_vICM.compared.load() == verified;
    printf("icm  functor outside the analysed family: fallbacks=%lld (want 5000), no lane checks -> %s\n", g_icmFallbacks.load(), fbOk ? "ok" : "FAIL");
    if (!fbOk) ++g_icmFail;

    // negative test: a lane computation with half the sphere radius rejects triangles the original does not
    const long long pass_mm = icm_mismatches();
    g_icmTestRadiusScale = 0.5f;
    icm_drive(base, 20000, true);
    g_icmTestRadiusScale = 1.0f;
    const bool caught = g_vICM.laneMismatch.load() > 0 && g_vICM.origMismatch.load() > 0;
    printf("icm  negative test (radius x0.5 in the lanes): lane mismatches %lld, original-SST mismatches %lld -> %s\n", g_vICM.laneMismatch.load(),
           g_vICM.origMismatch.load(), caught ? "detected -> ok" : "NOT detected -> FAIL");
    if (!caught) ++g_icmFail;
    // keep the positive-run counters for the report / JSON, drop the deliberate mismatches
    g_vICM.laneMismatch = 0; g_vICM.origMismatch = 0; g_vICM.hitNoWrite = 0; g_vICM.inputChanged = 0;
    if (pass_mm) ++g_icmFail;
    g_verifyFail.store(false);
}

// ---------------------------------------------------------------- runtime toggles (relay destination swap)
// OFF = the relay jumps to the trampoline (original code): the detour's counters must not move and the result must equal
// the trampoline's; ON = the detour again. Also: the relay qword is 8-byte aligned (one atomic store).
static int g_rtFail;
static void rt_check(bool ok, const char* what)
{
    printf("runtime %-86s %s\n", what, ok ? "ok" : "FAIL");
    if (!ok) ++g_rtFail;
}
static void runtime_toggle_selftest(uint8_t* base)
{
    const Feat fs[4] = {F_SST, F_Q40, F_OCCL, F_ICM};
    for (Feat f : fs) {
        const FeatState& st = g_feat[f];
        char b[160];
        snprintf(b, sizeof(b), "%-14s installed, relay qword %p 8-byte aligned, = detour", kFeat[f].key, (void*)st.slot[0]);
        rt_check(st.installed && st.runtime && st.nslot == 1 && ((uintptr_t)st.slot[0] & 7) == 0 && *st.slot[0] == st.detour[0] && st.on.load() == 1 &&
                 feat_intact(f), b);
    }
    std::mt19937_64 rng(99);
    // q40
    auto pQ40 = (PFN_Q40)(base + kHookQ40.rva);
    alignas(16) float q1[4], q2[4]; uint8_t p[8];
    long long c0 = g_vQ40.calls.load(); int diff = 0;
    rt_check(feature_set(F_Q40, false) == 1 && *g_feat[F_Q40].slot[0] == g_feat[F_Q40].tramp[0], "q40 OFF: relay -> trampoline");
    for (int i = 0; i < 100000; ++i) {
        uint64_t r = rng(); memcpy(p, &r, 8);
        const uint64_t a = pQ40(p, (__m128*)q1), bb = o_Q40(p, (__m128*)q2);
        diff += a != bb || memcmp(q1, q2, 16) != 0;
    }
    rt_check(g_vQ40.calls.load() == c0 && diff == 0, "q40 OFF: 100000 calls through the hooked entry, detour not entered, == original");
    feature_set(F_Q40, true);
    for (int i = 0; i < 1000; ++i) { uint64_t r = rng(); memcpy(p, &r, 8); pQ40(p, (__m128*)q1); }
    rt_check(g_vQ40.calls.load() == c0 + 1000, "q40 ON: detour entered again (1000 calls)");
    // occl
    auto pOCCL = (PFN_OCCL)(base + kHookOCCL.rva);
    uint8_t* mgr = (uint8_t*)_aligned_malloc(0x2640 + 64, 64);
    memset(mgr, 0, 0x2640 + 64);
    alignas(32) float corners[40], scr1[32], clip1[32], scr2[32], clip2[32];
    c0 = g_vOCCL.calls.load(); diff = 0;
    feature_set(F_OCCL, false);
    for (int i = 0; i < 20000; ++i) {
        for (int k = 0; k < 36; ++k) ((float*)(mgr + 0x25B0))[k] = (float)((int64_t)(rng() % 4000) - 2000) / 1000.0f;
        for (int k = 0; k < 32; ++k) corners[k] = (float)((int64_t)(rng() % 100000) - 50000) / 100.0f;
        pOCCL(mgr, (__m128*)scr1, (__m128*)clip1, corners);
        o_OCCL(mgr, (__m128*)scr2, (__m128*)clip2, corners);
        diff += memcmp(scr1, scr2, sizeof(scr1)) != 0 || memcmp(clip1, clip2, sizeof(clip1)) != 0;
    }
    rt_check(g_vOCCL.calls.load() == c0 && diff == 0, "occl OFF: 20000 calls, detour not entered, == original");
    feature_set(F_OCCL, true);
    for (int i = 0; i < 100; ++i) pOCCL(mgr, (__m128*)scr1, (__m128*)clip1, corners);
    rt_check(g_vOCCL.calls.load() == c0 + 100, "occl ON: detour entered again");
    _aligned_free(mgr);
    // sst (mode 2 detour): ICM OFF too, so only direct calls reach it
    auto pSST = (PFN_SST)(base + kHookSST.rva);
    c0 = g_vSST.calls.load(); diff = 0;
    feature_set(F_SST, false);
    for (int i = 0; i < 100000; ++i) {
        float s[4], d[4] = {0, -1, 0, 0}, a[4], bv[4], c[4], n1[4] = {7, 7, 7, 0}, n2[4] = {7, 7, 7, 0}, t1 = -1, t2 = -1;
        for (int k = 0; k < 3; ++k) { const float w = (float)(rng() % 1000); a[k] = w + (float)(rng() % 7); bv[k] = w + (float)(rng() % 7); c[k] = w + (float)(rng() % 7); s[k] = w + (float)(rng() % 9); }
        s[3] = 0.5f;
        const char r1 = pSST(s, d, a, bv, c, n1, &t1), r2 = o_SST(s, d, a, bv, c, n2, &t2);
        diff += r1 != r2 || memcmp(n1, n2, 16) != 0 || memcmp(&t1, &t2, 4) != 0;
    }
    rt_check(g_vSST.calls.load() == c0 && diff == 0, "sst_prefilter OFF: 100000 calls, detour not entered, == original");
    feature_set(F_SST, true);
    {
        const long long sc1 = g_vSST.calls.load();
        for (int i = 0; i < 100; ++i) {
            float s[4] = {0, 0, 0, 0.5f}, d[4] = {0, -1, 0, 0}, a[4] = {10, 0, 10, 0}, bv[4] = {11, 0, 10, 0}, c[4] = {10, 0, 11, 0};
            float n1[4] = {7, 7, 7, 0}, t1 = -1;
            pSST(s, d, a, bv, c, n1, &t1);
        }
        rt_check(g_vSST.calls.load() == sc1 + 100, "sst_prefilter ON: direct pSST calls re-enter detour (100 calls)");
    }
    // icm: OFF -> original ICM (its SST calls still reach the SST detour)
    c0 = g_vICM.calls.load();
    const long long s0 = g_vSST.calls.load();
    feature_set(F_ICM, false);
    icm_drive(base, 2000, true);
    rt_check(g_vICM.calls.load() == c0 && g_vSST.calls.load() > s0 && icm_mismatches() == 0, "icm_batch OFF: original ICM runs (its SST calls -> SST detour), 0 mismatches");
    feature_set(F_ICM, true);
    icm_drive(base, 2000, true);
    rt_check(g_vICM.calls.load() == c0 + 2000 && icm_mismatches() == 0, "icm_batch ON: batched detour again, 0 mismatches");
    // posttick: OFF -> each loop head's switch jumps to the relocated "mov rbx,[head]", the ORIGINAL loop walks the list
    // and leaves through its own exit (the test puts a jmp to the landing pad there: the stubs' 'cont' is the landing
    // pad in this test); ON -> the prefetching walk again.
    {
        FeatState& pt = g_feat[F_POSTTICK];
        bool sw = pt.installed && pt.runtime && pt.nslot == 3 && pt.npatch == 3 && feat_intact(F_POSTTICK);
        for (int i = 0; i < pt.nslot; ++i) sw = sw && ((uintptr_t)pt.slot[i] & 7) == 0 && *pt.slot[i] == pt.detour[i];
        rt_check(sw, "posttick_prefetch: 3 loop heads -> switch (8-byte aligned) -> walk stub, patch bytes intact");
        const SiteDef* sites[3] = {&kSiteA, &kSiteC, &kSiteB};
        for (const SiteDef* sd : sites) {   // test only (private copy-on-write mapping): the loop exit continues at the landing pad
            uint8_t j[14]; j[0] = 0xFF; j[1] = 0x25; memset(j + 2, 0, 4); memcpy(j + 6, &g_landing, 8);
            patch_code(base + sd->contRva, j, sizeof(j));
        }
        void** head = (void**)(base + kNotifierHeadRva);
        std::vector<FakeNode> pool(2000);
        std::vector<FakeNode*> order = make_list(pool, rng, 1500);
        *head = order[0];
        rt_check(feature_set(F_POSTTICK, false) == 1 && *pt.slot[0] == pt.tramp[0] && *pt.slot[1] == pt.tramp[1] && *pt.slot[2] == pt.tramp[2],
                 "posttick_prefetch OFF: all 3 switches -> relocated head load (original loop)");
        const long long w0 = g_nt.walks.load();
        const int f0 = g_ptFail;
        expect_walk("OFF: A through the ORIGINAL loop", g_thA, 2, order);
        expect_walk("OFF: C through the ORIGINAL loop", g_thC, 2, order);
        expect_walk("OFF: B through the ORIGINAL loop", g_thB, 1, order);
        rt_check(g_ptFail == f0 && g_nt.walks.load() == w0, "posttick_prefetch OFF: 3 walks by the game's loops (same order, rbx = 0, rbp kept), walk stub not entered");
        rt_check(feature_set(F_POSTTICK, true) == 1, "posttick_prefetch ON: switches -> walk stub");
        expect_walk("ON: A prefetching walk", g_thA, 2, order);
        expect_walk("ON: B prefetching walk", g_thB, 1, order);
        rt_check(g_ptFail == f0 && g_nt.walks.load() == w0 + 2 && g_nt.orderMismatch.load() == 0, "posttick_prefetch ON: walk stub entered again (2 walks), order verified");
        *head = nullptr;
    }
    rt_check(feature_set(F_PCBDEC, false) == 0 && feature_set(-1, true) == -1, "pcb_decode not installed here / unknown feature: 0 / -1");
}

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    uint8_t* base = test_map_and_resolve(test_exe_path(argc, argv), true, g_tlsPad, sizeof(g_tlsPad));
    if (!base) return 2;
    const unsigned mx0 = _mm_getcsr();
    auto csr = [&](int i) { if ((i & 1023) == 0) _mm_setcsr(((i >> 10) & 1) ? (mx0 | 0x8040) : mx0); };

    g_log = GetStdHandle(STD_OUTPUT_HANDLE);
    g_cfg.verifyLogMax = 5;
    g_cfg.verifyMaxCalls = 0;
    g_occlUseAvx = os_avx();
    if (!sst_v2_setup(base)) { printf("sst v2 constants check failed\n"); return 4; }
    o_SST = (PFN_SST)install_hook(base, kHookSST, (void*)&hk_SST);
    o_Q40 = (PFN_Q40)install_hook(base, kHookQ40, (void*)&hk_Q40);
    o_OCCL = (PFN_OCCL)install_hook(base, kHookOCCL, g_occlUseAvx ? (void*)&hk_OCCL_avx : (void*)&hk_OCCL_sse);
    if (!o_SST || !o_Q40 || !o_OCCL) { printf("hook install failed\n"); return 4; }

    auto pSST = (PFN_SST)(base + kHookSST.rva);
    auto pQ40 = (PFN_Q40)(base + kHookQ40.rva);
    auto pOCCL = (PFN_OCCL)(base + kHookOCCL.rva);
    std::mt19937_64 rng(42);
    auto rf = [&](float lo, float hi) { return lo + (hi - lo) * (float)((rng() >> 11) * (1.0 / 9007199254740992.0)); };

    alignas(16) float q[4]; uint8_t p[8];
    for (int i = 0; i < 2000000; ++i) { csr(i); uint64_t r = rng(); memcpy(p, &r, 8); pQ40(p, (__m128*)q); }
    _mm_setcsr(mx0);

    uint8_t* mgr = (uint8_t*)_aligned_malloc(0x2640 + 64, 64);
    memset(mgr, 0, 0x2640 + 64);
    alignas(32) float corners[40], scr[32], clip[32];
    for (int i = 0; i < 300000; ++i) {
        csr(i);
        for (int k = 0; k < 36; ++k) ((float*)(mgr + 0x25B0))[k] = rf(-2, 2);
        for (int k = 0; k < 32; ++k) corners[k] = rf(-500, 500);
        void* rr = pOCCL(mgr, (__m128*)scr, (__m128*)clip, corners);
        if (rr != (void*)((char*)corners + 152)) { printf("occl return value wrong\n"); return 5; }
    }
    _mm_setcsr(mx0);

    long long hits[3] = {0, 0, 0}, sstMism = 0;
    for (int mode = 1; mode <= 2; ++mode) {
        g_cfg.sst = mode;
        sstMism += g_vSST.mismatches;
        reset_kstats(g_vSST);   // each mode reports its own counters, as one in-game run would
        float n[4] = {7, 7, 7, 0};   // persists across calls, as in IntersectCheckMaterial
        for (int i = 0; i < 2000000; ++i) {
            csr(i);
            float s[4], d[4], a[4], b[4], c[4], t = -1;
            const float W[3] = {rf(-2000, 2000), rf(-100, 300), rf(-2000, 2000)};
            for (int k = 0; k < 3; ++k) { a[k] = W[k] + rf(-5, 5); b[k] = W[k] + rf(-5, 5); c[k] = W[k] + rf(-5, 5); s[k] = W[k] + rf(-8, 8); }
            s[3] = rf(0, 2);
            float l; do { d[0] = rf(-1, 1); d[1] = rf(-1, 1); d[2] = rf(-1, 1); l = d[0] * d[0] + d[1] * d[1] + d[2] * d[2]; } while (l < 1e-3f || l > 1);
            l = 1.0f / sqrtf(l); d[0] *= l; d[1] *= l; d[2] *= l;
            if (i % 8 == 0) d[i % 16 == 0 ? 0 : 2] = 0.0f;                    // axis-parallel sweeps (replica's parallel lanes)
            hits[mode] += pSST(s, d, a, b, c, n, &t) != 0;
        }
        _mm_setcsr(mx0);
        log_kstats("SST", g_vSST, true);
    }
    log_kstats("q40", g_vQ40, false);
    log_kstats("occl", g_vOCCL, false);

    posttick_selftest(base);
    icm_selftest(base);   // SST mode 2 (verify detour) stays installed: the original ICM's SST calls are checked as well
    log_kstats("SST", g_vSST, true);
    runtime_toggle_selftest(base);

    // Negative VERIFY_EQUIVALENCE checks for SST (16384), q40 (32768), and occl (65536)
    {
        const long long sm0 = g_vSST.mismatches.load();
        g_finTestCorrupt = 16384;
        float s[4] = {0, 0, 0, 0.5f}, d[4] = {0, -1, 0, 0}, a[4] = {100, 0, 100, 0}, bv[4] = {101, 0, 100, 0}, c[4] = {100, 0, 101, 0};
        float n1[4] = {7, 7, 7, 0}, t1 = -1;
        pSST(s, d, a, bv, c, n1, &t1);
        g_finTestCorrupt = 0;
        const bool sstCaught = g_vSST.mismatches.load() > sm0;
        rt_check(sstCaught, "negative test sst (bit 16384): mismatch detected");
        g_vSST.mismatches.store(sm0);

        const long long qm0 = g_vQ40.mismatches.load();
        g_finTestCorrupt = 32768;
        pQ40(p, (__m128*)q);
        g_finTestCorrupt = 0;
        const bool q40Caught = g_vQ40.mismatches.load() > qm0;
        rt_check(q40Caught, "negative test q40 (bit 32768): mismatch detected");
        g_vQ40.mismatches.store(qm0);

        const long long om0 = g_vOCCL.mismatches.load();
        g_finTestCorrupt = 65536;
        pOCCL(mgr, (__m128*)scr, (__m128*)clip, corners);
        g_finTestCorrupt = 0;
        const bool occlCaught = g_vOCCL.mismatches.load() > om0;
        rt_check(occlCaught, "negative test occl (bit 65536): mismatch detected");
        g_vOCCL.mismatches.store(om0);
        g_verifyFail.store(false);
    }

    const long long mm = sstMism + g_vSST.mismatches + g_vQ40.mismatches + g_vOCCL.mismatches + g_nt.orderMismatch + icm_mismatches();
    g_cfg.sst = 2; g_cfg.q40 = g_cfg.occl = 1; g_cfg.posttick = 1; g_cfg.icm = 1;
    if (GetEnvironmentVariableW(L"SWIFTCAST_SELFTEST_JSON_DIR", g_cfg.logDir, MAX_PATH)) write_result_json(true);   // exercises the verify-gate input
    const bool pass = mm == 0 && g_ptFail == 0 && g_icmFail == 0 && g_rtFail == 0 && g_vSST.rejXz.load() > 0;
    printf("hook self-test (%s): SST hits v1=%lld v2=%lld, X/Z-rejected (v2) %lld, verify mismatches=%lld, posttick failures=%d, icm failures=%d, runtime toggle failures=%d -> %s\n", exe_kind(g_res.im.timeDateStamp, g_res.im.sizeOfImage),
           hits[1], hits[2], g_vSST.rejXz.load(), mm, g_ptFail, g_icmFail, g_rtFail, pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
