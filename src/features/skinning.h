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

namespace crowd_anim {

static constexpr uint32_t kNumShards = 16u;
static constexpr uint32_t kSlotsPerShard = 32u;
static constexpr uint32_t kMaxBones = 256u;
static constexpr uint32_t kBoneFloats = 12u; // 48 B per bone
static constexpr float    kFarDist = 22.0f;
static constexpr float    kFarDistSq = kFarDist * kFarDist;

struct CacheSlot {
    bool valid;
    bool hasSolvedMsFp;
    uint16_t syncWord38; // hkaPose+0x38 m_modelInSync/m_localInSync flags (NOT bone count)
    uint32_t gen;
    uint32_t lastUpdateFrame;
    int32_t transpose4x3;
    const uint8_t* skelObj;
    const float* invBind;
    const uint16_t* boneIdx;
    const float* defaultTf;
    const uint8_t* pose0;
    uint64_t count;
    uint64_t boneIdxHash;
    uint64_t solvedMsFp;
    alignas(16) float localL[kMaxBones * kBoneFloats];
};

struct Shard {
    CacheSlot slots[kSlotsPerShard];
};

static SRWLOCK g_crowdLocks[kNumShards] = {
    SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT,
    SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT,
    SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT,
    SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT, SRWLOCK_INIT,
};
static Shard* g_crowdShards[kNumShards] = {};

static void shutdown()
{
    for (uint32_t s = 0; s < kNumShards; ++s) {
        AcquireSRWLockExclusive(&g_crowdLocks[s]);
        if (g_crowdShards[s]) {
            HeapFree(GetProcessHeap(), 0, g_crowdShards[s]);
            g_crowdShards[s] = nullptr;
        }
        ReleaseSRWLockExclusive(&g_crowdLocks[s]);
    }
}

static inline uint64_t hash_key(const uint8_t* skelObj, const float* invBind,
                                const uint16_t* boneIdx, const float* defaultTf,
                                const uint8_t* pose0, uint64_t count,
                                int32_t transpose4x3, uint16_t syncWord38,
                                uint64_t boneIdxHash)
{
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
    mix((uintptr_t)skelObj);
    mix((uintptr_t)invBind);
    mix((uintptr_t)boneIdx);
    mix((uintptr_t)defaultTf);
    mix((uintptr_t)pose0);
    mix(count);
    mix((uint64_t)(uint32_t)transpose4x3);
    mix((uint64_t)syncWord38);
    mix(boneIdxHash);
    return h;
}

static inline bool sample_ms_fp(const uint16_t* boneIdx, uint64_t count,
                                const uint8_t* ms0, const uint8_t* flags0,
                                int32_t numBones, uint64_t* outFp)
{
    const uint32_t b0 = boneIdx[0] & 0xFFFu;
    const uint32_t b1 = boneIdx[count / 2u] & 0xFFFu;
    const uint32_t b2 = boneIdx[count - 1u] & 0xFFFu;
    if (numBones <= 0 || b0 >= (uint32_t)numBones || b1 >= (uint32_t)numBones || b2 >= (uint32_t)numBones) {
        return false;
    }
    if ((flags0[4ULL * b0] & 2u) != 0u ||
        (flags0[4ULL * b1] & 2u) != 0u ||
        (flags0[4ULL * b2] & 2u) != 0u) {
        return false;
    }
    uint64_t h = 14695981039346656037ULL;
    const uint32_t bs[3] = {b0, b1, b2};
    for (int i = 0; i < 3; ++i) {
        const uint8_t* p = ms0 + 48ULL * bs[i];
        for (int w = 0; w < 6; ++w) {
            uint64_t v = 0;
            memcpy(&v, p + (size_t)w * 8u, 8);
            h ^= v;
            h *= 1099511628211ULL;
        }
    }
    *outFp = h;
    return true;
}

// Factorized local skin matrix build: L[k] = BoneModel[k] * InvBind[k] (rows 0..2, 12 floats / 48 B per bone).
// Calls a->calcBoneFn for dirty bones; callers must NEVER hold an SRWLOCK when calling this.
KERN_TARGET("avx2")
static inline __m256 mul_ib_256(__m256 mrow, __m256 ib0, __m256 ib1, __m256 ib2, __m256 ib3_256)
{
    return kern::add_o256(
        kern::add_o256(kern::mul_o256(ib0, _mm256_shuffle_ps(mrow, mrow, 0x00)),
                       kern::mul_o256(ib1, _mm256_shuffle_ps(mrow, mrow, 0x55))),
        kern::add_o256(kern::mul_o256(ib2, _mm256_shuffle_ps(mrow, mrow, 0xAA)),
                       kern::mul_o256(ib3_256, _mm256_shuffle_ps(mrow, mrow, 0xFF))));
}

KERN_TARGET("avx2")
static inline __m128 mul_ib_128(__m128 mrow, __m128 ib0, __m128 ib1, __m128 ib2, __m128 ib3)
{
    return kern::add_o128_vex(
        kern::add_o128_vex(kern::mul_o128_vex(ib0, _mm_shuffle_ps(mrow, mrow, 0x00)),
                           kern::mul_o128_vex(ib1, _mm_shuffle_ps(mrow, mrow, 0x55))),
        kern::add_o128_vex(kern::mul_o128_vex(ib2, _mm_shuffle_ps(mrow, mrow, 0xAA)),
                           kern::mul_o128_vex(ib3, _mm_shuffle_ps(mrow, mrow, 0xFF))));
}

KERN_TARGET("avx2")
static inline void store_skin_1(float* outDst, __m128 r0, __m128 r1, __m128 r2, __m128 zero, int transpose4x3)
{
    if (!transpose4x3) {
        _mm_storeu_ps(outDst + 0, r0);
        _mm_storeu_ps(outDst + 4, r1);
        _mm_storeu_ps(outDst + 8, r2);
    } else {
        __m128 c0 = r0, c1 = r1, c2 = r2, c3 = zero;
        _MM_TRANSPOSE4_PS(c0, c1, c2, c3);
        const __m128 tA = _mm_shuffle_ps(c0, c1, _MM_SHUFFLE(0, 0, 2, 2));
        const __m128 o0 = _mm_shuffle_ps(c0, tA, _MM_SHUFFLE(2, 0, 1, 0));
        const __m128 o1 = _mm_shuffle_ps(c1, c2, _MM_SHUFFLE(1, 0, 2, 1));
        const __m128 tB = _mm_shuffle_ps(c2, c3, _MM_SHUFFLE(0, 0, 2, 2));
        const __m128 o2 = _mm_shuffle_ps(tB, c3, _MM_SHUFFLE(2, 1, 2, 0));
        _mm_storeu_ps(outDst + 0, o0);
        _mm_storeu_ps(outDst + 4, o1);
        _mm_storeu_ps(outDst + 8, o2);
    }
}

KERN_TARGET("avx2")
static inline __m128 mul_world_128(__m128 w, __m128 l0, __m128 l1, __m128 l2, __m128 ib3)
{
    return kern::add_o128_vex(
        kern::add_o128_vex(kern::mul_o128_vex(ib3, _mm_shuffle_ps(w, w, 0x00)),
                           kern::mul_o128_vex(l2, _mm_shuffle_ps(w, w, 0x55))),
        kern::add_o128_vex(kern::mul_o128_vex(l1, _mm_shuffle_ps(w, w, 0xAA)),
                           kern::mul_o128_vex(l0, _mm_shuffle_ps(w, w, 0xFF))));
}

KERN_TARGET("avx2")
static inline void crowd_build_local(const kern::SkinLoopArgs* a, float* localL)
{
    if (!a || !localL || a->count == 0 || !a->skelObj || !a->boneIdx || !a->invBind) return;
    const __m128 zero = _mm_setzero_ps();
    const __m128 one0 = _mm_set_ss(1.0f);
    const __m128 ib3  = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
    const __m256 zero256 = _mm256_setzero_ps();
    const __m256 one0_256 = _mm256_set_ps(0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f);
    const __m256 ib3_256 = _mm256_set_m128(ib3, ib3);

    const uint16_t* bidx = a->boneIdx;
    const uint8_t* skel = a->skelObj;
    const float* inv = a->invBind;
    float* out = localL;
    const uint64_t count = a->count;

    uint32_t cachedPoseIdx = 0xFFFFFFFFu;
    uint8_t* cachedPose = nullptr;
    const uint8_t* cachedFlags = nullptr;
    const uint8_t* cachedMs = nullptr;

    auto ensure_pose = [&](uint32_t poseIdx) {
        if (poseIdx != cachedPoseIdx) {
            cachedPoseIdx = poseIdx;
            memcpy(&cachedPose, skel + 560ULL * poseIdx + 328, 8);
            if (cachedPose) {
                memcpy(&cachedFlags, cachedPose + 40, 8);
                memcpy(&cachedMs, cachedPose + 24, 8);
            } else {
                cachedFlags = nullptr;
                cachedMs = nullptr;
            }
        }
    };

    uint64_t k = 0;
    while (k < count) {
        if (k + 4 < count) {
            _mm_prefetch((const char*)(inv + 36), _MM_HINT_T0);
            if (cachedMs) {
                const uint16_t pk = bidx[4];
                if ((uint32_t)(pk >> 12) == cachedPoseIdx)
                    _mm_prefetch((const char*)(cachedMs + 48ULL * (pk & 0xFFF)), _MM_HINT_T0);
            }
        }
        const uint16_t pA = bidx[0];
        const uint32_t piA = pA >> 12;
        const uint32_t bA = pA & 0xFFF;
        ensure_pose(piA);
        const bool dirtyA = (cachedPose != nullptr) && ((cachedFlags[4ULL * bA] & 2u) != 0u);

        if (k + 1 < count && !dirtyA) {
            const float* tfA = cachedPose ? (const float*)(cachedMs + 48ULL * bA) : a->defaultTf;
            const uint16_t pB = bidx[1];
            const uint32_t piB = pB >> 12;
            const uint32_t bB = pB & 0xFFF;
            ensure_pose(piB);
            const bool dirtyB = (cachedPose != nullptr) && ((cachedFlags[4ULL * bB] & 2u) != 0u);
            if (!dirtyB) {
                const float* tfB = cachedPose ? (const float*)(cachedMs + 48ULL * bB) : a->defaultTf;
                const __m256 a0 = _mm256_set_m128(_mm_loadu_ps(tfB + 0), _mm_loadu_ps(tfA + 0));
                const __m256 a1 = _mm256_set_m128(_mm_loadu_ps(tfB + 4), _mm_loadu_ps(tfA + 4));
                const __m256 a2 = _mm256_set_m128(_mm_loadu_ps(tfB + 8), _mm_loadu_ps(tfA + 8));
                __m256 col[4];
                kern::qs_to_mat4_2x_avx2(a0, a1, a2, col);

                const __m256 t0a = _mm256_blend_ps(_mm256_shuffle_ps(col[0], col[0], 0x1B), zero256, 0x11);
                const __m256 t1a = _mm256_blend_ps(_mm256_shuffle_ps(col[1], col[1], 0x1B), zero256, 0x11);
                const __m256 t2a = _mm256_blend_ps(_mm256_shuffle_ps(col[2], col[2], 0x1B), zero256, 0x11);
                const __m256 t3a = _mm256_blend_ps(_mm256_shuffle_ps(col[3], col[3], 0x1B), one0_256, 0x11);
                const __m256 u0 = _mm256_unpacklo_ps(t0a, t1a);
                const __m256 u1 = _mm256_unpackhi_ps(t0a, t1a);
                const __m256 u2 = _mm256_unpacklo_ps(t2a, t3a);
                const __m256 u3 = _mm256_unpackhi_ps(t2a, t3a);
                // tr3 = row 0, tr2 = row 1, tr1 = row 2, tr0 = row 3 ([0, 0, 0, 1])
                const __m256 tr1 = _mm256_shuffle_ps(u0, u2, _MM_SHUFFLE(3, 2, 3, 2));
                const __m256 tr2 = _mm256_shuffle_ps(u1, u3, _MM_SHUFFLE(1, 0, 1, 0));
                const __m256 tr3 = _mm256_shuffle_ps(u1, u3, _MM_SHUFFLE(3, 2, 3, 2));

                const __m256 ib0 = _mm256_set_m128(_mm_loadu_ps(inv + 12), _mm_loadu_ps(inv + 0));
                const __m256 ib1 = _mm256_set_m128(_mm_loadu_ps(inv + 16), _mm_loadu_ps(inv + 4));
                const __m256 ib2 = _mm256_set_m128(_mm_loadu_ps(inv + 20), _mm_loadu_ps(inv + 8));

                const __m256 l0 = mul_ib_256(tr3, ib0, ib1, ib2, ib3_256);
                const __m256 l1 = mul_ib_256(tr2, ib0, ib1, ib2, ib3_256);
                const __m256 l2 = mul_ib_256(tr1, ib0, ib1, ib2, ib3_256);

                // 48 B stride is only 16 B aligned for odd k; store 128-bit lanes safely
                _mm_storeu_ps(out + 0,  _mm256_castps256_ps128(l0));
                _mm_storeu_ps(out + 4,  _mm256_castps256_ps128(l1));
                _mm_storeu_ps(out + 8,  _mm256_castps256_ps128(l2));
                _mm_storeu_ps(out + 12, _mm256_extractf128_ps(l0, 1));
                _mm_storeu_ps(out + 16, _mm256_extractf128_ps(l1, 1));
                _mm_storeu_ps(out + 20, _mm256_extractf128_ps(l2, 1));

                k += 2; bidx += 2; inv += 24; out += 24;
                continue;
            }
            ensure_pose(piA);
        }

        const float* tf;
        if (!cachedPose) {
            tf = a->defaultTf;
        } else if (cachedFlags[4ULL * bA] & 2u) {
            tf = a->calcBoneFn ? a->calcBoneFn(cachedPose, (int32_t)bA) : a->defaultTf;
            cachedPoseIdx = 0xFFFFFFFFu;
        } else {
            tf = (const float*)(cachedMs + 48ULL * bA);
        }
        __m128 col[4];
        kern::qs_to_mat4_regs_vex(_mm_loadu_ps(tf), _mm_loadu_ps(tf + 4), _mm_loadu_ps(tf + 8), col);

        __m128 t0 = _mm_move_ss(_mm_shuffle_ps(col[0], col[0], 0x1B), zero);
        __m128 t1 = _mm_move_ss(_mm_shuffle_ps(col[1], col[1], 0x1B), zero);
        __m128 t2 = _mm_move_ss(_mm_shuffle_ps(col[2], col[2], 0x1B), zero);
        __m128 t3 = _mm_move_ss(_mm_shuffle_ps(col[3], col[3], 0x1B), one0);
        _MM_TRANSPOSE4_PS(t0, t1, t2, t3);

        const __m128 ib0 = _mm_loadu_ps(inv + 0);
        const __m128 ib1 = _mm_loadu_ps(inv + 4);
        const __m128 ib2 = _mm_loadu_ps(inv + 8);
        _mm_storeu_ps(out + 0, mul_ib_128(t3, ib0, ib1, ib2, ib3));
        _mm_storeu_ps(out + 4, mul_ib_128(t2, ib0, ib1, ib2, ib3));
        _mm_storeu_ps(out + 8, mul_ib_128(t1, ib0, ib1, ib2, ib3));
        ++k; ++bidx; inv += 12; out += 12;
    }
    _mm256_zeroupper();
}

// Apply reversed-lane worldRows[0..2] = [W[i][3], W[i][2], W[i][1], W[i][0]] to localL[k] = BoneModel[k] * InvBind[k].
KERN_TARGET("avx2")
static inline void crowd_apply_world(const kern::SkinLoopArgs* a, const float* localL)
{
    if (!a || !localL || a->count == 0 || !a->dst) return;
    const __m128 w0 = a->worldRows[0], w1 = a->worldRows[1], w2 = a->worldRows[2];
    const __m128 zero = _mm_setzero_ps();
    const __m128 ib3  = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);

