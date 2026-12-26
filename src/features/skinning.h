#pragma once

// ------------------------------------------------------------------------------------------------
// hkQsTransformf::get4x4ColumnMajor + batched bone skinning loop (skinning_avx2)
// ------------------------------------------------------------------------------------------------
static HookDef kHookQsToMat4 = {"hkQsTransformf::get4x4ColumnMajor", 0, 6, -1, 0, aob::P_QS_TO_MAT4, F_SKINNING};
typedef void (*PFN_QsToMat4)(const float*, float*);
static PFN_QsToMat4 o_QsToMat4;
static PFN_CalcBone g_skinCalcBone;
static int32_t      g_skinTranspose;
static bool         g_skinLoopOn;

#ifndef VERIFY_EQUIVALENCE

static void hk_QsToMat4(const float* qs, float* out) { feat_seen(F_SKINNING); kern::qs_to_mat4_sse(qs, out); }
KERN_TARGET("avx2")
static void hk_SkinLoop(kern::SkinLoopArgs* a)
{
    feat_seen(F_SKINNING);
    a->calcBoneFn = g_skinCalcBone;
    a->transpose4x3 = g_skinTranspose;
    kern::skinning_build_loop(a);
}

#else  // VERIFY_EQUIVALENCE

static FStats g_vSkinning;

static void hk_QsToMat4(const float* qs, float* out)
{
    feat_seen(F_SKINNING);
    const long long idx = g_vSkinning.calls.fetch_add(1, std::memory_order_relaxed);
    const bool verify = fin_verify(g_vSkinning, idx);
    alignas(16) float m[16];
    if (verify) {
        kern::qs_to_mat4_sse(qs, m);
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 8192) { uint32_t u; memcpy(&u, &m[0], 4); u ^= 1u; memcpy(&m[0], &u, 4); }
#endif
    }
    o_QsToMat4(qs, out);
    if (!verify) return;
    g_vSkinning.verified.fetch_add(1, std::memory_order_relaxed);
    if (memcmp(m, out, 64) != 0) {
        if (fin_fail(g_vSkinning)) logf("VERIFY MISMATCH skinning QsToMat4 bit-exact check failed");
    } else {
        g_vSkinning.ok.fetch_add(1, std::memory_order_relaxed);
    }
}

KERN_TARGET("avx2")
static inline __m128 skin_row_w(__m128 c0, __m128 c1, __m128 c2, __m128 c3, __m128 w)
{
    return _mm_hadd_ps(_mm_hadd_ps(_mm_mul_ps(c0, w), _mm_mul_ps(c1, w)),
                       _mm_hadd_ps(_mm_mul_ps(c2, w), _mm_mul_ps(c3, w)));
}

KERN_TARGET("avx2")
static inline __m128 skin_mul_i(__m128 i0, __m128 i1, __m128 i2, __m128 i3, __m128 vr)
{
    return _mm_hadd_ps(_mm_hadd_ps(_mm_mul_ps(i0, vr), _mm_mul_ps(i1, vr)),
                       _mm_hadd_ps(_mm_mul_ps(i2, vr), _mm_mul_ps(i3, vr)));
}

