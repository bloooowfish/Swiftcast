// features/gpu_query.h - QueryRingPoll GetData(flags=0) -> D3D11_ASYNC_GETDATA_DONOTFLUSH.
// Eliminates implicit immediate-context flushes when polling incomplete GPU occlusion/timestamp queries.
#pragma once

typedef int64_t(__fastcall* PFN_QueryRingPoll)(void* ring);
static PFN_QueryRingPoll o_QueryRingPoll = nullptr;
static HookDef kHookGpuQuery = {"QueryRingPoll", 0, 10, -1, 0, aob::P_GPU_QUERY_RING, F_GPU_QUERY};
static uint8_t** g_gpuQueryDevPtr = nullptr;
static uint32_t g_gpuQueryDevPtrRva = 0;

static std::atomic<long long> g_gpuQueryReady{0};
static std::atomic<long long> g_gpuQueryDeferred{0};
static std::atomic<long long> g_gpuQueryFlushes{0};
static uint32_t g_gpuQueryStuckIdx = 0xFFFFFFFFu;
static uint32_t g_gpuQueryStuckStreak = 0;
static constexpr uint32_t kGpuQueryMaxDeferStreak = 3u;

#ifdef VERIFY_EQUIVALENCE
static FStats g_vGpuQuery;
#endif

static int64_t __fastcall hk_QueryRingPoll(void* ring)
{
    feat_seen(F_GPU_QUERY);
    if (!ring || !g_gpuQueryDevPtr || !*g_gpuQueryDevPtr) {
        return o_QueryRingPoll(ring);
    }
    uint8_t* dev = *g_gpuQueryDevPtr;
    ID3D11DeviceContext* ctx = *(ID3D11DeviceContext**)(dev + 0xE0AB0);
    if (!ctx) {
        return o_QueryRingPoll(ring);
    }

    uint8_t* base = (uint8_t*)ring;
    const uint32_t cur = *(uint32_t*)(base + 0x10014);
    if (cur >= 3u) return o_QueryRingPoll(ring);
    uint32_t idx = *(uint32_t*)(base + 0x10018 + 4u * cur);
    const uint32_t nextRing = (cur + 1u) % 3u;
    const uint32_t endIdx = *(uint32_t*)(base + 0x10018 + 4u * nextRing);
    *(uint32_t*)(base + 0x10018 + 4u * cur) = *(uint32_t*)(base + 0x10010);

    while (idx != endIdx) {
        uint8_t* q = *(uint8_t**)(base + 0x10 + 8ull * idx);
        if (q && *(uint32_t*)(q + 0x50) == 3u) {
            const uint32_t qType = *(uint32_t*)(q + 0x38);
            uint64_t v13 = 0;
            struct DisjointBuf { uint64_t freq; uint32_t disjoint; uint32_t pad; } dj = {};
            if (qType == 5u) {
                _InterlockedExchange64((volatile LONG64*)(q + 0x48), (LONG64)v13);
                *(uint32_t*)(base + 0x10018 + 4u * nextRing) = idx;
                nt_add(g_gpuQueryDeferred, 1);
                break;
            }
            void* dst = (qType == 4u) ? (void*)&dj : (void*)&v13;
            const UINT sz = (qType == 4u) ? 16u : 8u;
            ID3D11Asynchronous* asyncObj = *(ID3D11Asynchronous**)(q + 0x40);
            const bool forceFlush = (idx == g_gpuQueryStuckIdx && g_gpuQueryStuckStreak >= kGpuQueryMaxDeferStreak);
            const UINT getFlags = forceFlush ? 0u : (UINT)D3D11_ASYNC_GETDATA_DONOTFLUSH;
            if (forceFlush) {
                nt_add(g_gpuQueryFlushes, 1);
                g_gpuQueryStuckIdx = 0xFFFFFFFFu;
                g_gpuQueryStuckStreak = 0;
            }
            const HRESULT hr = ctx->GetData(asyncObj, dst, sz, getFlags);
            if (hr != S_OK) {
                if (idx == g_gpuQueryStuckIdx) {
                    if (g_gpuQueryStuckStreak < kGpuQueryMaxDeferStreak) ++g_gpuQueryStuckStreak;
                } else {
                    g_gpuQueryStuckIdx = idx;
                    g_gpuQueryStuckStreak = 1u;
                }
                _InterlockedExchange64((volatile LONG64*)(q + 0x48), (LONG64)v13);
                *(uint32_t*)(base + 0x10018 + 4u * nextRing) = idx;
                nt_add(g_gpuQueryDeferred, 1);
                break;
            }
            if (idx == g_gpuQueryStuckIdx) {
                g_gpuQueryStuckIdx = 0xFFFFFFFFu;
                g_gpuQueryStuckStreak = 0;
            }
            uint64_t outVal = 0;
            if (qType == 4u) {
                outVal = (dj.disjoint != 0) ? 0ull : dj.freq;
            } else {
                outVal = v13;
            }
#ifdef VERIFY_EQUIVALENCE
            const long long vIdx = g_vGpuQuery.calls.fetch_add(1, std::memory_order_relaxed);
            if (fin_verify(g_vGpuQuery, vIdx)) {
                uint64_t ref13 = 0;
                DisjointBuf refDj = {};
                void* refDst = (qType == 4u) ? (void*)&refDj : (void*)&ref13;
                const HRESULT hrRef = ctx->GetData(asyncObj, refDst, sz, 0);
                uint64_t refVal = (qType == 4u) ? ((refDj.disjoint != 0) ? 0ull : refDj.freq) : ref13;
#ifdef SWIFTCAST_SELFTEST
                if (g_finTestCorrupt & 262144u) refVal ^= 1ull;
#endif
                g_vGpuQuery.verified.fetch_add(1, std::memory_order_relaxed);
                if (hrRef != S_OK || refVal != outVal) {
                    if (fin_fail(g_vGpuQuery))
                        logf("VERIFY MISMATCH gpu_query_dnf: qType=%u hrRef=0x%08X got=0x%llX ref=0x%llX",
                             qType, (unsigned)hrRef, (unsigned long long)outVal, (unsigned long long)refVal);
                    outVal = refVal;
                } else {
                    g_vGpuQuery.ok.fetch_add(1, std::memory_order_relaxed);
                }
            }
#endif
            *(uint32_t*)(q + 0x50) = 0u;
            _InterlockedExchange64((volatile LONG64*)(q + 0x48), (LONG64)outVal);
            nt_add(g_gpuQueryReady, 1);
        }
        idx = (idx + 1u) & 0x1FFFu;
    }

    const uint32_t nxt = cur + 1u;
    *(uint32_t*)(base + 0x10014) = nxt % 3u;
    return (int64_t)(3u * (nxt / 3u));
}