    const __m256 w0_256 = _mm256_set_m128(w0, w0);
    const __m256 w1_256 = _mm256_set_m128(w1, w1);
    const __m256 w2_256 = _mm256_set_m128(w2, w2);
    const __m256 w0x = _mm256_shuffle_ps(w0_256, w0_256, 0x00), w0y = _mm256_shuffle_ps(w0_256, w0_256, 0x55);
    const __m256 w0z = _mm256_shuffle_ps(w0_256, w0_256, 0xAA), w0w = _mm256_shuffle_ps(w0_256, w0_256, 0xFF);
    const __m256 w1x = _mm256_shuffle_ps(w1_256, w1_256, 0x00), w1y = _mm256_shuffle_ps(w1_256, w1_256, 0x55);
    const __m256 w1z = _mm256_shuffle_ps(w1_256, w1_256, 0xAA), w1w = _mm256_shuffle_ps(w1_256, w1_256, 0xFF);
    const __m256 w2x = _mm256_shuffle_ps(w2_256, w2_256, 0x00), w2y = _mm256_shuffle_ps(w2_256, w2_256, 0x55);
    const __m256 w2z = _mm256_shuffle_ps(w2_256, w2_256, 0xAA), w2w = _mm256_shuffle_ps(w2_256, w2_256, 0xFF);
    const __m256 ib3_256 = _mm256_set_m128(ib3, ib3);