KERN_TARGET("avx2")
static void hk_SkinLoop(kern::SkinLoopArgs* a)
{
    feat_seen(F_SKINNING);
    const long long idx = g_vSkinning.calls.fetch_add(1, std::memory_order_relaxed);
    a->calcBoneFn = g_skinCalcBone;
    a->transpose4x3 = g_skinTranspose;
    if (!a->count) return;
    if (!fin_verify(g_vSkinning, idx)) { kern::skinning_build_loop(a); return; }
    float* buf = (float*)HeapAlloc(GetProcessHeap(), 0, (size_t)a->count * 24 * sizeof(float));
    if (!buf) {
        g_vSkinning.unverified.fetch_add(1, std::memory_order_relaxed);
        kern::skinning_build_loop(a);
        return;
    }
    float* ref = buf;
    float* mine = buf + (size_t)a->count * 12;
    const __m128 one15 = _mm_set_ss(1.0f);
    const __m128 zero = _mm_setzero_ps();
    for (uint64_t k = 0; k < a->count; ++k) {
        const uint16_t packed = a->boneIdx[k];
        const uint32_t poseIdx = packed >> 12, bone = packed & 0xFFF;
        uint8_t* pose = nullptr; memcpy(&pose, a->skelObj + 560ULL * poseIdx + 328, 8);
        const float* tf;
        if (!pose) tf = a->defaultTf;
        else {
            const uint8_t* flags = nullptr; memcpy(&flags, pose + 40, 8);
            if (flags[4ULL * bone] & 2) {
                tf = a->calcBoneFn(pose, (int32_t)bone);
            } else {
                const uint8_t* ms = nullptr; memcpy(&ms, pose + 24, 8);
                tf = (const float*)(ms + 48ULL * bone);
            }
        }
        alignas(16) float mat[16];
        o_QsToMat4(tf, mat);
        __m128 c0 = _mm_move_ss(_mm_shuffle_ps(_mm_load_ps(mat + 0), _mm_load_ps(mat + 0), 0x1B), zero);
        __m128 c1 = _mm_move_ss(_mm_shuffle_ps(_mm_load_ps(mat + 4), _mm_load_ps(mat + 4), 0x1B), zero);
        __m128 c2 = _mm_move_ss(_mm_shuffle_ps(_mm_load_ps(mat + 8), _mm_load_ps(mat + 8), 0x1B), zero);
        __m128 c3 = _mm_move_ss(_mm_shuffle_ps(_mm_load_ps(mat + 12), _mm_load_ps(mat + 12), 0x1B), one15);
        const __m128 vr0 = skin_row_w(c0, c1, c2, c3, a->worldRows[0]);
        const __m128 vr1 = skin_row_w(c0, c1, c2, c3, a->worldRows[1]);
        const __m128 vr2 = skin_row_w(c0, c1, c2, c3, a->worldRows[2]);
        const float* iv = a->invBind + 12 * k;
        const __m128 i0 = _mm_movelh_ps(_mm_unpacklo_ps(_mm_set_ss(iv[0]), _mm_set_ss(iv[4])), _mm_set_ss(iv[8]));
        const __m128 i1 = _mm_movelh_ps(_mm_unpacklo_ps(_mm_set_ss(iv[1]), _mm_set_ss(iv[5])), _mm_set_ss(iv[9]));
        const __m128 i2 = _mm_movelh_ps(_mm_unpacklo_ps(_mm_set_ss(iv[2]), _mm_set_ss(iv[6])), _mm_set_ss(iv[10]));
        const __m128 i3 = _mm_movelh_ps(_mm_unpacklo_ps(_mm_set_ss(iv[3]), _mm_set_ss(iv[7])), _mm_unpacklo_ps(_mm_set_ss(iv[11]), one15));
        float* rd = ref + 12 * k;
        _mm_storeu_ps(rd + 0, skin_mul_i(i0, i1, i2, i3, vr0));
        _mm_storeu_ps(rd + 4, skin_mul_i(i0, i1, i2, i3, vr1));
        _mm_storeu_ps(rd + 8, skin_mul_i(i0, i1, i2, i3, vr2));
        if (g_skinTranspose) {
            const float r0[4] = {rd[0], rd[1], rd[2], rd[3]}, r1[4] = {rd[4], rd[5], rd[6], rd[7]}, r2[4] = {rd[8], rd[9], rd[10], rd[11]};
            rd[0] = r0[0]; rd[1] = r1[0]; rd[2] = r2[0]; rd[3]  = r0[1];
            rd[4] = r1[1]; rd[5] = r2[1]; rd[6] = r0[2]; rd[7]  = r1[2];
            rd[8] = r2[2]; rd[9] = r0[3]; rd[10] = r1[3]; rd[11] = r2[3];
        }
    }
    memcpy(a->dst, ref, (size_t)a->count * 12 * sizeof(float));
    kern::SkinLoopArgs ma = *a;
    ma.dst = mine;
    kern::skinning_build_loop(&ma);
#ifdef SWIFTCAST_SELFTEST
    if (g_finTestCorrupt & 8192) mine[0] = -mine[0] - 1.0f;
#endif
    g_vSkinning.verified.fetch_add(1, std::memory_order_relaxed);
    if (memcmp(mine, ref, (size_t)a->count * 12 * sizeof(float)) != 0) {
        if (fin_fail(g_vSkinning)) logf("VERIFY MISMATCH skinning loop count=%llu T=%d", (unsigned long long)a->count, g_skinTranspose);
    } else {
        g_vSkinning.ok.fetch_add(1, std::memory_order_relaxed);
    }
    HeapFree(GetProcessHeap(), 0, buf);
}

