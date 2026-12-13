#pragma once

// ------------------------------------------------------------------------------------------------
// CullingManager vis trim-clear + bucket occupancy bitscan (cull_opt)
// ------------------------------------------------------------------------------------------------
static int g_cullScanSkipType3;
static bool g_cullOptOn;

#ifndef VERIFY_EQUIVALENCE

KERN_TARGET("avx2")
static void hk_CullTrimClear(void* mgr) { feat_seen(F_CULLOPT); kern::cull_trim_clear_avx2(mgr); }
KERN_TARGET("avx2")
static uint64_t hk_CullBucketScan(const void* mgr, uint32_t viewIdx, uint16_t* v104, uint16_t* v105, uint16_t* v106)
{
    feat_seen(F_CULLOPT);
    return kern::cull_bucket_scan_avx2(mgr, viewIdx, v104, v105, v106, g_cullScanSkipType3);
}

#else  // VERIFY_EQUIVALENCE

static FStats g_vCullOpt;

KERN_TARGET("avx2")
static void hk_CullTrimClear(void* mgr)
{
    feat_seen(F_CULLOPT);
    const long long idx = g_vCullOpt.calls.fetch_add(1, std::memory_order_relaxed);
    kern::cull_trim_clear_avx2(mgr);
    if (!fin_verify(g_vCullOpt, idx)) return;
    uint8_t* buf = nullptr;
    memcpy(&buf, (const uint8_t*)mgr + 0x20, 8);
    if (!buf) { g_vCullOpt.unverified.fetch_add(1, std::memory_order_relaxed); return; }
#ifdef SWIFTCAST_SELFTEST
    if (g_finTestCorrupt & (4096 | 131072)) buf[12345] ^= 1;
#endif
    __m128i acc = _mm_setzero_si128();
    for (size_t off = 0; off < 40960ULL * 16ULL; off += 16)
        acc = _mm_or_si128(acc, _mm_loadu_si128((const __m128i*)(buf + off)));
    g_vCullOpt.verified.fetch_add(1, std::memory_order_relaxed);
    if (!_mm_testz_si128(acc, acc)) {
        if (fin_fail(g_vCullOpt)) logf("VERIFY MISMATCH cull_opt TrimClear: non-zero bytes remained in vis buffer");
        memset(buf, 0, 40960ULL * 16ULL);
    } else {
        g_vCullOpt.ok.fetch_add(1, std::memory_order_relaxed);
    }
}

KERN_TARGET("avx2")
static uint64_t hk_CullBucketScan(const void* mgr, uint32_t viewIdx, uint16_t* v104, uint16_t* v105, uint16_t* v106)
{
    feat_seen(F_CULLOPT);
    const long long idx = g_vCullOpt.calls.fetch_add(1, std::memory_order_relaxed);
    const uint64_t got = kern::cull_bucket_scan_avx2(mgr, viewIdx, v104, v105, v106, g_cullScanSkipType3);
    if (!fin_verify(g_vCullOpt, idx)) return got;
    uint16_t* scratch = (uint16_t*)HeapAlloc(GetProcessHeap(), 0, 3ULL * 40960ULL * sizeof(uint16_t));
    if (!scratch) { g_vCullOpt.unverified.fetch_add(1, std::memory_order_relaxed); return got; }
    uint16_t* b4 = scratch; uint16_t* b5 = b4 + 40960; uint16_t* b6 = b5 + 40960;
    const uint8_t* meta = nullptr; const uint32_t* mask = nullptr; const uint32_t* vis = nullptr;
    memcpy(&meta, (const uint8_t*)mgr + 0x10, 8);
    memcpy(&mask, (const uint8_t*)mgr + 0x18, 8);
    memcpy(&vis,  (const uint8_t*)mgr + 0x20, 8);
    uint16_t c6 = 0, c7 = 0, c8 = 0;
    for (uint32_t i = 0; i < 0x500; ++i) {
        const uint32_t w = mask[i];
        if (!w) continue;
        for (uint32_t k = 0; k < 32; ++k) {
            if ((w & (1u << k))) {
                const uint32_t slot = (i << 5) + k;
                if (vis[viewIdx + (slot << 2)] != 0) {
                    const uint8_t t = meta[(slot << 4) + 2];
                    if (t == 2) b4[c7++] = (uint16_t)slot;
                    else if (t == 1) b6[c8++] = (uint16_t)slot;
                    else if (!g_cullScanSkipType3 || t != 3) b5[c6++] = (uint16_t)slot;
                }
            }
        }
    }
    uint64_t ref = (uint64_t)c6 | ((uint64_t)c7 << 16) | ((uint64_t)c8 << 32);
#ifdef SWIFTCAST_SELFTEST
    if (g_finTestCorrupt & 4096) ref ^= 1ull;
#endif
    g_vCullOpt.verified.fetch_add(1, std::memory_order_relaxed);
    const bool eq = (got == ref) &&
                    (!c7 || memcmp(v104, b4, c7 * sizeof(uint16_t)) == 0) &&
                    (!c6 || memcmp(v105, b5, c6 * sizeof(uint16_t)) == 0) &&
                    (!c8 || memcmp(v106, b6, c8 * sizeof(uint16_t)) == 0);
    if (!eq) {
        if (fin_fail(g_vCullOpt))
            logf("VERIFY MISMATCH cull_opt BucketScan: got=(%u,%u,%u) ref=(%u,%u,%u)",
                 (unsigned)(got & 0xFFFF), (unsigned)((got >> 16) & 0xFFFF), (unsigned)((got >> 32) & 0xFFFF), c6, c7, c8);
    } else {
        g_vCullOpt.ok.fetch_add(1, std::memory_order_relaxed);
    }
    HeapFree(GetProcessHeap(), 0, scratch);
    return got;
}