    const int transpose4x3 = a->transpose4x3;

    const float* src = localL;
    float* dst = a->dst;
    uint64_t k = 0;
    const uint64_t count = a->count;
    for (; k + 1 < count; k += 2, src += 24, dst += 24) {
        // 48 B stride is only 16 B aligned for odd k; load 128-bit lanes safely
        const __m256 l0 = _mm256_set_m128(_mm_loadu_ps(src + 12), _mm_loadu_ps(src + 0));
        const __m256 l1 = _mm256_set_m128(_mm_loadu_ps(src + 16), _mm_loadu_ps(src + 4));
        const __m256 l2 = _mm256_set_m128(_mm_loadu_ps(src + 20), _mm_loadu_ps(src + 8));

        const __m256 r0 = kern::add_o256(
            kern::add_o256(kern::mul_o256(ib3_256, w0x), kern::mul_o256(l2, w0y)),
            kern::add_o256(kern::mul_o256(l1, w0z), kern::mul_o256(l0, w0w)));
        const __m256 r1 = kern::add_o256(
            kern::add_o256(kern::mul_o256(ib3_256, w1x), kern::mul_o256(l2, w1y)),
            kern::add_o256(kern::mul_o256(l1, w1z), kern::mul_o256(l0, w1w)));
        const __m256 r2 = kern::add_o256(
            kern::add_o256(kern::mul_o256(ib3_256, w2x), kern::mul_o256(l2, w2y)),
            kern::add_o256(kern::mul_o256(l1, w2z), kern::mul_o256(l0, w2w)));

        store_skin_1(dst + 0,  _mm256_castps256_ps128(r0), _mm256_castps256_ps128(r1), _mm256_castps256_ps128(r2), zero, transpose4x3);
        store_skin_1(dst + 12, _mm256_extractf128_ps(r0, 1), _mm256_extractf128_ps(r1, 1), _mm256_extractf128_ps(r2, 1), zero, transpose4x3);
    }
    if (k < count) {
        const __m128 l0 = _mm_loadu_ps(src + 0);
        const __m128 l1 = _mm_loadu_ps(src + 4);
        const __m128 l2 = _mm_loadu_ps(src + 8);
        store_skin_1(dst,
                     mul_world_128(w0, l0, l1, l2, ib3),
                     mul_world_128(w1, l0, l1, l2, ib3),
                     mul_world_128(w2, l0, l1, l2, ib3),
                     zero, transpose4x3);
    }
    _mm256_zeroupper();
}