#endif  // VERIFY_EQUIVALENCE

static bool skinning_setup(uint8_t* base, bool avx2)
{
    if (!avx2) { logf("skinning_avx2: AVX2 not available - NOT hooked"); return false; }
    if (!g_res.ok[aob::T_SKINNING] || g_res.im.base != base) { logf("skinning_avx2: %s - NOT hooked", g_res.why[aob::T_SKINNING]); return false; }
    if (!prologue_ok(base, kHookQsToMat4) || memcmp(base + g_res.skinPatch, "\xBB\xFF\x0F\x00\x00", 5) != 0) {
        logf("skinning_avx2: QsToMat4/SkinLoop bytes no longer match - NOT hooked");
        return false;
    }
    g_skinCalcBone = (PFN_CalcBone)(base + g_res.poseCalcBone);
    g_skinTranspose = (int32_t)g_res.skinTranspose4x3;

    uint8_t* st = stub_alloc(base, 128);
    uint8_t* og = stub_alloc(base, 16);
    if (!st || !og) { logf("skinning_avx2: no near stub memory - NOT patched"); return false; }

    uint8_t code[128] = {};
    size_t n = 0;
    if (g_res.skinOffCont != g_res.skinLoopHead) {
        static const uint8_t kSaveXmm10[9] = {0x44, 0x0F, 0x29, 0x94, 0x24, 0x90, 0x01, 0x00, 0x00};
        memcpy(code + n, kSaveXmm10, 9); n += 9;
    }
    static const uint8_t kSaveW[31] = {
        0x48, 0x81, 0xEC, 0xA0, 0x00, 0x00, 0x00,             // sub rsp, 0xA0
        0x44, 0x0F, 0x29, 0x5C, 0x24, 0x70,                   // movaps [rsp+0x70], xmm11
        0x44, 0x0F, 0x29, 0xA4, 0x24, 0x80, 0x00, 0x00, 0x00, // movaps [rsp+0x80], xmm12
        0x44, 0x0F, 0x29, 0xAC, 0x24, 0x90, 0x00, 0x00, 0x00  // movaps [rsp+0x90], xmm13
    };
    memcpy(code + n, kSaveW, sizeof(kSaveW)); n += sizeof(kSaveW);
    if (g_res.skinRegLayout == 0) {
        static const uint8_t kL0[40] = {
            0x48, 0x89, 0x7C, 0x24, 0x30, // mov [rsp+0x30], rdi
            0x4C, 0x89, 0x74, 0x24, 0x38, // mov [rsp+0x38], r14
            0x49, 0x8D, 0x45, 0xE0,       // lea rax, [r13-0x20]
            0x48, 0x89, 0x44, 0x24, 0x40, // mov [rsp+0x40], rax
            0x48, 0x01, 0xF0,             // add rax, rsi
            0x48, 0x89, 0x44, 0x24, 0x48, // mov [rsp+0x48], rax
            0x44, 0x89, 0xF8,             // mov eax, r15d
            0x48, 0x89, 0x44, 0x24, 0x50, // mov [rsp+0x50], rax
            0x4C, 0x89, 0x64, 0x24, 0x58  // mov [rsp+0x58], r12
        };
        memcpy(code + n, kL0, sizeof(kL0)); n += sizeof(kL0);
    } else {
        static const uint8_t kL1[40] = {
            0x48, 0x89, 0x74, 0x24, 0x30, // mov [rsp+0x30], rsi
            0x4C, 0x89, 0x7C, 0x24, 0x38, // mov [rsp+0x38], r15
            0x49, 0x8D, 0x46, 0xE0,       // lea rax, [r14-0x20]
            0x48, 0x89, 0x44, 0x24, 0x40, // mov [rsp+0x40], rax
            0x48, 0x01, 0xF8,             // add rax, rdi
            0x48, 0x89, 0x44, 0x24, 0x48, // mov [rsp+0x48], rax
            0x44, 0x89, 0xE0,             // mov eax, r12d
            0x48, 0x89, 0x44, 0x24, 0x50, // mov [rsp+0x50], rax
            0x4C, 0x89, 0x6C, 0x24, 0x58  // mov [rsp+0x58], r13
        };
        memcpy(code + n, kL1, sizeof(kL1)); n += sizeof(kL1);
    }
    void* fnLoop = (void*)&hk_SkinLoop;
    uint8_t tail[29] = {
        0x48, 0x8D, 0x4C, 0x24, 0x30,                   // lea rcx, [rsp+0x30]
        0x48, 0xB8, 0,0,0,0,0,0,0,0,                    // mov rax, hk_SkinLoop
        0xFF, 0xD0,                                     // call rax
        0x48, 0x81, 0xC4, 0xA0, 0x00, 0x00, 0x00,       // add rsp, 0xA0
        0xE9, 0,0,0,0};                                 // jmp skinExit
    memcpy(tail + 7, &fnLoop, 8);
    int32_t rOn = 0, rOff = 0;
    if (!rel32(st + n + sizeof(tail), base + g_res.skinExit, &rOn) || !rel32(og + 10, base + g_res.skinOffCont, &rOff)) {
        logf("skinning_avx2: stub out of range"); return false;
    }
    memcpy(tail + 25, &rOn, 4);
    memcpy(code + n, tail, sizeof(tail)); n += sizeof(tail);
    memcpy(st, code, n);
    memcpy(og, base + g_res.skinPatch, 5);
    og[5] = 0xE9; memcpy(og + 6, &rOff, 4);
    FlushInstructionCache(GetCurrentProcess(), st, n);
    FlushInstructionCache(GetCurrentProcess(), og, 10);

    o_QsToMat4 = (PFN_QsToMat4)install_hook(base, kHookQsToMat4, (void*)&hk_QsToMat4);
    if (!o_QsToMat4) return false;
    uint8_t* sw = make_switch(base, st);
    if (!sw || !patch_rel32(base + g_res.skinPatch, 0xE9, sw, 5)) {
        feature_set(F_SKINNING, false);
        g_feat[F_SKINNING].installed = g_feat[F_SKINNING].runtime = false;
        logf("skinning_avx2: SkinLoop patch failed (rolled back QsToMat4)");
        return false;
    }
    feat_add_slot(F_SKINNING, (void* volatile*)(sw + 8), st, og);
    feat_add_patch(F_SKINNING, base + g_res.skinPatch);
    g_skinLoopOn = true;
    feat_track(F_SKINNING);
    logf("skinning_avx2: installed (QsToMat4 +0x%X, SkinLoop +0x%X->+0x%X, layout=%u, trans=%u)",
         kHookQsToMat4.rva, g_res.skinPatch, g_res.skinExit, g_res.skinRegLayout, g_res.skinTranspose4x3);
    return true;
}

static void skinning_bind(const aob::Result& r) { kHookQsToMat4.rva = r.ok[aob::T_SKINNING] ? r.qsToMat4 : 0u; }
static bool skinning_install(uint8_t* base, const CpuCaps& cpu) { return skinning_setup(base, cpu.avx2); }
static bool skinning_installed() { return g_skinLoopOn; }
#ifdef VERIFY_EQUIVALENCE
static FStats* skinning_fstats() { return &g_vSkinning; }
#endif
static void skinning_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_SKINNING]) logf("aob: skinning QsToMat4 +0x%X SkinLoop +0x%X->+0x%X (L%u/T%u)",
                                    r.qsToMat4, r.skinPatch, r.skinExit, r.skinRegLayout, r.skinTranspose4x3);
}
static const FeatureOps kOps_Skinning = {skinning_bind, skinning_install, nullptr, nullptr, "skinning_avx2", "skinning", skinning_installed, nullptr, skinning_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , skinning_fstats
#endif
};

static bool crowd_anim_host_ready() { return false; }
static bool crowd_anim_host_active() { return false; }
static void crowd_anim_shutdown() {}