#endif  // VERIFY_EQUIVALENCE

static bool cullopt_setup(uint8_t* base, bool avx2)
{
    if (!avx2) { logf("cull_opt: AVX2 not available - NOT patched"); return false; }
    if (!g_res.ok[aob::T_CULLOPT] || g_res.im.base != base) { logf("cull_opt: %s - NOT patched", g_res.why[aob::T_CULLOPT]); return false; }
    static const uint8_t kTrimBytes[14] = {0xF3, 0x0F, 0x7F, 0x00, 0x48, 0x8D, 0x40, 0x10, 0x48, 0x83, 0xE9, 0x01, 0x75, 0xF2};
    if (memcmp(base + g_res.cullTrim, kTrimBytes, 14) != 0 ||
        !aob::match_at(g_res.im, g_res.cullScan, aob::g_pats[aob::P_CULL_SCAN])) {
        logf("cull_opt: TrimClear/BucketScan bytes no longer match - NOT patched");
        return false;
    }
    uint8_t* stT = stub_alloc(base, 48);
    uint8_t* ogT = stub_alloc(base, 32);
    uint8_t* stS = stub_alloc(base, 96);
    uint8_t* ogS = stub_alloc(base, 32);
    if (!stT || !ogT || !stS || !ogS) { logf("cull_opt: no near stub memory - NOT patched"); return false; }

    g_cullScanSkipType3 = (int)g_res.cullScanSkipType3;
    void* fnTrim = (void*)&hk_CullTrimClear;
    uint8_t codeT[30] = {
        0x52,                         // push rdx
        0x48, 0x83, 0xEC, 0x28,       // sub rsp, 0x28
        0x48, 0x89, 0xF1,             // mov rcx, rsi
        0x48, 0xB8, 0,0,0,0,0,0,0,0,  // mov rax, hk_CullTrimClear
        0xFF, 0xD0,                   // call rax
        0x48, 0x83, 0xC4, 0x28,       // add rsp, 0x28
        0x5A,                         // pop rdx
        0xE9, 0,0,0,0};               // jmp cullTrimExit
    memcpy(codeT + 10, &fnTrim, 8);
    int32_t rtOn = 0, rtOff = 0;
    if (!rel32(stT + 30, base + g_res.cullTrimExit, &rtOn) || !rel32(ogT + 19, base + g_res.cullTrimExit, &rtOff)) {
        logf("cull_opt: TrimClear stub out of range"); return false;
    }
    memcpy(codeT + 26, &rtOn, 4);
    memcpy(stT, codeT, 30);
    memcpy(ogT, base + g_res.cullTrim, 14);
    ogT[14] = 0xE9; memcpy(ogT + 15, &rtOff, 4);
    FlushInstructionCache(GetCurrentProcess(), stT, 30);
    FlushInstructionCache(GetCurrentProcess(), ogT, 19);

    void* fnScan = (void*)&hk_CullBucketScan;
    uint8_t codeS[74] = {
        0x4C, 0x8D, 0x44, 0x24, 0x60,                   // lea r8,  [rsp+0x60]
        0x4C, 0x8D, 0x8C, 0x24, 0x60, 0x40, 0x01, 0x00, // lea r9,  [rsp+0x14060]
        0x48, 0x8D, 0x84, 0x24, 0x60, 0x80, 0x02, 0x00, // lea rax, [rsp+0x28060]
        0x48, 0x83, 0xEC, 0x30,                         // sub rsp, 0x30
        0x48, 0x89, 0x44, 0x24, 0x20,                   // mov [rsp+0x20], rax
        0x4C, 0x89, 0xF1,                               // mov rcx, r14
        0x44, 0x89, 0xE2,                               // mov edx, r12d
        0x48, 0xB8, 0,0,0,0,0,0,0,0,                    // mov rax, hk_CullBucketScan
        0xFF, 0xD0,                                     // call rax
        0x48, 0x83, 0xC4, 0x30,                         // add rsp, 0x30
        0x0F, 0xB7, 0xD8,                               // movzx ebx, ax
        0x48, 0xC1, 0xE8, 0x10,                         // shr rax, 16
        0x0F, 0xB7, 0xF0,                               // movzx esi, ax
        0x48, 0xC1, 0xE8, 0x10,                         // shr rax, 16
        0x0F, 0xB7, 0xF8,                               // movzx edi, ax
        0xE9, 0,0,0,0};                                 // jmp cullScanExit
    memcpy(codeS + 38, &fnScan, 8);
    int32_t rsOn = 0, rsOff = 0;
    if (!rel32(stS + 74, base + g_res.cullScanExit, &rsOn) || !rel32(ogS + 21, base + g_res.cullScan + 0x10, &rsOff)) {
        logf("cull_opt: BucketScan stub out of range"); return false;
    }
    memcpy(codeS + 70, &rsOn, 4);
    memcpy(stS, codeS, 74);
    memcpy(ogS, base + g_res.cullScan, 16);
    ogS[16] = 0xE9; memcpy(ogS + 17, &rsOff, 4);
    FlushInstructionCache(GetCurrentProcess(), stS, 74);
    FlushInstructionCache(GetCurrentProcess(), ogS, 21);

    uint8_t* swT = make_switch(base, stT);
    uint8_t* swS = make_switch(base, stS);
    if (!swT || !swS) { logf("cull_opt: switch alloc failed"); return false; }
    kern::cull_trim_reset_shadow();
    if (!patch_rel32(base + g_res.cullTrim, 0xE9, swT, 14)) { logf("cull_opt: TrimClear patch failed"); return false; }
    if (!patch_rel32(base + g_res.cullScan, 0xE9, swS, 16)) {
        InterlockedExchangePointer((PVOID volatile*)(swT + 8), ogT);
        logf("cull_opt: BucketScan patch failed");
        return false;
    }
    feat_add_slot(F_CULLOPT, (void* volatile*)(swT + 8), stT, ogT);
    feat_add_slot(F_CULLOPT, (void* volatile*)(swS + 8), stS, ogS);
    feat_add_patch(F_CULLOPT, base + g_res.cullTrim);
    feat_add_patch(F_CULLOPT, base + g_res.cullScan);
    feat_ready(F_CULLOPT, true);
    feat_track(F_CULLOPT);
    g_cullOptOn = true;
    logf("cull_opt: installed (TrimClear +0x%X->+0x%X, BucketScan +0x%X->+0x%X)",
         g_res.cullTrim, g_res.cullTrimExit, g_res.cullScan, g_res.cullScanExit);
    return true;
}

