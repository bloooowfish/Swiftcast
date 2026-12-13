#pragma once

// ------------------------------------------------------------------------------------------------
// Culling::Frustum Batch/Sphere/AABB/Chunk AVX2 kernels
// ------------------------------------------------------------------------------------------------
static HookDef kHookFrustum      = {"Culling.FrustumBatch",        0, 5, -1, 0, aob::P_FRUSTUM_B,      F_FRUSTUM};
static HookDef kHookFrustumSph   = {"Culling.FrustumSphereSingle", 0, 8, -1, 0, aob::P_FRUSTUM_SPHERE, F_FRUSTUM};
static HookDef kHookFrustumAabb  = {"Culling.FrustumAABBSingle",   0, 8, -1, 0, aob::P_FRUSTUM_AABB,   F_FRUSTUM};
static HookDef kHookFrustumChunk = {"Culling.FrustumCullChunk",    0, 6, -1, 0, aob::P_FRUSTUM_CHUNK,  F_FRUSTUM};

typedef uint32_t (*PFN_Frustum)(void*, uint8_t*, uint8_t*, const float*, uint32_t, const float*);
typedef uint32_t (*PFN_FrustumSph)(void*, const float*, const float*);
typedef uint32_t (*PFN_FrustumAabb)(void*, const float*, const float*, const float*);
typedef const float* (*PFN_FrustumChunk)(void*, const float*, const uint8_t*, const uint8_t*, uint32_t, const uint8_t*);
static PFN_Frustum      o_Frustum;
static PFN_FrustumSph   o_FrustumSph;
static PFN_FrustumAabb  o_FrustumAabb;
static PFN_FrustumChunk o_FrustumChunk;

#ifndef VERIFY_EQUIVALENCE

KERN_TARGET("avx2")
static uint32_t hk_Frustum(void* self, uint8_t* outFlags, uint8_t* outIndices, const float* planes, uint32_t count, const float* sphere)
{
    feat_seen(F_FRUSTUM);
    return kern::frustum_cull_avx2(self, outFlags, outIndices, planes, count, sphere);
}
KERN_TARGET("avx2")
static uint32_t hk_FrustumSph(void* self, const float* planes, const float* sphere)
{
    feat_seen(F_FRUSTUM);
    return kern::frustum_sphere_avx2(self, planes, sphere);
}
KERN_TARGET("avx2")
static uint32_t hk_FrustumAabb(void* self, const float* planes, const float* center, const float* extent)
{
    feat_seen(F_FRUSTUM);
    return kern::frustum_aabb_avx2(self, planes, center, extent);
}
KERN_TARGET("avx2")
static const float* hk_FrustumChunk(void* a1, const float* planes, const uint8_t* a3, const uint8_t* a4,
                                    uint32_t frustumCount, const uint8_t* chunk)
{
    feat_seen(F_FRUSTUM);
    uint16_t objCount = 0;
    if (chunk) memcpy(&objCount, chunk + 2040, 2);
    if (!chunk || frustumCount > 64 || objCount > 60) return o_FrustumChunk(a1, planes, a3, a4, frustumCount, chunk);
    return kern::frustum_cull_chunk_avx2(a1, planes, a3, a4, frustumCount, chunk);
}

#else  // VERIFY_EQUIVALENCE

static FStats g_vFrustum;