static void gpu_query_bind(const aob::Result& r)
{
    kHookGpuQuery.rva = r.gpuQueryRing;
    g_gpuQueryDevPtrRva = r.gpuQueryDevPtr;
}

static bool gpu_query_install(uint8_t* base, const CpuCaps&)
{
    if (!g_res.ok[aob::T_GPU_QUERY] || g_res.im.base != base || !g_gpuQueryDevPtrRva) {
        logf("gpu_query_dnf: %s - NOT patched", g_res.why[aob::T_GPU_QUERY]);
        return false;
    }
    g_gpuQueryDevPtr = (uint8_t**)(base + g_gpuQueryDevPtrRva);
    o_QueryRingPoll = (PFN_QueryRingPoll)install_hook(base, kHookGpuQuery, (void*)&hk_QueryRingPoll);
    if (!o_QueryRingPoll) return false;
    feat_track(F_GPU_QUERY);
    return true;
}

static int gpu_query_extra_json(char* dst, size_t cap)
{
    return snprintf(dst, cap, ", \"gpu_query_ready\": %lld, \"gpu_query_deferred\": %lld, \"gpu_query_flushes\": %lld",
                    g_gpuQueryReady.load(std::memory_order_relaxed),
                    g_gpuQueryDeferred.load(std::memory_order_relaxed),
                    g_gpuQueryFlushes.load(std::memory_order_relaxed));
}

static void gpu_query_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_GPU_QUERY])
        logf("aob: gpu_query QueryRingPoll +0x%X devPtr +0x%X", r.gpuQueryRing, r.gpuQueryDevPtr);
}

#ifdef VERIFY_EQUIVALENCE
static FStats* gpu_query_fstats() { return &g_vGpuQuery; }
#endif

static const FeatureOps kOps_GpuQuery = {
    gpu_query_bind, gpu_query_install, nullptr, nullptr,
    "gpu_query_dnf", "gpuQuery", nullptr, gpu_query_extra_json, gpu_query_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , gpu_query_fstats
#endif
};