static bool cullopt_install(uint8_t* base, const CpuCaps& cpu) { return cullopt_setup(base, cpu.avx2); }
static bool cullopt_custom_toggle(bool on)
{
    FeatState& s = g_feat[F_CULLOPT];
    if (on) kern::cull_trim_reset_shadow();
    for (int i = 0; i < s.nslot; ++i) InterlockedExchangePointer((PVOID volatile*)s.slot[i], on ? s.detour[i] : s.tramp[i]);
    s.on.store(on ? 1 : 0, std::memory_order_seq_cst);
    if (!on) kern::cull_trim_reset_shadow();
    logf("runtime: %s %s", kFeat[F_CULLOPT].key, on ? "ON" : "OFF (the game's original code runs)");
    return true;
}
static bool cullopt_installed() { return g_cullOptOn; }
#ifdef VERIFY_EQUIVALENCE
static FStats* cullopt_fstats() { return &g_vCullOpt; }
#endif
static void cullopt_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_CULLOPT]) logf("aob: cull_opt TrimClear +0x%X->+0x%X BucketScan +0x%X->+0x%X",
                                   r.cullTrim, r.cullTrimExit, r.cullScan, r.cullScanExit);
}
static const FeatureOps kOps_CullOpt = {nullptr, cullopt_install, nullptr, nullptr, "cull_opt", "cullOpt", cullopt_installed, nullptr, cullopt_log_res, cullopt_custom_toggle, nullptr
#ifdef VERIFY_EQUIVALENCE
    , cullopt_fstats
#endif
};