KERN_TARGET("avx2")
static void run(const kern::SkinLoopArgs* a)
{
    if (!gpu_perceptual::g_p.crowdOn.load(std::memory_order_relaxed)) {
        kern::skinning_build_loop(a);
        return;
    }
    if (!gpu_perceptual::g_p.crowdSeen) gpu_perceptual::g_p.crowdSeen = 1;
    if (a->count == 0 || a->count > kMaxBones || !a->skelObj || !a->boneIdx || !a->invBind || !a->dst) {
        kern::skinning_build_loop(a);
        return;
    }
    const uint32_t curFrame = gpu_perceptual::cur_frame();
    gpu_perceptual::g_p.crowdCalls.fetch_add(1, std::memory_order_relaxed);
    if (gpu_perceptual::should_bypass(curFrame)) {
        gpu_perceptual::g_p.crowdBypasses.fetch_add(1, std::memory_order_relaxed);
        kern::skinning_build_loop(a);
        return;
    }

    uint8_t* pose0 = nullptr;
    memcpy(&pose0, a->skelObj + 328, 8);
    if (!pose0) {
        kern::skinning_build_loop(a);
        return;
    }
    const uint8_t* ms0 = nullptr;
    const uint8_t* flags0 = nullptr;
    memcpy(&ms0, pose0 + 24, 8);
    memcpy(&flags0, pose0 + 40, 8);
    if (!ms0 || !flags0) {
        kern::skinning_build_loop(a);
        return;
    }
    const uint8_t* hkaSkel = nullptr;
    memcpy(&hkaSkel, pose0, 8);
    int32_t numBones = 0;
    if (hkaSkel) memcpy(&numBones, hkaSkel + 0x30, 4);
    uint16_t syncWord38 = 0;
    memcpy(&syncWord38, pose0 + 0x38, 2);

    uint64_t boneIdxHash = 14695981039346656037ULL;
    for (uint64_t k = 0; k < a->count; ++k) {
        const uint16_t pk = a->boneIdx[k];
        if ((pk >> 12) != 0u) {
            kern::skinning_build_loop(a);
            return;
        }
        boneIdxHash ^= (uint64_t)pk;
        boneIdxHash *= 1099511628211ULL;
    }

    const float vx = _mm_cvtss_f32(a->worldRows[0]);
    const float vy = _mm_cvtss_f32(a->worldRows[1]);
    const float vz = _mm_cvtss_f32(a->worldRows[2]);
    const float distSq = vx * vx + vy * vy + vz * vz;
    const bool isFar = (distSq >= kFarDistSq); // NaN fails closed to false

    const uint32_t gen = gpu_perceptual::g_p.crowdResetGen.load(std::memory_order_acquire);
    const uint64_t keyHash = hash_key(a->skelObj, a->invBind, a->boneIdx, a->defaultTf,
                                      pose0, a->count, a->transpose4x3, syncWord38, boneIdxHash);
    const uint32_t shardIdx = (uint32_t)((keyHash ^ (keyHash >> 32)) & (kNumShards - 1u));
    const size_t copyBytes = (size_t)a->count * kBoneFloats * sizeof(float);

    uint64_t curMsFp = 0;
    const bool curMsValid = sample_ms_fp(a->boneIdx, a->count, ms0, flags0, numBones, &curMsFp);

    auto key_matches = [&](const CacheSlot& s) -> bool {
        return s.skelObj == a->skelObj &&
               s.invBind == a->invBind &&
               s.boneIdx == a->boneIdx &&
               s.defaultTf == a->defaultTf &&
               s.pose0 == pose0 &&
               s.count == a->count &&
               s.transpose4x3 == a->transpose4x3 &&
               s.syncWord38 == syncWord38 &&
               s.boneIdxHash == boneIdxHash;
    };

    alignas(32) float tmpL[kMaxBones * kBoneFloats];
    int hitKind = 0; // 1 = same-frame multi-view, 2 = alt-frame 1/2 (far)

    AcquireSRWLockShared(&g_crowdLocks[shardIdx]);
    const Shard* sh = g_crowdShards[shardIdx];
    if (sh) {
        for (uint32_t i = 0; i < kSlotsPerShard; ++i) {
            const CacheSlot& s = sh->slots[i];
            if (!s.valid || s.gen != gen || !key_matches(s)) continue;
            if (s.lastUpdateFrame == curFrame && curMsValid && s.hasSolvedMsFp && s.solvedMsFp == curMsFp) {
                hitKind = 1;
            } else if (isFar && (uint32_t)(curFrame - s.lastUpdateFrame) == 1u) {
                hitKind = 2;
            }
            if (hitKind != 0) memcpy(tmpL, s.localL, copyBytes);
            break;
        }
    }
    ReleaseSRWLockShared(&g_crowdLocks[shardIdx]);

    if (hitKind != 0) {
        if (hitKind == 1)
            gpu_perceptual::g_p.crowdSameFrameHits.fetch_add(1, std::memory_order_relaxed);
        else
            gpu_perceptual::g_p.crowdAltFrameHits.fetch_add(1, std::memory_order_relaxed);
        crowd_apply_world(a, tmpL);
        return;
    }

    gpu_perceptual::g_p.crowdMisses.fetch_add(1, std::memory_order_relaxed);
    // Compute local skin matrices strictly outside any SRWLOCK (may invoke a->calcBoneFn)
    crowd_build_local(a, tmpL);
    crowd_apply_world(a, tmpL);

    uint64_t solvedMsFp = 0;
    const bool hasSolvedMsFp = sample_ms_fp(a->boneIdx, a->count, ms0, flags0, numBones, &solvedMsFp);

    if (gpu_perceptual::g_p.crowdResetGen.load(std::memory_order_acquire) != gen ||
        !gpu_perceptual::g_p.crowdOn.load(std::memory_order_relaxed)) {
        return;
    }

    AcquireSRWLockExclusive(&g_crowdLocks[shardIdx]);
    Shard* wsh = g_crowdShards[shardIdx];
    if (!wsh) {
        wsh = (Shard*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Shard));
        g_crowdShards[shardIdx] = wsh;
    }
    if (wsh) {
        uint32_t target = 0u;
        bool foundExact = false;
        bool foundFree = false;
        for (uint32_t i = 0; i < kSlotsPerShard; ++i) {
            const CacheSlot& s = wsh->slots[i];
            if (s.valid && key_matches(s)) {
                target = i;
                foundExact = true;
                break;
            }
            if (!foundFree && (!s.valid || s.gen != gen)) {
                target = i;
                foundFree = true;
            }
        }
        if (!foundExact && !foundFree) {
            uint32_t oldestFrame = wsh->slots[0].lastUpdateFrame;
            target = 0u;
            for (uint32_t i = 1; i < kSlotsPerShard; ++i) {
                if ((int32_t)(wsh->slots[i].lastUpdateFrame - oldestFrame) < 0) {
                    oldestFrame = wsh->slots[i].lastUpdateFrame;
                    target = i;
                }
            }
        }
        CacheSlot& dst = wsh->slots[target];
        dst.valid = true;
        dst.hasSolvedMsFp = hasSolvedMsFp;
        dst.syncWord38 = syncWord38;
        dst.gen = gen;
        dst.lastUpdateFrame = curFrame;
        dst.transpose4x3 = a->transpose4x3;
        dst.skelObj = a->skelObj;
        dst.invBind = a->invBind;
        dst.boneIdx = a->boneIdx;
        dst.defaultTf = a->defaultTf;
        dst.pose0 = pose0;
        dst.count = a->count;
        dst.boneIdxHash = boneIdxHash;
        dst.solvedMsFp = solvedMsFp;
        memcpy(dst.localL, tmpL, copyBytes);
    }
    ReleaseSRWLockExclusive(&g_crowdLocks[shardIdx]);
}

} // namespace crowd_anim

static void hk_QsToMat4(const float* qs, float* out) { feat_seen(F_SKINNING); kern::qs_to_mat4_sse(qs, out); }
KERN_TARGET("avx2")
static void hk_SkinLoop(kern::SkinLoopArgs* a)
{
    feat_seen(F_SKINNING);
    a->calcBoneFn = g_skinCalcBone;
    a->transpose4x3 = g_skinTranspose;
    crowd_anim::run(a);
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

static bool crowd_anim_host_ready()
{
    return g_skinLoopOn && g_feat[F_SKINNING].installed && feat_intact(F_SKINNING);
}
static bool crowd_anim_host_active()
{
    return crowd_anim_host_ready() && g_feat[F_SKINNING].on.load(std::memory_order_acquire) != 0;
}
static void crowd_anim_shutdown()
{
#ifndef VERIFY_EQUIVALENCE
    crowd_anim::shutdown();
#endif
}