KERN_TARGET("avx2")
static uint32_t hk_Frustum(void* self, uint8_t* outFlags, uint8_t* outIndices, const float* planes, uint32_t count, const float* sphere)
{
    feat_seen(F_FRUSTUM);
    const long long idx = g_vFrustum.calls.fetch_add(1, std::memory_order_relaxed);
    const uint32_t ro = o_Frustum(self, outFlags, outIndices, planes, count, sphere);
    if (fin_verify(g_vFrustum, idx)) {
        uint8_t stackFlags[256], stackIdx[256];
        uint8_t* mf = (count <= 256) ? stackFlags : (uint8_t*)HeapAlloc(GetProcessHeap(), 0, count ? count : 1);
        uint8_t* mi = (count <= 256) ? stackIdx   : (uint8_t*)HeapAlloc(GetProcessHeap(), 0, count ? count : 1);
        if (mf && mi) {
            uint32_t rm = kern::frustum_cull_avx2(self, mf, mi, planes, count, sphere);
#ifdef SWIFTCAST_SELFTEST
            if (g_finTestCorrupt & 2048) { if (rm) mf[0] ^= 1; else ++rm; }
#endif
            g_vFrustum.verified.fetch_add(1, std::memory_order_relaxed);
            bool eq = (rm == ro) && (ro == 0 || (memcmp(mf, outFlags, ro) == 0 && memcmp(mi, outIndices, ro) == 0));
            if (!eq) {
                if (fin_fail(g_vFrustum))
                    logf("VERIFY MISMATCH frustum_avx2: count=%u avx=%u orig=%u", count, rm, ro);
            } else {
                g_vFrustum.ok.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if (count > 256) {
            if (mf) HeapFree(GetProcessHeap(), 0, mf);
            if (mi) HeapFree(GetProcessHeap(), 0, mi);
        }
    }
    return ro;
}

KERN_TARGET("avx2")
static uint32_t hk_FrustumSph(void* self, const float* planes, const float* sphere)
{
    feat_seen(F_FRUSTUM);
    const long long idx = g_vFrustum.calls.fetch_add(1, std::memory_order_relaxed);
    const uint32_t ro = o_FrustumSph(self, planes, sphere);
    if (fin_verify(g_vFrustum, idx)) {
        uint32_t rm = kern::frustum_sphere_avx2(self, planes, sphere);
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 2048) rm ^= 1u;
#endif
        g_vFrustum.verified.fetch_add(1, std::memory_order_relaxed);
        if (rm != ro) {
            if (fin_fail(g_vFrustum)) logf("VERIFY MISMATCH frustum_sphere: avx=%u orig=%u", rm, ro);
        } else {
            g_vFrustum.ok.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return ro;
}

KERN_TARGET("avx2")
static uint32_t hk_FrustumAabb(void* self, const float* planes, const float* center, const float* extent)
{
    feat_seen(F_FRUSTUM);
    const long long idx = g_vFrustum.calls.fetch_add(1, std::memory_order_relaxed);
    const uint32_t ro = o_FrustumAabb(self, planes, center, extent);
    if (fin_verify(g_vFrustum, idx)) {
        uint32_t rm = kern::frustum_aabb_avx2(self, planes, center, extent);
#ifdef SWIFTCAST_SELFTEST
        if (g_finTestCorrupt & 2048) rm ^= 1u;
#endif
        g_vFrustum.verified.fetch_add(1, std::memory_order_relaxed);
        if (rm != ro) {
            if (fin_fail(g_vFrustum)) logf("VERIFY MISMATCH frustum_aabb: avx=%u orig=%u", rm, ro);
        } else {
            g_vFrustum.ok.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return ro;
}

KERN_TARGET("avx2")
static const float* hk_FrustumChunk(void* a1, const float* planes, const uint8_t* a3, const uint8_t* a4,
                                    uint32_t frustumCount, const uint8_t* chunk)
{
    feat_seen(F_FRUSTUM);
    const long long idx = g_vFrustum.calls.fetch_add(1, std::memory_order_relaxed);
    uint16_t objCount = 0;
    memcpy(&objCount, chunk + 2040, 2);
    const bool doVerify = fin_verify(g_vFrustum, idx);
    uint32_t* liveVis = nullptr;
    if (doVerify && a1) memcpy(&liveVis, (const uint8_t*)a1 + 32, 8);
    alignas(16) uint8_t shChunk[2048];
    alignas(16) uint32_t shVis[60 * 4];
    uint16_t uniqSlot[60];
    uint32_t nUniq = 0, viewMask = 0;
    bool canShadow = doVerify && liveVis != nullptr && frustumCount > 0 && frustumCount <= 64 && objCount > 0 && objCount <= 60;
    if (canShadow) {
        for (uint32_t f = 0; f < frustumCount; ++f) {
            if (a3[f] >= 4) { canShadow = false; break; }
            viewMask |= (1u << a3[f]);
        }
        if (canShadow) {
            memcpy(shChunk, chunk, sizeof(shChunk));
            for (uint32_t i = 0; i < objCount; ++i) {
                uint16_t s = 0;
                memcpy(&s, chunk + 2ULL * i + 1920, 2);
                if (s >= 40960u) { canShadow = false; break; }
                uint16_t mapped = (uint16_t)nUniq;
                for (uint32_t u = 0; u < nUniq; ++u) {
                    if (uniqSlot[u] == s) { mapped = (uint16_t)u; break; }
                }
                if (mapped == nUniq) uniqSlot[nUniq++] = s;
                memcpy(shChunk + 2ULL * i + 1920, &mapped, 2);
            }
        }
        if (canShadow) {
            memset(shVis, 0, (size_t)nUniq * 16);
            for (uint32_t u = 0; u < nUniq; ++u) {
                const uint32_t srcBase = 4u * uniqSlot[u];
                for (uint32_t v = 0; v < 4; ++v) {
                    if (viewMask & (1u << v)) shVis[4u * u + v] = liveVis[srcBase + v];
                }
            }
        }
    }
    const float* ro = o_FrustumChunk(a1, planes, a3, a4, frustumCount, chunk);
    if (doVerify) {
        if (frustumCount == 0 || objCount == 0) {
            const float* rm = kern::frustum_cull_chunk_avx2(a1, planes, a3, a4, frustumCount, chunk);
            g_vFrustum.verified.fetch_add(1, std::memory_order_relaxed);
            if (rm != ro) { if (fin_fail(g_vFrustum)) logf("VERIFY MISMATCH frustum_chunk empty ret"); }
            else g_vFrustum.ok.fetch_add(1, std::memory_order_relaxed);
        } else if (canShadow) {
            uint8_t shObj[48] = {};
            uint32_t* pSh = shVis;
            memcpy(shObj + 32, &pSh, 8);
            const float* rm = kern::frustum_cull_chunk_avx2(shObj, planes, a3, a4, frustumCount, shChunk);
#ifdef SWIFTCAST_SELFTEST
            if (g_finTestCorrupt & 2048) shVis[a3[0]] ^= 1u;
#endif
            g_vFrustum.verified.fetch_add(1, std::memory_order_relaxed);
            bool eq = (rm == ro);
            for (uint32_t u = 0; eq && u < nUniq; ++u) {
                const uint32_t srcBase = 4u * uniqSlot[u];
                for (uint32_t v = 0; v < 4; ++v) {
                    if ((viewMask & (1u << v)) && shVis[4u * u + v] != liveVis[srcBase + v]) { eq = false; break; }
                }
            }
            if (!eq) {
                if (fin_fail(g_vFrustum)) logf("VERIFY MISMATCH frustum_chunk: objs=%u frustums=%u", objCount, frustumCount);
            } else {
                g_vFrustum.ok.fetch_add(1, std::memory_order_relaxed);
            }
        } else {
            g_vFrustum.unverified.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return ro;
}

#endif  // VERIFY_EQUIVALENCE

static bool frustum_setup(uint8_t* base, bool avx2)
{
    if (!avx2) { logf("frustum_avx2: AVX2 not available - NOT hooked"); return false; }
    if (!g_res.ok[aob::T_FRUSTUM] || g_res.im.base != base) { logf("frustum_avx2: %s - NOT hooked", g_res.why[aob::T_FRUSTUM]); return false; }
    if (!prologue_ok(base, kHookFrustum) || !prologue_ok(base, kHookFrustumSph) ||
        !prologue_ok(base, kHookFrustumAabb) || !prologue_ok(base, kHookFrustumChunk)) {
        logf("frustum_avx2: Batch/Sphere/AABB/Chunk signatures no longer match - NOT hooked");
        return false;
    }
    o_Frustum = (PFN_Frustum)install_hook(base, kHookFrustum, (void*)&hk_Frustum);
    o_FrustumSph = o_Frustum ? (PFN_FrustumSph)install_hook(base, kHookFrustumSph, (void*)&hk_FrustumSph) : nullptr;
    o_FrustumAabb = o_FrustumSph ? (PFN_FrustumAabb)install_hook(base, kHookFrustumAabb, (void*)&hk_FrustumAabb) : nullptr;
    o_FrustumChunk = o_FrustumAabb ? (PFN_FrustumChunk)install_hook(base, kHookFrustumChunk, (void*)&hk_FrustumChunk) : nullptr;
    if (!o_FrustumChunk) {
        if (o_Frustum) {
            feature_set(F_FRUSTUM, false);
            g_feat[F_FRUSTUM].installed = g_feat[F_FRUSTUM].runtime = false;
        }
        return false;
    }
    feat_track(F_FRUSTUM);
    logf("frustum_avx2: 4 hooks installed (Batch +0x%X, Sphere +0x%X, AABB +0x%X, Chunk +0x%X)",
         kHookFrustum.rva, kHookFrustumSph.rva, kHookFrustumAabb.rva, kHookFrustumChunk.rva);
    return true;
}

static void frustum_bind(const aob::Result& r)
{
    kHookFrustum.rva      = r.ok[aob::T_FRUSTUM] ? r.rva[aob::T_FRUSTUM] : 0u;
    kHookFrustumSph.rva   = r.ok[aob::T_FRUSTUM] ? r.frustumSphere : 0u;
    kHookFrustumAabb.rva  = r.ok[aob::T_FRUSTUM] ? r.frustumAabb : 0u;
    kHookFrustumChunk.rva = r.ok[aob::T_FRUSTUM] ? r.frustumChunk : 0u;
}
static bool frustum_install(uint8_t* base, const CpuCaps& cpu) { return frustum_setup(base, cpu.avx2); }
static bool frustum_installed() { return g_feat[F_FRUSTUM].installed; }
#ifdef VERIFY_EQUIVALENCE
static FStats* frustum_fstats() { return &g_vFrustum; }
#endif
static void frustum_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_FRUSTUM]) logf("aob: frustum Batch +0x%X Sphere +0x%X AABB +0x%X Chunk +0x%X (AVX2 8-plane)",
                                   r.rva[aob::T_FRUSTUM], r.frustumSphere, r.frustumAabb, r.frustumChunk);
}
static const FeatureOps kOps_Frustum = {frustum_bind, frustum_install, nullptr, nullptr, "frustum_avx2", "frustum", frustum_installed, nullptr, frustum_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , frustum_fstats
#endif
};
