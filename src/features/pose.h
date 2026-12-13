#pragma once

// ------------------------------------------------------------------------------------------------
// hkaPose::setPoseLocalSpace / setPoseModelSpace (AVX2) + calculateBoneModelSpace (dirty-chain)
// ------------------------------------------------------------------------------------------------
static HookDef kHookPose = {"hkaPose::setPoseLocalSpace", 0, 6, -1, 0, aob::P_POSE, F_POSE};       // mov rax,[rcx]; mov r8,rcx
static HookDef kHookPoseModel = {"hkaPose::setPoseModelSpace", 0, 6, -1, 0, aob::P_POSE_MODEL, F_POSE};
static HookDef kHookCalcBone = {"hkaPose::calculateBoneModelSpace", 0, 6, -1, 0, aob::P_POSE_CALCBONE, F_POSE};
static RangeDef kRangePose = {"setPoseLocalSpace", aob::P_POSE, 0};

typedef uint64_t (*PFN_Pose)(uint8_t*, const uint8_t*);
typedef const float* (*PFN_CalcBone)(uint8_t*, int32_t);
static PFN_Pose o_Pose, o_PoseModel;
static PFN_CalcBone o_CalcBone;
[[maybe_unused]] static std::atomic<long long> g_poseFallbacks{0};

#ifndef VERIFY_EQUIVALENCE

KERN_TARGET("avx2")
static uint64_t hk_Pose(uint8_t* pose, const uint8_t* arr)
{
    feat_seen(F_POSE);
    uint64_t rax;
    if (kern::pose_set_local_avx2(pose, arr, &rax)) return rax;
    g_poseFallbacks.fetch_add(1, std::memory_order_relaxed);
    return o_Pose(pose, arr);
}
KERN_TARGET("avx2")
static uint64_t hk_PoseModel(uint8_t* pose, const uint8_t* arr)
{
    feat_seen(F_POSE);
    uint64_t rax;
    if (kern::pose_set_space_avx2<true>(pose, arr, &rax)) return rax;
    g_poseFallbacks.fetch_add(1, std::memory_order_relaxed);
    return o_PoseModel(pose, arr);
}
KERN_TARGET("avx2")
static const float* hk_CalcBone(uint8_t* pose, int32_t boneIdx)
{
    feat_seen(F_POSE);
    const float* out = nullptr;
    if (kern::pose_calc_bone_model_space(pose, boneIdx, &out)) return out;
    g_poseFallbacks.fetch_add(1, std::memory_order_relaxed);
    return o_CalcBone(pose, boneIdx);
}

#else  // VERIFY_EQUIVALENCE

static FStats g_vPose;

// the AVX2 kernel runs on a shadow pose (same skeleton and source, private dst/flags buffers), the original on the
// real one; dst bytes, flags, the +0x38 word and rax must match. Cases the shadow cannot model (flags aliasing the pose
// header, the source or the destination; n > 4096) only run the original and are counted as unverified.
struct PoseShadowBuf {
    uint8_t* ptr = nullptr;
    size_t cap = 0;
    ~PoseShadowBuf() { _aligned_free(ptr); }
    uint8_t* ensure(size_t need)
    {
        if (cap < need) {
            _aligned_free(ptr);
            cap = need < 65536 ? 65536 : need;
            ptr = (uint8_t*)_aligned_malloc(cap, 64);
            if (!ptr) cap = 0;
        }
        return ptr;
    }
};
static thread_local PoseShadowBuf t_poseShadow;

