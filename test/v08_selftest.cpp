// v08_selftest.cpp - offline equivalence, runtime toggle, integrity, and VERIFY tests for v0.8.0:
//   1) frustum_avx2 Chunk culling (bench 0x140256C20 / retail 0x14024E290): random + -0.0/NaN/Inf, default + FTZ|DAZ
//   2) cull_opt (TrimClear + BucketScan): real patched stub + original game loop equivalence, shadow reset, VERIFY bit 4096
//   3) skinning_avx2 (QsToMat4 + SkinLoop): real patched stub + real Bench (3x4) & Retail (4x3) loops incl. dirty bones, VERIFY bit 8192
//   4) status_json (21 resolved, cull_opt, skinning_avx2)
// Argument: bench (default) | retail
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include <vector>
#include <random>
#include <limits>
#include <cmath>
#include <thread>
#include <atomic>
#include <intrin.h>

__declspec(thread) static char g_tlsPad[0x40000];

static int g_fail;
static void check(bool ok, const char* fmt, ...)
{
    char b[600];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    printf("  %-114s %s\n", b, ok ? "ok" : "FAIL");
    if (!ok) ++g_fail;
}

static uint8_t temp_patch_ret(uint8_t* addr)
{
    DWORD oldp = 0;
    VirtualProtect(addr, 1, PAGE_EXECUTE_READWRITE, &oldp);
    uint8_t saved = *addr;
    *addr = 0xC3;
    VirtualProtect(addr, 1, oldp, &oldp);
    FlushInstructionCache(GetCurrentProcess(), addr, 1);
    return saved;
}
static void restore_byte(uint8_t* addr, uint8_t b)
{
    DWORD oldp = 0;
    VirtualProtect(addr, 1, PAGE_EXECUTE_READWRITE, &oldp);
    *addr = b;
    VirtualProtect(addr, 1, oldp, &oldp);
    FlushInstructionCache(GetCurrentProcess(), addr, 1);
}
static void temp_patch_jmp(uint8_t* addr, void* target, uint8_t saved[12])
{
    memcpy(saved, addr, 12);
    DWORD oldp = 0;
    VirtualProtect(addr, 12, PAGE_EXECUTE_READWRITE, &oldp);
    addr[0] = 0x48; addr[1] = 0xB8;       // mov rax, imm64
    memcpy(addr + 2, &target, 8);
    addr[10] = 0xFF; addr[11] = 0xE0;     // jmp rax
    VirtualProtect(addr, 12, oldp, &oldp);
    FlushInstructionCache(GetCurrentProcess(), addr, 12);
}
static void restore_bytes(uint8_t* addr, const uint8_t* saved, size_t n)
{
    DWORD oldp = 0;
    VirtualProtect(addr, n, PAGE_EXECUTE_READWRITE, &oldp);
    memcpy(addr, saved, n);
    VirtualProtect(addr, n, oldp, &oldp);
    FlushInstructionCache(GetCurrentProcess(), addr, n);
}