template <bool ModelSpace>
KERN_TARGET("avx2")
static uint64_t pose_space_verify(uint8_t* pose, const uint8_t* arr, PFN_Pose orig)
{
    const long long idx = g_vPose.calls.fetch_add(1, std::memory_order_relaxed);
    const uint8_t* skel; memcpy(&skel, pose, 8);
    int32_t n; memcpy(&n, skel + 0x30, 4);
    const uint8_t* src; memcpy(&src, arr, 8);
    const size_t dstOff = ModelSpace ? 0x18 : 0x08;
    uint8_t* dst; memcpy(&dst, pose + dstOff, 8);
    uint8_t* fl; memcpy(&fl, pose + 0x28, 8);
    const size_t bytes = n > 0 ? (size_t)n * 48 : 0, fbytes = n > 0 ? (size_t)n * 4 : 0;
    auto ov = [](const void* a, size_t na, const void* b, size_t nb) { return na && nb && (const uint8_t*)a < (const uint8_t*)b + nb && (const uint8_t*)b < (const uint8_t*)a + na; };
    const bool declines = n < 0 || n > (1 << 20) || (bytes && ((((uintptr_t)src | (uintptr_t)dst) & 15) || (src != dst && ov(src, bytes, dst, bytes))));
    if (declines) { g_vPose.fallbacks.fetch_add(1, std::memory_order_relaxed); return orig(pose, arr); }
    if (!fin_verify(g_vPose, idx)) return orig(pose, arr);
    if (n > 4096 || ov(fl, fbytes, pose, 0x40) || ov(fl, fbytes, src, bytes) || ov(fl, fbytes, dst, bytes) || ov(dst, bytes, pose, 0x40)) {
        g_vPose.unverified.fetch_add(1, std::memory_order_relaxed);
        return orig(pose, arr);
    }
    const size_t bytesPad = (bytes + 63) & ~(size_t)63;
    const size_t need = 64 + bytesPad + 64 + fbytes;
    uint8_t* sh = t_poseShadow.ensure(need);
    if (!sh) { g_vPose.unverified.fetch_add(1, std::memory_order_relaxed); return orig(pose, arr); }
    uint8_t* sdst = sh + ((uintptr_t)dst & 63);
    uint8_t* sfl = sh + 64 + bytesPad + ((uintptr_t)fl & 63);
    alignas(16) uint8_t sp[0x40];
    memcpy(sp, pose, 0x40);
    memcpy(sp + dstOff, &sdst, 8); memcpy(sp + 0x28, &sfl, 8);
    if (src == dst && bytes) memcpy(sdst, src, bytes);
    uint64_t rMine = 0;
    const bool took = kern::pose_set_space_avx2<ModelSpace>(sp, arr, &rMine);
#ifdef SWIFTCAST_SELFTEST
    if ((g_finTestCorrupt & 16) && bytes) sdst[bytes - 1] ^= 0x40;
#endif
    const uint64_t r = orig(pose, arr);
    g_vPose.verified.fetch_add(1, std::memory_order_relaxed);
    memcpy(sp + dstOff, &dst, 8); memcpy(sp + 0x28, &fl, 8);
    const bool okDst = !bytes || memcmp(sdst, dst, bytes) == 0, okFl = !fbytes || memcmp(sfl, fl, fbytes) == 0;
    const bool okHdr = memcmp(sp, pose, 0x40) == 0, okRax = rMine == r;
    if (!took || !okDst || !okFl || !okHdr || !okRax) {
        if (fin_fail(g_vPose))
            logf("VERIFY MISMATCH %s: n %d kernel %s dst %s flags %s header %s rax %llu vs %llu",
                 ModelSpace ? "poseModel" : "pose", n, took ? "ran" : "DECLINED", okDst ? "ok" : "DIFF",
                 okFl ? "ok" : "DIFF", okHdr ? "ok" : "DIFF", (unsigned long long)rMine, (unsigned long long)r);
    } else {
        g_vPose.ok.fetch_add(1, std::memory_order_relaxed);
    }
    return r;
}
KERN_TARGET("avx2")
static uint64_t hk_Pose(uint8_t* pose, const uint8_t* arr) { feat_seen(F_POSE); return pose_space_verify<false>(pose, arr, o_Pose); }
KERN_TARGET("avx2")
static uint64_t hk_PoseModel(uint8_t* pose, const uint8_t* arr) { feat_seen(F_POSE); return pose_space_verify<true>(pose, arr, o_PoseModel); }

KERN_TARGET("avx2")
static const float* hk_CalcBone(uint8_t* pose, int32_t boneIdx)
{
    feat_seen(F_POSE);
    const long long idx = g_vPose.calls.fetch_add(1, std::memory_order_relaxed);
    if (!pose || boneIdx < 0) { g_vPose.fallbacks.fetch_add(1, std::memory_order_relaxed); return o_CalcBone(pose, boneIdx); }
    const uint8_t* skel = *(const uint8_t* const*)pose;
    const int32_t n = skel ? *(const int32_t*)(skel + 0x30) : 0;
    if (!fin_verify(g_vPose, idx)) return o_CalcBone(pose, boneIdx);
    if (boneIdx >= 512 || boneIdx >= n) { g_vPose.unverified.fetch_add(1, std::memory_order_relaxed); return o_CalcBone(pose, boneIdx); }
    const uint8_t* localPose = *(const uint8_t* const*)(pose + 0x08);
    uint8_t* modelPose = *(uint8_t* const*)(pose + 0x18);
    uint32_t* flags = *(uint32_t* const*)(pose + 0x28);
    if (!localPose || !modelPose || !flags || (((uintptr_t)localPose | (uintptr_t)modelPose) & 15)) {
        g_vPose.fallbacks.fetch_add(1, std::memory_order_relaxed);
        return o_CalcBone(pose, boneIdx);
    }
    const size_t cnt = (size_t)boneIdx + 1;
    const size_t mbytes = cnt * 48, fbytes = cnt * 4;
    const size_t mbytesPad = (mbytes + 63) & ~(size_t)63;
    const size_t need = 64 + mbytesPad + 64 + fbytes;
    uint8_t* sh = t_poseShadow.ensure(need);
    if (!sh) { g_vPose.unverified.fetch_add(1, std::memory_order_relaxed); return o_CalcBone(pose, boneIdx); }
    uint8_t* sModel = sh + ((uintptr_t)modelPose & 63);
    uint8_t* sFlags = sh + 64 + mbytesPad + ((uintptr_t)flags & 63);
    memcpy(sModel, modelPose, mbytes);
    memcpy(sFlags, flags, fbytes);
    alignas(16) uint8_t sp[0x40];
    memcpy(sp, pose, 0x40);
    memcpy(sp + 0x18, &sModel, 8);
    memcpy(sp + 0x28, &sFlags, 8);
    const float* minePtr = nullptr;
    const bool took = kern::pose_calc_bone_model_space(sp, boneIdx, &minePtr);
#ifdef SWIFTCAST_SELFTEST
    if ((g_finTestCorrupt & 16) && sModel) sModel[(size_t)boneIdx * 48] ^= 0x40;
#endif
    const float* origPtr = o_CalcBone(pose, boneIdx);
    if (took) {
        g_vPose.verified.fetch_add(1, std::memory_order_relaxed);
        const ptrdiff_t offMine = (const uint8_t*)minePtr - sModel;
        const ptrdiff_t offOrig = (const uint8_t*)origPtr - modelPose;
        const bool okPtr = offMine == offOrig;
        const bool okMod = memcmp(sModel, modelPose, mbytes) == 0;
        const bool okFl  = memcmp(sFlags, flags, fbytes) == 0;
        if (!okPtr || !okMod || !okFl) {
            if (fin_fail(g_vPose))
                logf("VERIFY MISMATCH calcBoneModelSpace: bone=%d ptr %s model %s flags %s", boneIdx, okPtr ? "ok" : "DIFF",
                     okMod ? "ok" : "DIFF", okFl ? "ok" : "DIFF");
        } else {
            g_vPose.ok.fetch_add(1, std::memory_order_relaxed);
        }
    } else {
        g_vPose.fallbacks.fetch_add(1, std::memory_order_relaxed);
    }
    return origPtr;
}

#endif  // VERIFY_EQUIVALENCE

static bool pose_setup(uint8_t* base, bool avx2)
{
    if (!avx2) { logf("pose: AVX2 not available - NOT hooked (original kept)"); return false; }
    if (!g_res.ok[aob::T_POSE] || g_res.im.base != base) { logf("pose: %s - NOT hooked", g_res.why[aob::T_POSE]); return false; }
    if (!range_ok(base, kRangePose) || !prologue_ok(base, kHookPoseModel) || !prologue_ok(base, kHookCalcBone)) {
        logf("pose: Model/CalcBone signature no longer matches - NOT hooked");
        return false;
    }
    o_Pose = (PFN_Pose)install_hook(base, kHookPose, (void*)&hk_Pose);
    o_PoseModel = o_Pose ? (PFN_Pose)install_hook(base, kHookPoseModel, (void*)&hk_PoseModel) : nullptr;
    o_CalcBone = o_PoseModel ? (PFN_CalcBone)install_hook(base, kHookCalcBone, (void*)&hk_CalcBone) : nullptr;
    if (!o_CalcBone) {
        if (o_Pose) {
            feature_set(F_POSE, false);
            g_feat[F_POSE].installed = g_feat[F_POSE].runtime = false;
        }
        return false;
    }
    feat_track(F_POSE);
    logf("pose: setLocal +0x%X / setModel +0x%X (AVX2) + calcBoneModel +0x%X (dirty-chain)",
         kHookPose.rva, kHookPoseModel.rva, kHookCalcBone.rva);
    return true;
}

static void pose_bind(const aob::Result& r)
{
    kHookPose.rva = r.ok[aob::T_POSE] ? r.rva[aob::T_POSE] : 0u;
    kHookPoseModel.rva = r.ok[aob::T_POSE] ? r.poseModel : 0u;
    kHookCalcBone.rva = r.ok[aob::T_POSE] ? r.poseCalcBone : 0u;
    kRangePose.rva = kHookPose.rva;
}
static bool pose_install(uint8_t* base, const CpuCaps& cpu) { return pose_setup(base, cpu.avx2); }
static bool pose_installed() { return g_feat[F_POSE].installed; }
static int pose_extra_json(char* dst, size_t cap) { return snprintf(dst, cap, ", \"pose_fallbacks\": %lld", g_poseFallbacks.load()); }
#ifdef VERIFY_EQUIVALENCE
static FStats* pose_fstats() { return &g_vPose; }
#endif
static void pose_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_POSE]) logf("aob: pose Local +0x%X Model +0x%X CalcBone +0x%X",
                                r.rva[aob::T_POSE], r.poseModel, r.poseCalcBone);
}
static const FeatureOps kOps_Pose = {pose_bind, pose_install, nullptr, nullptr, "pose", "pose", pose_installed, pose_extra_json, pose_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , pose_fstats
#endif
};