// ---------------------------------------------------------------- Test 1: frustum_avx2 Chunk
static void test_frustum_chunk(uint8_t* base)
{
    printf("\n[frustum_avx2 Chunk]\n");
    const uint32_t chunkRva = g_res.frustumChunk;
    std::mt19937 rng(0xC0770801u);
    auto rf = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(rng); };

    uint8_t chunk[2048] = {};
    float planes[64 * 32] = {};
    uint8_t a3[64] = {}, a4[64] = {};
    std::vector<uint32_t> visOrig(4096, 0), visHook(4096, 0);
    uint8_t a1Orig[48] = {}, a1Hook[48] = {};
    void* pOrig = visOrig.data(); void* pHook = visHook.data();
    memcpy(a1Orig + 32, &pOrig, 8);
    memcpy(a1Hook + 32, &pHook, 8);

    std::vector<std::vector<uint32_t>> refSnap(160);
    std::vector<const float*> refRet(160);

    struct Trial { uint32_t nObj, nFr; uint32_t seed; uint32_t mxcsr; };
    std::vector<Trial> trials;
    trials.push_back({0, 8, 1, 0x1F80});
    trials.push_back({16, 0, 2, 0x1F80});
    for (uint32_t i = 0; i < 64; ++i)
        trials.push_back({1 + (i % 60), 1 + ((i * 7) % 64), 100 + i, (i & 1) ? 0x9FC0u : 0x1F80u});

    auto fill_trial = [&](const Trial& tr) {
        std::mt19937 trng(tr.seed);
        auto r = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(trng); };
        memset(chunk, 0, sizeof(chunk));
        const uint16_t no = (uint16_t)tr.nObj;
        memcpy(chunk + 2040, &no, 2);
        for (uint32_t i = 0; i < tr.nObj; ++i) {
            float* sph = (float*)(chunk + 16ULL * i);
            float* ext = (float*)(chunk + 16ULL * (i + 60));
            if (tr.seed == 100 && i == 0) {
                sph[0] = -0.0f; sph[1] = 0.0f; sph[2] = std::numeric_limits<float>::quiet_NaN(); sph[3] = 5.0f;
                ext[0] = 1.0f; ext[1] = 2.0f; ext[2] = 3.0f; ext[3] = 0.0f;
            } else if (tr.seed == 101 && i == 0) {
                sph[0] = 1.0f; sph[1] = -std::numeric_limits<float>::infinity(); sph[2] = 2.0f; sph[3] = 3.0f;
                ext[0] = 0.0f; ext[1] = -0.0f; ext[2] = 1.0f; ext[3] = 0.0f;
            } else {
                sph[0] = r(-40.0f, 40.0f); sph[1] = r(-40.0f, 40.0f); sph[2] = r(-40.0f, 40.0f); sph[3] = r(0.1f, 20.0f);
                ext[0] = r(0.0f, 12.0f); ext[1] = r(0.0f, 12.0f); ext[2] = r(0.0f, 12.0f); ext[3] = 0.0f;
            }
            uint16_t slot = (uint16_t)((i * 13 + 7) & 0x3FF);
            memcpy(chunk + 2ULL * i + 1920, &slot, 2);
        }
        for (uint32_t f = 0; f < tr.nFr; ++f) {
            for (int k = 0; k < 32; ++k) planes[f * 32 + k] = r(-1.0f, 1.0f);
            for (int k = 4; k < 8; ++k) planes[f * 32 + k] = r(-25.0f, 25.0f);
            for (int k = 20; k < 24; ++k) planes[f * 32 + k] = r(-25.0f, 25.0f);
            a3[f] = (uint8_t)(f & 3);
            a4[f] = (uint8_t)((f * 2) & 30);
        }
    };

    // Unhooked originals
    auto unhooked = (PFN_FrustumChunk)(base + chunkRva);
    const unsigned oldMxcsr = _mm_getcsr();
    for (size_t i = 0; i < trials.size(); ++i) {
        fill_trial(trials[i]);
        std::fill(visOrig.begin(), visOrig.end(), 0xA5A5A5A5u);
        _mm_setcsr(trials[i].mxcsr);
        refRet[i] = unhooked(a1Orig, planes, a3, a4, trials[i].nFr, chunk);
        refSnap[i] = visOrig;
    }
    _mm_setcsr(oldMxcsr);

    g_feat[F_FRUSTUM].requested = 1;
    check(frustum_setup(base, true) && o_FrustumChunk != nullptr, "frustum_setup installed 4 hooks (Chunk +0x%X)", chunkRva);
    auto hooked = (PFN_FrustumChunk)(base + chunkRva);

    int mm = 0;
    for (size_t i = 0; i < trials.size(); ++i) {
        fill_trial(trials[i]);
        std::fill(visHook.begin(), visHook.end(), 0xA5A5A5A5u);
        _mm_setcsr(trials[i].mxcsr);
        const float* gotRet = hooked(a1Hook, planes, a3, a4, trials[i].nFr, chunk);
        if (gotRet != refRet[i] || visHook != refSnap[i]) ++mm;
    }
    _mm_setcsr(oldMxcsr);
    check(mm == 0, "FrustumCullChunk bit-exact vs original across %zu trials (incl. 0-obj/0-fr/-0.0/NaN/Inf + FTZ|DAZ): %d mismatches", trials.size(), mm);

    // Runtime OFF -> ON
    feature_set(F_FRUSTUM, false);
    int mmOff = 0;
    for (size_t i = 0; i < 8; ++i) {
        fill_trial(trials[2 + i]);
        std::fill(visHook.begin(), visHook.end(), 0xA5A5A5A5u);
        const float* gotRet = hooked(a1Hook, planes, a3, a4, trials[2 + i].nFr, chunk);
        if (gotRet != refRet[2 + i] || visHook != refSnap[2 + i]) ++mmOff;
    }
    feature_set(F_FRUSTUM, true);
    check(mmOff == 0 && g_feat[F_FRUSTUM].on.load() == 1, "FrustumCullChunk runtime OFF -> original, back ON (%d mismatches)", mmOff);

    // Concurrent 4-thread disjoint-slot test on a shared visHook buffer (exposes shared-buffer VERIFY races)
    {
        std::fill(visHook.begin(), visHook.end(), 0u);
        std::vector<uint32_t> mtRef(4 * 60 * 4, 0u);
        uint8_t chRef[4][2048] = {};
        float plRef[4][8 * 32] = {};
        uint8_t a3Ref[4][8] = {}, a4Ref[4][8] = {};
        for (int t = 0; t < 4; ++t) {
            std::mt19937 mr(0xC0771000u + (uint32_t)t);
            auto mrng = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(mr); };
            const uint16_t nObj = 60;
            memcpy(chRef[t] + 2040, &nObj, 2);
            for (int i = 0; i < 60; ++i) {
                float* sph = (float*)(chRef[t] + 16ULL * i);
                float* ext = (float*)(chRef[t] + 16ULL * (i + 60));
                sph[0] = mrng(-40.0f, 40.0f); sph[1] = mrng(-40.0f, 40.0f); sph[2] = mrng(-40.0f, 40.0f); sph[3] = mrng(0.5f, 20.0f);
                ext[0] = mrng(0.1f, 12.0f); ext[1] = mrng(0.1f, 12.0f); ext[2] = mrng(0.1f, 12.0f); ext[3] = 0.0f;
                const uint16_t slot = (uint16_t)(t * 60 + i);
                memcpy(chRef[t] + 2ULL * i + 1920, &slot, 2);
            }
            for (int f = 0; f < 8; ++f) {
                for (int k = 0; k < 32; ++k) plRef[t][f * 32 + k] = mrng(-1.0f, 1.0f);
                for (int k = 4; k < 8; ++k) plRef[t][f * 32 + k] = mrng(-25.0f, 25.0f);
                for (int k = 20; k < 24; ++k) plRef[t][f * 32 + k] = mrng(-25.0f, 25.0f);
                a3Ref[t][f] = (uint8_t)(f & 3);
                a4Ref[t][f] = (uint8_t)((f * 2) & 30);
            }
            std::vector<uint32_t> tmpVis(4096, 0u);
            uint8_t a1Tmp[48] = {}; void* pTmp = tmpVis.data(); memcpy(a1Tmp + 32, &pTmp, 8);
            o_FrustumChunk(a1Tmp, plRef[t], a3Ref[t], a4Ref[t], 8, chRef[t]);
            memcpy(&mtRef[t * 60 * 4], &tmpVis[t * 60 * 4], 60 * 4 * sizeof(uint32_t));
        }
        std::atomic<int> mtMm{0};
        std::thread th[4];
        for (int t = 0; t < 4; ++t) {
            th[t] = std::thread([&, t]() {
                uint8_t a1Local[48] = {}; void* pShared = visHook.data(); memcpy(a1Local + 32, &pShared, 8);
                for (int it = 0; it < 200; ++it) {
                    const float* r = hooked(a1Local, plRef[t], a3Ref[t], a4Ref[t], 8, chRef[t]);
                    if (r != plRef[t]) mtMm.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
        for (int t = 0; t < 4; ++t) th[t].join();
        if (memcmp(visHook.data(), mtRef.data(), 4 * 60 * 4 * sizeof(uint32_t)) != 0) mtMm.fetch_add(1, std::memory_order_relaxed);
        check(mtMm.load() == 0, "FrustumCullChunk 4-thread concurrent disjoint-slot calls (800 calls): %d mismatches", mtMm.load());
    }

#ifdef VERIFY_EQUIVALENCE
    const long long fv0 = g_vFrustum.verified.load(), fo0 = g_vFrustum.ok.load(), fm0 = g_vFrustum.mismatches.load();
    g_finTestCorrupt = 2048;
    fill_trial(trials[2]);
    std::fill(visHook.begin(), visHook.end(), 0u);
    hooked(a1Hook, planes, a3, a4, trials[2].nFr, chunk);
    g_finTestCorrupt = 0;
    const long long fm1 = g_vFrustum.mismatches.load();
    check(fv0 > 0 && fo0 == fv0 && fm0 == 0 && fm1 >= 1,
          "VERIFY FrustumCullChunk: clean ok=%lld/%lld mm=%lld, negative corrupt caught (%lld)", fo0, fv0, fm0, fm1);
    g_vFrustum.mismatches.store(0);
    g_verifyFail.store(false);
#endif

    // Hook integrity on 4th patch (FrustumCullChunk)
    uint8_t* pAt = g_feat[F_FRUSTUM].patchAt[3];
    const uint8_t sv = *pAt;
    DWORD op = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &op); *pAt ^= 0x5A;
    const bool det = !feat_intact(F_FRUSTUM) && strcmp(feat_state(F_FRUSTUM), "OVERWRITTEN") == 0;
    *pAt = sv; VirtualProtect(pAt, 1, op, &op);
    check(det && feat_intact(F_FRUSTUM), "frustum_avx2 4th hook integrity detects overwrite -> OVERWRITTEN, restores");
    (void)rf;
}

// ---------------------------------------------------------------- Test 2: cull_opt (TrimClear + BucketScan)
struct ScanCallParams {
    void* target;
    void* mgr;
    uint32_t viewIdx;
    uint16_t* o4;
    uint16_t* o5;
    uint16_t* o6;
};

static void* build_trim_caller()
{
    // void trim_call(void* target /*rcx*/, void* mgr /*rdx*/, void* visBuf /*r8*/)
    // push rsi (56); sub rsp, 8 (48 83 ec 08); mov rsi, rdx (48 89 d6); mov r9, rcx (49 89 c9);
    // xor edx, edx (31 d2); mov rax, r8 (4c 89 c0); mov ecx, 40960 (b9 00 a0 00 00); pxor xmm0, xmm0 (66 0f ef c0);
    // lea r10, [rip+5] (4c 8d 15 05 00 00 00); push r10 (41 52); jmp r9 (41 ff e1);
    // add rsp, 8 (48 83 c4 08); pop rsi (5e); ret (c3)
    static const uint8_t kCode[] = {
        0x56, 0x48, 0x83, 0xEC, 0x08, 0x48, 0x89, 0xD6, 0x49, 0x89, 0xC9,
        0x31, 0xD2, 0x4C, 0x89, 0xC0, 0xB9, 0x00, 0xA0, 0x00, 0x00,
        0x66, 0x0F, 0xEF, 0xC0, 0x4C, 0x8D, 0x15, 0x05, 0x00, 0x00, 0x00,
        0x41, 0x52, 0x41, 0xFF, 0xE1,
        0x48, 0x83, 0xC4, 0x08, 0x5E, 0xC3
    };
    uint8_t* p = (uint8_t*)VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(p, kCode, sizeof(kCode));
    FlushInstructionCache(GetCurrentProcess(), p, sizeof(kCode));
    return p;
}

static void* build_scan_caller()
{
    // uint64_t scan_call(ScanCallParams* p /*rcx*/)
    // Note: sub rsp, 0x3C200 done page-by-page (61 * 0x1000) so Windows guard page is never skipped!
    std::vector<uint8_t> c;
    auto em = [&](std::initializer_list<uint8_t> b) { c.insert(c.end(), b); };
    // Save 8 callee-saved GPRs (8 pushes -> rsp still 8 mod 16)
    em({0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57});
    // Stack alloc loop: mov eax, 61; loop: sub rsp, 0x1000; test [rsp], al; dec eax; jnz loop
    em({0xB8, 61, 0, 0, 0});                              // mov eax, 61 (0x3D000 bytes, leaves rsp 8 mod 16)
    size_t ltop = c.size();
    em({0x48, 0x81, 0xEC, 0x00, 0x10, 0x00, 0x00});       // sub rsp, 0x1000
    em({0x84, 0x04, 0x24});                               // test byte [rsp], al
    em({0xFF, 0xC8});                                     // dec eax
    int8_t disp = (int8_t)((int)ltop - (int)(c.size() + 2));
    em({0x75, (uint8_t)disp});                            // jnz ltop
    // Store rcx (&params) cleanly above the three 80KB output arrays ([rsp+0x3CF00]), load regs from rcx,
    // and set rbp = rsp + 0xF8 so after `push r10`, callee sees rbp == rsp_callee + 0x100 (matching CULL_SCAN prologue!).
    em({0x48, 0x89, 0x8C, 0x24, 0x00, 0xCF, 0x03, 0x00}); // mov [rsp+0x3CF00], rcx
    em({0x4C, 0x8B, 0x71, 0x08});                         // mov r14, [rcx+0x08] (mgr)
    em({0x44, 0x8B, 0x61, 0x10});                         // mov r12d, [rcx+0x10] (viewIdx)
    em({0x4D, 0x8B, 0x6E, 0x18});                         // mov r13, [r14+0x18] (mask)
    em({0x48, 0x8B, 0x01});                               // mov rax, [rcx+0x00] (target)
    em({0x48, 0x8D, 0xAC, 0x24, 0xF8, 0x00, 0x00, 0x00}); // lea rbp, [rsp+0xF8]
    size_t leaPos = c.size();
    em({0x4C, 0x8D, 0x15, 0, 0, 0, 0});                   // lea r10, [rip + after]
    em({0x41, 0x52});                                     // push r10  (rsp now 0 mod 16!)
    em({0xFF, 0xE0});                                     // jmp rax
    size_t after = c.size();
    int32_t leaDisp = (int32_t)(after - (leaPos + 7));
    memcpy(&c[leaPos + 3], &leaDisp, 4);
    // At after: `ret` popped r10, so rsp is rsp_callee + 8; bx=c6, si=c7, di=c8. Restore &params -> rbp.
    em({0x48, 0x8B, 0xAC, 0x24, 0x00, 0xCF, 0x03, 0x00}); // mov rbp, [rsp+0x3CF00]
    // Save r8 = (c6 | c7<<16 | c8<<32)
    em({0x0F, 0xB7, 0xC7});                               // movzx eax, di
    em({0x48, 0xC1, 0xE0, 0x10});                         // shl rax, 16
    em({0x66, 0x89, 0xF0});                               // mov ax, si
    em({0x48, 0xC1, 0xE0, 0x10});                         // shl rax, 16
    em({0x66, 0x89, 0xD8});                               // mov ax, bx
    em({0x49, 0x89, 0xC0});                               // mov r8, rax
    // o4 = c7 items from [rsp+0x58] ([rsp_callee+0x60]) -> [rbp+0x18]
    em({0x0F, 0xB7, 0xCE});                               // movzx ecx, si
    em({0x48, 0x8D, 0x74, 0x24, 0x58});                   // lea rsi, [rsp+0x58]
    em({0x48, 0x8B, 0x7D, 0x18});                         // mov rdi, [rbp+0x18]
    em({0xF3, 0x66, 0xA5});                               // rep movsw
    // o5 = c6 items from [rsp+0x14058] ([rsp_callee+0x14060]) -> [rbp+0x20]
    em({0x0F, 0xB7, 0xCB});                               // movzx ecx, bx
    em({0x48, 0x8D, 0xB4, 0x24, 0x58, 0x40, 0x01, 0x00}); // lea rsi, [rsp+0x14058]
    em({0x48, 0x8B, 0x7D, 0x20});                         // mov rdi, [rbp+0x20]
    em({0xF3, 0x66, 0xA5});                               // rep movsw
    // o6 = c8 items from [rsp+0x28058] ([rsp_callee+0x28060]) -> [rbp+0x28]
    em({0x4C, 0x89, 0xC0});                               // mov rax, r8
    em({0x48, 0xC1, 0xE8, 0x20});                         // shr rax, 32
    em({0x0F, 0xB7, 0xC8});                               // movzx ecx, ax
    em({0x48, 0x8D, 0xB4, 0x24, 0x58, 0x80, 0x02, 0x00}); // lea rsi, [rsp+0x28058]
    em({0x48, 0x8B, 0x7D, 0x28});                         // mov rdi, [rbp+0x28]
    em({0xF3, 0x66, 0xA5});                               // rep movsw
    em({0x4C, 0x89, 0xC0});                               // mov rax, r8 (return packed)
    em({0x48, 0x81, 0xC4, 0x00, 0xD0, 0x03, 0x00});       // add rsp, 0x3D000
    em({0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C, 0x5F, 0x5E, 0x5D, 0x5B, 0xC3});
    uint8_t* p = (uint8_t*)VirtualAlloc(nullptr, c.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(p, c.data(), c.size());
    FlushInstructionCache(GetCurrentProcess(), p, c.size());
    return p;
}

static void test_cull_opt(uint8_t* base)
{
    printf("\n[cull_opt (TrimClear + BucketScan)]\n");
    g_feat[F_CULLOPT].requested = 1;
    check(cullopt_setup(base, true), "cullopt_setup installed (TrimClear +0x%X, BucketScan +0x%X)", g_res.cullTrim, g_res.cullScan);

    typedef void (*PFN_TrimCall)(void*, void*, void*);
    typedef uint64_t (*PFN_ScanCall)(ScanCallParams*);
    auto trimCall = (PFN_TrimCall)build_trim_caller();
    auto scanCall = (PFN_ScanCall)build_scan_caller();

    std::vector<uint8_t> mgr(64, 0);
    std::vector<uint8_t> meta(40960 * 16, 0);
    std::vector<uint32_t> mask(1280, 0);
    std::vector<uint8_t> visA(40960 * 16, 0x77);
    std::vector<uint8_t> visB(40960 * 16, 0x55);
    void* pMeta = meta.data(); void* pMask = mask.data(); void* pVis = visA.data();
    memcpy(mgr.data() + 0x10, &pMeta, 8);
    memcpy(mgr.data() + 0x18, &pMask, 8);
    memcpy(mgr.data() + 0x20, &pVis, 8);

    const uint8_t savedTrimExit = temp_patch_ret(base + g_res.cullTrimExit);
    const uint8_t savedScanExit = temp_patch_ret(base + g_res.cullScanExit);

    // 1. TrimClear frame 1: full clear (new buf/mgr)
    mask[0] = 0x5u; mask[1279] = 0x80000000u;
    trimCall(base + g_res.cullTrim, mgr.data(), visA.data());
    bool f1AllZero = true;
    for (uint8_t b : visA) if (b != 0) { f1AllZero = false; break; }
    check(f1AllZero, "TrimClear frame 1 (new buffer): cleared full 640 KB");

    // 2. TrimClear frame 2: sparse clear + slot freed between frames (mask[1279] cleared from frame 1 -> still cleared via prevMask!)
    //    Write nonzero to slots 0, 2 (in curMask), 40959 (was in prevMask), and sentinel byte in slot 100 (never active, skipped in perf)
    memset(visA.data() + 0 * 16, 0x33, 16);
    memset(visA.data() + 2 * 16, 0x44, 16);
    memset(visA.data() + 40959 * 16, 0x55, 16);
#ifndef VERIFY_EQUIVALENCE
    visA[100 * 16] = 0xEE;   // sentinel: outside (curMask | prevMask) -> skipped in perf build
#endif
    mask[0] = 0x5u; mask[1279] = 0u;
    trimCall(base + g_res.cullTrim, mgr.data(), visA.data());
    bool f2Ok = true;
    for (int s : {0, 2, 40959})
        for (int k = 0; k < 16; ++k) if (visA[s * 16 + k] != 0) f2Ok = false;
#ifndef VERIFY_EQUIVALENCE
    check(f2Ok && visA[100 * 16] == 0xEE, "TrimClear frame 2: cleared curMask + freed prevMask slots, skipped inactive slot 100");
    visA[100 * 16] = 0;
#else
    check(f2Ok, "TrimClear frame 2 (verify): cleared curMask + freed prevMask slots, full-buffer check PASS");
#endif

    // 3. Buffer pointer change triggers full clear even with empty mask
    pVis = visB.data();
    memcpy(mgr.data() + 0x20, &pVis, 8);
    std::fill(mask.begin(), mask.end(), 0u);
    trimCall(base + g_res.cullTrim, mgr.data(), visB.data());
    bool chgZero = true;
    for (uint8_t b : visB) if (b != 0) { chgZero = false; break; }
    check(chgZero, "TrimClear buffer switch triggers full clear");

    // 4. Runtime OFF -> original 40960x16B loop clears dirty byte in inactive slot; toggle ON resets shadow
    pVis = visA.data(); memcpy(mgr.data() + 0x20, &pVis, 8);
    visA[500 * 16] = 0xAA;
    feature_set(F_CULLOPT, false);
    trimCall(base + g_res.cullTrim, mgr.data(), visA.data());
    check(visA[500 * 16] == 0, "TrimClear runtime OFF -> original loop clears entire buffer");
    feature_set(F_CULLOPT, true);
    memset(visA.data(), 0x11, visA.size());
    trimCall(base + g_res.cullTrim, mgr.data(), visA.data());
    bool reonZero = true;
    for (uint8_t b : visA) if (b != 0) { reonZero = false; break; }
    check(reonZero, "TrimClear runtime OFF->ON shadow reset performs full clear on 1st ON call");

    // 5. BucketScan equivalence through real patched entry vs real original loop (runtime OFF)
    std::vector<uint16_t> o4(40960), o5(40960), o6(40960), g4(40960), g5(40960), g6(40960);
    std::mt19937 rng(0xB0C47080u);
    int scanMm = 0;
    for (int tc = 0; tc < 12; ++tc) {
        std::fill(mask.begin(), mask.end(), 0u);
        memset(visA.data(), 0, visA.size());
        const uint32_t view = (uint32_t)(tc % 4);
        if (tc == 0) {
            // empty
        } else if (tc == 1) {
            // boundaries: 0, 31, 32, 40959 with types 0, 1, 2, 3
            uint32_t bslots[4] = {0, 31, 32, 40959};
            for (int k = 0; k < 4; ++k) {
                uint32_t s = bslots[k];
                mask[s >> 5] |= 1u << (s & 31);
                ((uint32_t*)visA.data())[view + 4 * s] = (k == 3) ? 1u : (uint32_t)(k + 1);
                meta[s * 16 + 2] = (uint8_t)k;
            }
        } else {
            for (uint32_t s = 0; s < 40960; s += (tc & 1) ? 1 : 17) {
                if ((rng() % 5) == 0) {
                    mask[s >> 5] |= 1u << (s & 31);
                    if (rng() & 1) ((uint32_t*)visA.data())[view + 4 * s] = 1u + (rng() % 3);
                    meta[s * 16 + 2] = (uint8_t)(rng() % 5);
                }
            }
        }
        ScanCallParams spOn = {base + g_res.cullScan, mgr.data(), view, g4.data(), g5.data(), g6.data()};
        ScanCallParams spOff = {base + g_res.cullScan, mgr.data(), view, o4.data(), o5.data(), o6.data()};
        feature_set(F_CULLOPT, false);
        const uint64_t rOff = scanCall(&spOff);
        feature_set(F_CULLOPT, true);
        const uint64_t rOn = scanCall(&spOn);
        const uint16_t c6 = (uint16_t)(rOff & 0xFFFF), c7 = (uint16_t)((rOff >> 16) & 0xFFFF), c8 = (uint16_t)((rOff >> 32) & 0xFFFF);
        if (rOn != rOff ||
            (c7 && memcmp(g4.data(), o4.data(), c7 * 2) != 0) ||
            (c6 && memcmp(g5.data(), o5.data(), c6 * 2) != 0) ||
            (c8 && memcmp(g6.data(), o6.data(), c8 * 2) != 0)) {
            ++scanMm;
        }
    }
    check(scanMm == 0, "BucketScan patched stub matches real original loop across 12 cases (empty/boundary/dense/all types): %d mismatches", scanMm);

#ifdef VERIFY_EQUIVALENCE
    const long long cv0 = g_vCullOpt.verified.load(), co0 = g_vCullOpt.ok.load(), cm0 = g_vCullOpt.mismatches.load();
    g_finTestCorrupt = 4096;
    mask[0] = 1u; ((uint32_t*)visA.data())[0] = 1u; meta[2] = 2;
    ScanCallParams spNeg = {base + g_res.cullScan, mgr.data(), 0, g4.data(), g5.data(), g6.data()};
    scanCall(&spNeg);
    g_finTestCorrupt = 0;
    const long long cm1 = g_vCullOpt.mismatches.load();
    check(cv0 > 0 && co0 == cv0 && cm0 == 0 && cm1 >= 1,
          "VERIFY cull_opt: clean ok=%lld/%lld mm=%lld, negative corrupt caught (%lld)", co0, cv0, cm0, cm1);
    g_vCullOpt.mismatches.store(0);
    g_finTestCorrupt = 131072;
    trimCall(base + g_res.cullTrim, mgr.data(), visA.data());
    g_finTestCorrupt = 0;
    const long long cm2 = g_vCullOpt.mismatches.load();
    check(cm2 >= 1, "VERIFY cull_opt TrimClear: negative corrupt bit 131072 caught (%lld)", cm2);
    g_vCullOpt.mismatches.store(0);
    g_verifyFail.store(false);
#endif

    restore_byte(base + g_res.cullTrimExit, savedTrimExit);
    restore_byte(base + g_res.cullScanExit, savedScanExit);
    VirtualFree((void*)trimCall, 0, MEM_RELEASE);
    VirtualFree((void*)scanCall, 0, MEM_RELEASE);

    // Integrity check (both TrimClear & BucketScan)
    for (int pi = 0; pi < 2; ++pi) {
        uint8_t* pAt = g_feat[F_CULLOPT].patchAt[pi];
        const uint8_t sv = *pAt;
        DWORD op = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &op); *pAt ^= 0x5A;
        const bool det = !feat_intact(F_CULLOPT) && strcmp(feat_state(F_CULLOPT), "OVERWRITTEN") == 0;
        *pAt = sv; VirtualProtect(pAt, 1, op, &op);
        check(det && feat_intact(F_CULLOPT), "cull_opt patch #%d integrity detects overwrite -> OVERWRITTEN, restores", pi);
    }
}

// ---------------------------------------------------------------- Test 3: skinning_avx2 (QsToMat4 + SkinLoop)
struct SkinCallParams {
    void* target;
    int32_t layout;
    const uint16_t* boneIdx;
    const uint8_t* skelObj;
    const float* invBind;
    float* dst;
    uint64_t count;
    const float* defaultTf;
    const __m128* worldRows;
};

static void* build_skin_caller(void** outAfter)
{
    std::vector<uint8_t> c;
    auto em = [&](std::initializer_list<uint8_t> b) { c.insert(c.end(), b); };
    // Save 8 GPRs (8*8 = 64 -> rsp still 8 mod 16)
    em({0x53, 0x55, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57});
    em({0x48, 0x89, 0xCD});                               // mov rbp, rcx (&params)
    // Reserve 0x268 stack: entry rsp=8 mod 16 -> 8 pushes -> sub 0x268 gives rsp=0 mod 16 directly (real x64 shadow space!).
    em({0x48, 0x81, 0xEC, 0x68, 0x02, 0x00, 0x00});       // sub rsp, 0x268
    // Save xmm6..xmm15 at [rsp+0xC0..0x15F] (16-byte aligned since rsp % 16 == 0; disjoint from Retail [rsp+0x190]!).
    for (int xr = 6; xr <= 15; ++xr) {
        uint8_t rex = xr >= 8 ? 0x44 : 0x40;
        uint8_t reg = (uint8_t)(xr & 7);
        uint32_t off = (uint32_t)(0xC0 + (xr - 6) * 16);
        if (rex != 0x40) em({rex});
        em({0x0F, 0x29, (uint8_t)(0x84 | (reg << 3)), 0x24});
        em({(uint8_t)(off & 0xFF), (uint8_t)(off >> 8), 0, 0});
    }
    // Load worldRows -> xmm11, xmm12, xmm13; zero -> xmm6; 1.0f -> xmm14, xmm15
    em({0x48, 0x8B, 0x45, 0x40});                         // mov rax, [rbp+0x40] (worldRows)
    em({0x44, 0x0F, 0x10, 0x18});                         // movups xmm11, [rax+0]
    em({0x44, 0x0F, 0x10, 0x60, 0x10});                   // movups xmm12, [rax+16]
    em({0x44, 0x0F, 0x10, 0x68, 0x20});                   // movups xmm13, [rax+32]
    em({0x0F, 0x57, 0xF6});                               // xorps xmm6, xmm6
    em({0xB8, 0x00, 0x00, 0x80, 0x3F});                   // mov eax, 0x3F800000
    em({0x66, 0x44, 0x0F, 0x6E, 0xF0});                   // movd xmm14, eax
    em({0x45, 0x0F, 0x28, 0xFE});                         // movaps xmm15, xmm14
    // Set [rsp+0x20] and [rbp] frame safety? Wait: skinExit does 'mov rbx, [rsp+0x20]', so write 0 at [rsp+0x20]
    em({0x48, 0xC7, 0x44, 0x24, 0x20, 0, 0, 0, 0});       // mov qword [rsp+0x20], 0
    // Set return addr push after layout branch (jmp rel8)
    // Layout dispatch: cmp dword [rbp+8], 0; jnz retail
    em({0x83, 0x7D, 0x08, 0x00});                         // cmp dword [rbp+8], 0
    size_t jzPos = c.size();
    em({0x75, 0});                                        // jnz retail_layout
    // Bench Layout 0: rdi=boneIdx(+0x10), r14=skelObj(+0x18), r13=invBind+0x20(+0x20), rsi=dst-invBind(+0x28), r15=count(+0x30), r12=defaultTf(+0x38)
    em({0x48, 0x8B, 0x7D, 0x10});                         // mov rdi, [rbp+0x10]
    em({0x4C, 0x8B, 0x75, 0x18});                         // mov r14, [rbp+0x18]
    em({0x4C, 0x8B, 0x6D, 0x20});                         // mov r13, [rbp+0x20]
    em({0x48, 0x8B, 0x75, 0x28});                         // mov rsi, [rbp+0x28]
    em({0x4C, 0x29, 0xEE});                               // sub rsi, r13        (rsi = dst - invBind)
    em({0x49, 0x83, 0xC5, 0x20});                         // add r13, 0x20       (r13 = invBind + 0x20)
    em({0x4C, 0x8B, 0x7D, 0x30});                         // mov r15, [rbp+0x30]
    em({0x4C, 0x8B, 0x65, 0x38});                         // mov r12, [rbp+0x38]
    size_t jmpGoPos = c.size();
    em({0xEB, 0});                                        // jmp go
    // Retail Layout 1: rsi=boneIdx, r15=skelObj, r14=invBind+0x20, rdi=dst-invBind, r12=count, r13=defaultTf
    c[jzPos + 1] = (uint8_t)(c.size() - (jzPos + 2));
    em({0x48, 0x8B, 0x75, 0x10});                         // mov rsi, [rbp+0x10]
    em({0x4C, 0x8B, 0x7D, 0x18});                         // mov r15, [rbp+0x18]
    em({0x4C, 0x8B, 0x75, 0x20});                         // mov r14, [rbp+0x20]
    em({0x48, 0x8B, 0x7D, 0x28});                         // mov rdi, [rbp+0x28]
    em({0x4C, 0x29, 0xF7});                               // sub rdi, r14        (rdi = dst - invBind)
    em({0x49, 0x83, 0xC6, 0x20});                         // add r14, 0x20       (r14 = invBind + 0x20)
    em({0x4C, 0x8B, 0x65, 0x30});                         // mov r12, [rbp+0x30]
    em({0x4C, 0x8B, 0x6D, 0x38});                         // mov r13, [rbp+0x38]
    // Note: in Retail original OFF path, o_CalcBone/o_QsToMat4 use [rbp - 0x10]! Give valid writable scratch to rbp right before call!
    c[jmpGoPos + 1] = (uint8_t)(c.size() - (jmpGoPos + 2));
    // Target uses [rbp - 0x10..+0x2F] inside original get4x4ColumnMajor call (`lea rdx, [rbp - 0x10]`), AND our thunk shouldn't rely on rbp for cleanup!
    // Save original rbp slot at [rsp+0x170], point rbp to [rsp+0x60] (writable 16-byte aligned scratch: rbp-0x10 = rsp+0x50..rsp+0x8F!), and load target into rax BEFORE changing rbp!
    em({0x48, 0x89, 0xAC, 0x24, 0x70, 0x01, 0x00, 0x00}); // mov [rsp+0x170], rbp
    em({0x48, 0x8B, 0x45, 0x00});                         // mov rax, [rbp+0x00] (target)
    em({0x48, 0x8D, 0x6C, 0x24, 0x60});                   // lea rbp, [rsp+0x60] (16B-aligned since rsp%16==0; rbp-0x10..rbp+0x2F writable!)
    em({0xFF, 0xE0});                                     // jmp rax (skinExit jumps directly to `after`)
    size_t after = c.size();
    for (int xr = 6; xr <= 15; ++xr) {
        uint8_t rex = xr >= 8 ? 0x44 : 0x40;
        uint8_t reg = (uint8_t)(xr & 7);
        uint32_t off = (uint32_t)(0xC0 + (xr - 6) * 16);
        if (rex != 0x40) em({rex});
        em({0x0F, 0x28, (uint8_t)(0x84 | (reg << 3)), 0x24});
        em({(uint8_t)(off & 0xFF), (uint8_t)(off >> 8), 0, 0});
    }
    em({0x48, 0x81, 0xC4, 0x68, 0x02, 0x00, 0x00});       // add rsp, 0x268
    em({0x41, 0x5F, 0x41, 0x5E, 0x41, 0x5D, 0x41, 0x5C, 0x5F, 0x5E, 0x5D, 0x5B, 0xC3});
    uint8_t* p = (uint8_t*)VirtualAlloc(nullptr, c.size(), MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    memcpy(p, c.data(), c.size());
    FlushInstructionCache(GetCurrentProcess(), p, c.size());
    *outAfter = p + after;
    return p;
}

static void test_skinning(uint8_t* base)
{
    printf("\n[skinning_avx2 (QsToMat4 + SkinLoop)]\n");
    g_feat[F_SKINNING].requested = 1;
    check(skinning_setup(base, true) && o_QsToMat4 != nullptr,
          "skinning_setup installed (QsToMat4 +0x%X, SkinLoop +0x%X, layout=%u, trans=%u)",
          kHookQsToMat4.rva, g_res.skinPatch, g_res.skinRegLayout, g_res.skinTranspose4x3);

    // 1. QsToMat4 1,000 random + edge cases (-0.0, 0, neg scale, non-unit quat, NaN/Inf) x default + FTZ|DAZ
    auto fnQs = (PFN_QsToMat4)(base + g_res.qsToMat4);
    std::mt19937 rng(0x541A0802u);
    auto rf = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(rng); };
    alignas(16) float qs[12], mRef[16], mGot[16];
    int qmMm = 0;
    const unsigned oldMxcsr = _mm_getcsr();
    for (int t = 0; t < 1100; ++t) {
        if (t < 8) {
            for (int k = 0; k < 12; ++k) qs[k] = (t & 1) ? -0.0f : 0.0f;
            if (t == 2) { qs[8] = -1.5f; qs[9] = 0.0f; qs[10] = -0.0f; qs[4] = 0.5f; qs[7] = 0.866f; }
            if (t == 3) { qs[5] = std::numeric_limits<float>::infinity(); qs[9] = 0.0f; }
            if (t == 4) { qs[6] = std::numeric_limits<float>::quiet_NaN(); qs[8] = 1.0f; }
            if (t >= 5) { qs[0] = -1.0f; qs[3] = 42.0f; qs[4] = 0.2f; qs[5] = -0.3f; qs[6] = 0.4f; qs[7] = 0.8f; qs[8] = -2.0f; qs[9] = 1.5f; qs[10] = 0.5f; }
        } else {
            for (int k = 0; k < 12; ++k) qs[k] = rf(-4.0f, 4.0f);
        }
        _mm_setcsr((t & 1) ? 0x9FC0u : 0x1F80u);
        o_QsToMat4(qs, mRef);
        fnQs(qs, mGot);
        if (memcmp(mRef, mGot, 64) != 0) ++qmMm;
    }
    _mm_setcsr(oldMxcsr);
    check(qmMm == 0, "QsToMat4 hooked vs original across 1,100 trials (edge cases + FTZ|DAZ): %d mismatches", qmMm);

    // QsToMat4 in-place aliasing (qs == out)
    {
        alignas(16) float bufRef[16] = {1.0f, -2.0f, 3.0f, 0.0f, 0.2f, -0.3f, 0.4f, 0.8f, 1.2f, 0.8f, 1.5f, 0.0f, 0, 0, 0, 0};
        alignas(16) float bufGot[16];
        memcpy(bufGot, bufRef, sizeof(bufRef));
        o_QsToMat4(bufRef, bufRef);
        fnQs(bufGot, bufGot);
        check(memcmp(bufRef, bufGot, 64) == 0, "QsToMat4 in-place (qs == out) matches original");
    }

    // 2. Real SkinLoop patched vs real unpatched game loop (including dirty bones + nullptr pose!)
    typedef void (*PFN_SkinCall)(SkinCallParams*);
    void* skinAfter = nullptr;
    auto skinCall = (PFN_SkinCall)build_skin_caller(&skinAfter);
    uint8_t savedExit12[12] = {};
    temp_patch_jmp(base + g_res.skinExit, skinAfter, savedExit12);

    // Build 1 skeleton (32 bones, parent hierarchy) + 2 poses (Pose0 has dirty bones triggering calculateBoneModelSpace, Pose1 clean, Pose2 = nullptr)
    const int kBones = 32;
    alignas(16) uint8_t skelMeta[64] = {};
    int32_t nb = kBones;
    std::vector<int16_t> parents(kBones, -1);
    for (int i = 1; i < kBones; ++i) parents[i] = (int16_t)(i - 1 - (i % 3 ? 0 : 1));
    void* pParents = parents.data();
    memcpy(skelMeta + 0x18, &pParents, 8);
    memcpy(skelMeta + 0x30, &nb, 4);

    alignas(16) float local0[kBones * 12], model0[kBones * 12], local1[kBones * 12], model1[kBones * 12];
    alignas(16) uint32_t flags0[kBones] = {}, flags1[kBones] = {};
    for (int i = 0; i < kBones; ++i) {
        for (int p = 0; p < 2; ++p) {
            float* L = (p == 0 ? local0 : local1) + i * 12;
            float* M = (p == 0 ? model0 : model1) + i * 12;
            L[0] = rf(-2.0f, 2.0f); L[1] = rf(-2.0f, 2.0f); L[2] = rf(-2.0f, 2.0f); L[3] = 0.0f;
            float qx = rf(-0.5f, 0.5f), qy = rf(-0.5f, 0.5f), qz = rf(-0.5f, 0.5f), qw = rf(0.3f, 1.0f);
            float inv = 1.0f / sqrtf(qx * qx + qy * qy + qz * qz + qw * qw);
            L[4] = qx * inv; L[5] = qy * inv; L[6] = qz * inv; L[7] = qw * inv;
            L[8] = rf(0.5f, 1.5f); L[9] = rf(0.5f, 1.5f); L[10] = rf(0.5f, 1.5f); L[11] = 0.0f;
            memcpy(M, L, 48);
        }
    }
    alignas(16) uint8_t pose0[64] = {}, pose1[64] = {};
    void* pSk = skelMeta;
    auto init_pose = [&](uint8_t* P, float* L, float* M, uint32_t* F) {
        memcpy(P + 0x00, &pSk, 8);
        memcpy(P + 0x08, &L, 8);
        memcpy(P + 0x18, &M, 8);
        memcpy(P + 0x28, &F, 8);
    };
    init_pose(pose0, local0, model0, flags0);
    init_pose(pose1, local1, model1, flags1);

    // SkelObj has pose pointers at 560 * poseIdx + 328 (0 -> pose0, 1 -> pose1, 2 -> nullptr)
    std::vector<uint8_t> skelObj(560 * 4 + 512, 0);
    void* pp0 = pose0; void* pp1 = pose1;
    memcpy(skelObj.data() + 328 + 560 * 0, &pp0, 8);
    memcpy(skelObj.data() + 328 + 560 * 1, &pp1, 8);

    alignas(16) float defaultTf[12] = {1.0f, -2.0f, 3.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f};
    const int nEntries = 48;
    std::vector<uint16_t> boneIdx(nEntries);
    alignas(16) std::vector<float> invBind(nEntries * 12);
    for (int k = 0; k < nEntries; ++k) {
        const uint16_t pi = (k % 5 == 4) ? 2 : (k & 1);
        const uint16_t bi = (uint16_t)((k * 5 + 3) % kBones);
        boneIdx[k] = (uint16_t)((pi << 12) | bi);
        for (int j = 0; j < 12; ++j) invBind[k * 12 + j] = rf(-3.0f, 3.0f);
    }
    alignas(16) __m128 worldRows[3] = {
        _mm_set_ps(1.1f, -0.2f, 0.3f, 0.9f),
        _mm_set_ps(-2.2f, 0.8f, 0.1f, -0.4f),
        _mm_set_ps(3.3f, -0.1f, 0.95f, 0.25f)
    };

    alignas(16) std::vector<float> dstOff(nEntries * 12, 0.0f), dstOn(nEntries * 12, 0.0f);
    std::vector<float> model0Saved(model0, model0 + kBones * 12);

    auto reset_poses = [&]() {
        memcpy(model0, model0Saved.data(), kBones * 48);
        for (int i = 0; i < kBones; ++i) { flags0[i] = (i >= 5) ? 2u : 0u; flags1[i] = 0u; }
    };

    SkinCallParams spOff = {base + g_res.skinPatch, (int32_t)g_res.skinRegLayout, boneIdx.data(), skelObj.data(),
                            invBind.data(), dstOff.data(), (uint64_t)nEntries, defaultTf, worldRows};
    SkinCallParams spOn  = {base + g_res.skinPatch, (int32_t)g_res.skinRegLayout, boneIdx.data(), skelObj.data(),
                            invBind.data(), dstOn.data(),  (uint64_t)nEntries, defaultTf, worldRows};

    int loopMm = 0;
    for (int pass = 0; pass < 2; ++pass) {
        _mm_setcsr(pass ? 0x9FC0u : 0x1F80u);
        reset_poses();
        feature_set(F_SKINNING, false);
        skinCall(&spOff);
        reset_poses();
        feature_set(F_SKINNING, true);
        skinCall(&spOn);
        if (memcmp(dstOff.data(), dstOn.data(), nEntries * 48) != 0) ++loopMm;
    }
    _mm_setcsr(oldMxcsr);
    check(loopMm == 0, "SkinLoop patched ON vs real game OFF (dirty bones + nullptr pose + L%u/T%u, default+FTZ|DAZ): %d mismatches",
          g_res.skinRegLayout, g_res.skinTranspose4x3, loopMm);

    // SkinLoop count == 0 check (the unpatched game loop at skinPatch is post-guard do..while; verify hooked entry handles count==0 safely)
    {
        std::vector<float> dstZeroOn(16, 119.0f), dstZeroInit(16, 119.0f);
        SkinCallParams spZOn = spOn;
        spZOn.count = 0;
        spZOn.dst = dstZeroOn.data();
        feature_set(F_SKINNING, true);
        skinCall(&spZOn);
        check(dstZeroOn == dstZeroInit, "SkinLoop count==0 returns cleanly without writing dst");
    }

    // C-C4 v2: 2-bone AVX2 fast-path + tail + mixed clean/dirty/nullPose + -0.0/NaN/Inf + FTZ|DAZ across counts 1,2,3,16,17,64
    {
        const uint64_t kCounts[] = {1, 2, 3, 16, 17, 64};
        std::vector<uint16_t> bi64(64);
        alignas(16) std::vector<float> ib64(64 * 12), dOff64(64 * 12), dOn64(64 * 12);
        std::vector<float> local0Saved(local0, local0 + kBones * 12);
        std::vector<float> model1Saved(model1, model1 + kBones * 12);
        for (int k = 0; k < 64; ++k) {
            const uint16_t pi = (k % 7 == 0) ? 2 : (k % 3 == 0 ? 0 : 1);
            const uint16_t bi = (uint16_t)((k * 5 + 1) % kBones);
            bi64[k] = (uint16_t)((pi << 12) | bi);
            for (int j = 0; j < 12; ++j) ib64[k * 12 + j] = rf(-3.0f, 3.0f);
        }
        // Inject -0.0f, NaN, Inf into clean pose1 bones exercised by the 2-bone YMM path
        model1[1 * 12 + 0] = -0.0f;
        model1[1 * 12 + 5] = std::numeric_limits<float>::quiet_NaN();
        model1[2 * 12 + 4] = std::numeric_limits<float>::infinity();
        model1[2 * 12 + 8] = -0.0f;
        ib64[3 * 12 + 2] = -0.0f;
        std::vector<float> model1Edge(model1, model1 + kBones * 12);
        int multiMm = 0;
        for (int pass = 0; pass < 2; ++pass) {
            _mm_setcsr(pass ? 0x9FC0u : 0x1F80u);
            for (uint64_t cnt : kCounts) {
                std::fill(dOff64.begin(), dOff64.end(), 0.0f);
                std::fill(dOn64.begin(), dOn64.end(), 0.0f);
                reset_poses();
                memcpy(model1, model1Edge.data(), kBones * 48);
                SkinCallParams pOff = spOff; pOff.boneIdx = bi64.data(); pOff.invBind = ib64.data(); pOff.dst = dOff64.data(); pOff.count = cnt;
                SkinCallParams pOn  = spOn;  pOn.boneIdx  = bi64.data(); pOn.invBind  = ib64.data(); pOn.dst  = dOn64.data();  pOn.count  = cnt;
                feature_set(F_SKINNING, false);
                skinCall(&pOff);
                reset_poses();
                memcpy(model1, model1Edge.data(), kBones * 48);
                feature_set(F_SKINNING, true);
                skinCall(&pOn);
                if (memcmp(dOff64.data(), dOn64.data(), (size_t)cnt * 48) != 0) ++multiMm;
            }
        }
        _mm_setcsr(oldMxcsr);
        memcpy(local0, local0Saved.data(), kBones * 48);
        memcpy(model1, model1Saved.data(), kBones * 48);
        check(multiMm == 0, "C-C4 v2 2-bone AVX2 counts {1,2,3,16,17,64} (mixed/edge/-0.0/NaN/Inf + FTZ|DAZ): %d mismatches", multiMm);
    }

#ifdef VERIFY_EQUIVALENCE
    const long long sv0 = g_vSkinning.verified.load(), so0 = g_vSkinning.ok.load(), sm0 = g_vSkinning.mismatches.load();
    g_finTestCorrupt = 8192;
    reset_poses();
    skinCall(&spOn);
    g_finTestCorrupt = 0;
    const long long sm1 = g_vSkinning.mismatches.load();
    check(sv0 > 0 && so0 == sv0 && sm0 == 0 && sm1 >= 1,
          "VERIFY skinning_avx2: clean ok=%lld/%lld mm=%lld, negative corrupt caught (%lld)", so0, sv0, sm0, sm1);
    g_vSkinning.mismatches.store(0);
    g_verifyFail.store(false);
#endif

    restore_bytes(base + g_res.skinExit, savedExit12, 12);
    VirtualFree((void*)skinCall, 0, MEM_RELEASE);

    // Hook integrity on both QsToMat4 and SkinLoop patch
    for (int pi = 0; pi < 2; ++pi) {
        uint8_t* pAt = g_feat[F_SKINNING].patchAt[pi];
        const uint8_t sv = *pAt;
        DWORD op = 0; VirtualProtect(pAt, 1, PAGE_EXECUTE_READWRITE, &op); *pAt ^= 0x5A;
        const bool det = !feat_intact(F_SKINNING) && strcmp(feat_state(F_SKINNING), "OVERWRITTEN") == 0;
        *pAt = sv; VirtualProtect(pAt, 1, op, &op);
        check(det && feat_intact(F_SKINNING), "skinning_avx2 patch #%d integrity detects overwrite -> OVERWRITTEN, restores", pi);
    }
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    const wchar_t* path = argc > 1 && _stricmp(argv[1], "retail") == 0 ? swiftcast_retail_exe() : swiftcast_bench_exe();
    uint8_t* base = test_map_and_resolve(path, false, g_tlsPad, sizeof(g_tlsPad));
    if (!base) return 2;

    test_frustum_chunk(base);
    test_cull_opt(base);
    test_skinning(base);

#ifdef VERIFY_EQUIVALENCE
    // pose_space_verify n = 1263 large-bone shadow buffer check (verifies fix for n >= 1260 overflow)
    if (pose_setup(base, true)) {
        const int32_t kBigN = 1263;
        std::vector<int16_t> bPar(kBigN, -1);
        alignas(16) uint8_t bSkel[0x40] = {};
        *(const int16_t**)(bSkel + 0x18) = bPar.data();
        *(int32_t*)(bSkel + 0x30) = kBigN;
        float* bSrc  = (float*)_aligned_malloc((size_t)kBigN * 48, 16);
        float* bDstL = (float*)_aligned_malloc((size_t)kBigN * 48, 16);
        float* bDstM = (float*)_aligned_malloc((size_t)kBigN * 48, 16);
        uint32_t* bFl = (uint32_t*)_aligned_malloc((size_t)kBigN * 4, 16);
        memset(bDstL, 0, (size_t)kBigN * 48);
        memset(bDstM, 0, (size_t)kBigN * 48);
        memset(bFl, 0, (size_t)kBigN * 4);
        for (int i = 0; i < kBigN * 12; ++i) bSrc[i] = (float)((i % 17) - 8) * 0.25f;
        const uint8_t* bArr = (const uint8_t*)bSrc;
        alignas(16) uint8_t bPose[0x40] = {};
        *(uint8_t**)bPose = bSkel;
        *(uint8_t**)(bPose + 0x08) = (uint8_t*)bDstL;
        *(uint8_t**)(bPose + 0x18) = (uint8_t*)bDstM;
        *(uint32_t**)(bPose + 0x28) = bFl;
        const long long pm0 = g_vPose.mismatches.load(), pv0 = g_vPose.verified.load();
        auto fnL = (PFN_Pose)(base + kHookPose.rva);
        auto fnM = (PFN_Pose)(base + kHookPoseModel.rva);
        fnL(bPose, (const uint8_t*)&bArr);
        fnM(bPose, (const uint8_t*)&bArr);
        check(g_vPose.verified.load() >= pv0 + 2 && g_vPose.mismatches.load() == pm0,
              "VERIFY pose_space_verify n=1263 (Local + Model) verified cleanly without shadow overflow");
        _aligned_free(bSrc); _aligned_free(bDstL); _aligned_free(bDstM); _aligned_free(bFl);
    }
#endif

    // C-C3: BoneSpinlock multi-threaded contention + runtime toggle + VERIFY check
    {
        g_feat[F_BONESPIN].requested = 1;
        check(bone_spin_install(base, {true, true, true, true}), "bone_spin_install succeeded");
        // DONT_RESOLVE_DLL_REFERENCES leaves the game's IAT unresolved, so exercise SwitchToThread fallback offline.
        o_BoneYieldThunk = nullptr;
        auto fnSpin = (PFN_BoneSpinAcquire)(base + kHookBoneSpin.rva);
        volatile long lock = 0;
        long long sharedCounter = 0;
        auto worker = [&](int iters) {
            for (int i = 0; i < iters; ++i) {
                fnSpin(&lock);
                ++sharedCounter;
                _InterlockedExchange(&lock, 0L);
            }
        };
        std::vector<HANDLE> ths;
        struct SpinCtx { PFN_BoneSpinAcquire fn; volatile long* lock; long long* ctr; };
        SpinCtx sc = {fnSpin, &lock, &sharedCounter};
        auto tproc = [](LPVOID p) -> DWORD {
            auto* c = (SpinCtx*)p;
            for (int i = 0; i < 5000; ++i) {
                c->fn(c->lock);
                ++(*c->ctr);
                _InterlockedExchange(c->lock, 0L);
            }
            return 0;
        };
        for (int t = 0; t < 4; ++t) ths.push_back(CreateThread(nullptr, 0, tproc, &sc, 0, nullptr));
        for (HANDLE h : ths) { WaitForSingleObject(h, INFINITE); CloseHandle(h); }
        (void)worker;
        check(sharedCounter == 20000 && lock == 0L, "C-C3 bone_spinlock 4-thread contention: counter=%lld/20000", sharedCounter);
#ifdef VERIFY_EQUIVALENCE
        const long long bsV0 = g_vBoneSpin.verified.load(), bsOk0 = g_vBoneSpin.ok.load(), bsMm0 = g_vBoneSpin.mismatches.load();
        g_finTestCorrupt = 4194304u;
        fnSpin(&lock);
        _InterlockedExchange(&lock, 0L);
        g_finTestCorrupt = 0;
        check(bsV0 > 0 && bsOk0 == bsV0 && bsMm0 == 0 && g_vBoneSpin.mismatches.load() >= 1,
              "VERIFY bone_spinlock: clean %lld/%lld mm=%lld, negative corrupt caught", bsOk0, bsV0, bsMm0);
        g_vBoneSpin.mismatches.store(0);
        g_verifyFail.store(false);
#endif
        check(feature_set(F_BONESPIN, false) == 1 && feature_set(F_BONESPIN, true) == 1,
              "C-C3 bone_spinlock runtime OFF/ON toggle");
    }

    // C-C8: Occlusion 4 write-only lock xadd switch relays
    {
        g_cfg.occlSnap = 1;
        g_feat[F_OCCLSNAP].requested = 1;
        const bool snapOk = occl_snapshot_setup(base);
        check(snapOk && g_occlXaddPatched == 4 && g_feat[F_OCCLSNAP].nslot == 4,
              "C-C8 occl_snapshot installed 4 runtime-switchable lock xadd bypass relays (%d)", g_occlXaddPatched);
        // Verify ON state jumps to site+8, OFF state jumps to relocated og stub with F0 0F C1
        bool onOk = true, offOk = true;
        for (int i = 0; i < 4; ++i) {
            onOk = onOk && (*g_feat[F_OCCLSNAP].slot[i] == (void*)(base + g_res.occlXaddSites[i] + 8));
        }
        feature_set(F_OCCLSNAP, false);
        for (int i = 0; i < 4; ++i) {
            const uint8_t* og = (const uint8_t*)*g_feat[F_OCCLSNAP].slot[i];
            offOk = offOk && og && og[0] == 0xF0 && og[1] == 0x0F && og[2] == 0xC1;
        }
        feature_set(F_OCCLSNAP, true);
        check(onOk && offOk, "C-C8 runtime toggle switches all 4 sites between skip (ON) and original lock xadd (OFF)");
    }

    char js[12288]; status_json(js, sizeof(js));
    char wantRes[32]; snprintf(wantRes, sizeof(wantRes), "\"resolved\": %d", (int)aob::T_COUNT);
    check(strstr(js, wantRes) && strstr(js, "cull_opt") && strstr(js, "skinning_avx2") && strstr(js, "bone_spinlock"),
          "status_json reports resolved=%d, cull_opt, skinning_avx2, bone_spinlock", (int)aob::T_COUNT);

    printf("\nv08_selftest (%s %s): %s (%d failed checks)\n",
           argc > 1 && _stricmp(argv[1], "retail") == 0 ? "retail" : "bench", BUILD_KIND, g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
