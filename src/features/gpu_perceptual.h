// features/gpu_perceptual.h - Opt-in perceptual GPU optimization (VIEW_28 local-light shadow throttle)
// with automatic 1/1 full-quality bypass during cutscenes, Group Pose (/gpose), Bazooka Lens / supersampled
// high-res captures, and camera cuts. Does not alter any in-game graphics quality preset.
//
// Standalone subsystem (NOT in SWIFTCAST_FEATURES): defaults strictly OFF (0) on fresh INI, Reset Defaults, and
// VERIFY_EQUIVALENCE builds. Hook installs in passive standby mode at startup (relay initialized to trampoline when OFF)
// so users can toggle it live at runtime with zero restart.
#pragma once
#include <math.h>

static bool gpu_exec_ensure_installed(uint8_t* base);
static void gpu_exec_sync_relays();
static void gpu_exec_notify_perceptual(bool releaseCsm, bool resetFrame);
static bool gpu_exec_perceptual_intact();
static bool crowd_anim_host_ready();
static bool crowd_anim_host_active();
static void crowd_anim_shutdown();

namespace gpu_perceptual {

enum BypassBits : uint32_t {
    BYPASS_NONE      = 0u,
    BYPASS_CUTSCENE  = 1u << 0,
    BYPASS_GPOSE     = 1u << 1,
    BYPASS_HIGHRES   = 1u << 2,
    BYPASS_CAMERACUT = 1u << 3,
};

typedef uint8_t (*PFN_IsInCutscene)(uint8_t* evFramework, uint8_t includeWait);
typedef uint8_t (*PFN_IsInGPose)(uint8_t* uiModule);
typedef void    (*PFN_V28RenderSlot)(void* renderer, const uint8_t* light, uint32_t slotIdx);
typedef void    (*PFN_CsmCameraVf6)(uint8_t* cam);
typedef void    (*PFN_CameraUpdateConstants)(uint8_t* cam);

struct V28SlotState {
    uint32_t gen = 0;
    uint32_t lastSeenFrame = 0;
    uint32_t lastRenderFrame = 0;
    bool valid = false;
    bool skipThisFrame = false;
    bool hadDirtyObjs = false;
    const void* lightPtr = nullptr;
    const void* dsvRes = nullptr;
    uint8_t flags = 0;
    uint32_t lightType = 0;
    float pos[3] = {};
    float rot[4] = {};
    float scale[3] = {};
    float params[3] = {};
    float resScale = 0.0f;
};

enum CsmAction : uint8_t { CSM_ACT_PASSTHROUGH = 0, CSM_ACT_REFRESH = 1, CSM_ACT_REUSE = 2 };
struct CsmBufPlan { uint8_t action = CSM_ACT_PASSTHROUGH; uint32_t gen = 0; };

struct State {
    // Resolution-bound engine pointers
    bool bypassResolved = false;
    bool v28Resolved = false;
    uint8_t** evFrameworkPtr = nullptr;
    PFN_IsInCutscene fnIsInCutscene = nullptr;
    PFN_IsInGPose fnIsInGPose = nullptr;
    uint8_t** shadowMgrPtr = nullptr;
    uint8_t** rtMgrPtr = nullptr;
    uint8_t** shadowCfgPtr = nullptr;
    uint8_t** devPtr = nullptr;
    const volatile uint32_t* frameCounterPtr = nullptr;
    uint8_t perSlotDsvOff = 0;
    uint32_t v28RenderSlotRva = 0;

    // Hook & runtime switch state
    bool v28Installed = false;
    void* volatile* v28Slot = nullptr;
    void* v28Detour = nullptr;
    void* v28Tramp = nullptr;
    uint8_t* v28PatchAt = nullptr;
    uint8_t v28PatchBytes[16] = {};
    uint8_t v28PatchLen = 0;

    // Live configuration atomics
    std::atomic<uint64_t> frameClock{(1ull << 32) | 0xFFFFFFFFull}; // (monoFrame << 32) | lastRawIdx
    std::atomic<uint8_t> v28On{0};
    std::atomic<uint8_t> autoBypass{1};
    std::atomic<int> movingInterval{2};

    // Bypass & invalidation state
    std::atomic<uint64_t> bypassCache{0};    // (frame << 8) | (mask << 1) | 1
    std::atomic<uint32_t> activeBypassMask{0};
    std::atomic<uint32_t> v28ResetGen{1};
    std::atomic<HWND> sharedGameHwnd{nullptr};
    std::atomic<uint32_t> camBypassUntil{0};
    std::atomic<uint32_t> resBypassUntil{0};

    // Protected by resLock (only evaluated once per frame inside bypass check)
    SRWLOCK resLock = SRWLOCK_INIT;
    uint32_t lastScW = 0, lastScH = 0;
    uint32_t lastNewW = 0, lastNewH = 0;
    int32_t cachedClientW = 0, cachedClientH = 0;
    uint32_t lastClientCheckFrame = 0;
    bool clientCheckValid = false;
    uint32_t lastHwndScanFrame = 0;
    bool hwndScanValid = false;
    uint32_t lastBypassFrameCounted = 0xFFFFFFFFu;
    uint32_t lastBypassMaskSeen = 0;

    // Camera-cut detector state (single-threaded from hk_Prep / selftest)
    SRWLOCK camLock = SRWLOCK_INIT;
    bool camPrevValid = false;
    float camPrevFwd[3] = {};
    float camPrevC3w = 0.0f;

    // Per-slot VIEW_28 state
    SRWLOCK v28Lock = SRWLOCK_INIT;
    V28SlotState slots[20] = {};

    // Telemetry & activity dots
    std::atomic<long long> v28Renders{0};
    std::atomic<long long> v28Skips{0};
    std::atomic<long long> v28Bypasses{0};
    std::atomic<long long> bypassFrames{0};
    volatile uint8_t v28Seen = 0;

    // CSM2+3 staggered cascade shadow hook & resolution state
    bool csmResolved = false;
    bool csmInstalled = false;
    uint32_t csmVf6Rva = 0;
    uint32_t csmUpdateConstRva = 0;
    void* volatile* csmSlot = nullptr;
    void* csmDetour = nullptr;
    void* csmTramp = nullptr;
    uint8_t* csmPatchAt = nullptr;
    uint8_t csmPatchBytes[16] = {};
    uint8_t csmPatchLen = 0;

    // Refract coalesce & crowd animation flags
    bool refractResolved = false;
    bool refractInstalled = false;
    bool crowdResolved = false;
    bool crowdInstalled = false;

    // Additional live opt-in switches (strictly default OFF)
    std::atomic<uint8_t> csmOn{0};
    std::atomic<uint8_t> refractOn{0};
    std::atomic<uint8_t> crowdOn{0};

    // Additional invalidation generations
    std::atomic<uint32_t> csmResetGen{1};
    std::atomic<uint32_t> crowdResetGen{1};

    // Main-thread (1 - (dev[+0x900]&1)) -> Render-thread (dev[+0x900]&1) double-buffer CSM plan
    SRWLOCK csmLock = SRWLOCK_INIT;
    CsmBufPlan csmBufPlan[2][2] = {};
    uint32_t csmMatReadyGen[2] = {};
    std::atomic<uint32_t> csmGpuReadyGen[2] = {{0}, {0}};
    alignas(16) uint8_t csmSavedMat[2][0x8C] = {};

    // Additional telemetry & activity dots
    std::atomic<long long> csmRenders{0};
    std::atomic<long long> csmSkips{0};
    std::atomic<long long> csmBypasses{0};
    std::atomic<long long> csmDrawsSkipped{0};
    volatile uint8_t csmSeen = 0;

    std::atomic<long long> refractCopies{0};
    std::atomic<long long> refractCoalesced{0};
    std::atomic<long long> refractBypasses{0};
    volatile uint8_t refractSeen = 0;

    std::atomic<long long> crowdCalls{0};
    std::atomic<long long> crowdSameFrameHits{0};
    std::atomic<long long> crowdAltFrameHits{0};
    std::atomic<long long> crowdMisses{0};
    std::atomic<long long> crowdBypasses{0};
    volatile uint8_t crowdSeen = 0;
};

static State g_p;
static PFN_V28RenderSlot o_V28RenderSlot = nullptr;
static PFN_CsmCameraVf6 o_CsmVf6 = nullptr;
static PFN_CameraUpdateConstants o_CameraUpdateConstants = nullptr;

static inline uint32_t cur_frame()
{
    if (g_p.frameCounterPtr) {
        const uint32_t raw = *g_p.frameCounterPtr;
        uint64_t st = g_p.frameClock.load(std::memory_order_relaxed);
        if ((uint32_t)st == raw) return (uint32_t)(st >> 32);
        for (;;) {
            const uint32_t prevRaw = (uint32_t)st;
            if (prevRaw == raw) return (uint32_t)(st >> 32);
            const uint32_t prevMono = (uint32_t)(st >> 32);
            const uint32_t delta = (raw > prevRaw && (raw - prevRaw) <= 0x00FFFFFFu) ? (raw - prevRaw) : 1u;
            const uint32_t nextMono = prevMono + delta;
            const uint64_t next = ((uint64_t)nextMono << 32) | (uint64_t)raw;
            if (g_p.frameClock.compare_exchange_weak(st, next, std::memory_order_acq_rel, std::memory_order_relaxed))
                return nextMono;
        }
    }
    return (uint32_t)g_occlPrepCalls.load(std::memory_order_relaxed);
}

static inline bool patch_bytes_intact(const uint8_t* at, const uint8_t* bytes, uint8_t len)
{
    if (!at || len == 0 || len > 16) return false;
    if (!feat_mem_readable(at, len)) return false;
    return memcmp(at, bytes, len) == 0;
}

static inline bool any_perceptual_on()
{
    return g_p.v28On.load(std::memory_order_relaxed) != 0 ||
           g_p.csmOn.load(std::memory_order_relaxed) != 0 ||
           g_p.refractOn.load(std::memory_order_relaxed) != 0 ||
           g_p.crowdOn.load(std::memory_order_relaxed) != 0;
}

static inline bool v28_intact()
{
    return g_p.v28Installed && patch_bytes_intact(g_p.v28PatchAt, g_p.v28PatchBytes, g_p.v28PatchLen);
}

static inline bool csm_intact()
{
    return g_p.csmInstalled && patch_bytes_intact(g_p.csmPatchAt, g_p.csmPatchBytes, g_p.csmPatchLen);
}

static inline void reset_v28_history()
{
    g_p.v28ResetGen.fetch_add(1u, std::memory_order_acq_rel);
}

static inline void reset_csm_history()
{
    g_p.csmResetGen.fetch_add(1u, std::memory_order_acq_rel);
    g_p.csmGpuReadyGen[0].store(0u, std::memory_order_release);
    g_p.csmGpuReadyGen[1].store(0u, std::memory_order_release);
}

static inline void reset_crowd_history()
{
    g_p.crowdResetGen.fetch_add(1u, std::memory_order_acq_rel);
}

static inline void reset_all_perceptual_histories()
{
    reset_v28_history();
    reset_csm_history();
    reset_crowd_history();
}

static inline bool is_frame_before(uint32_t now, uint32_t until)
{
    return (int32_t)(until - now) > 0;
}

static inline HWND find_process_game_hwnd(uint32_t curFrame)
{
    HWND h = g_p.sharedGameHwnd.load(std::memory_order_relaxed);
    if (h) {
        if (IsWindow(h)) return h;
        g_p.sharedGameHwnd.store(nullptr, std::memory_order_relaxed);
    }
    if (g_p.hwndScanValid && (uint32_t)(curFrame - g_p.lastHwndScanFrame) < 64u) return nullptr;
    g_p.hwndScanValid = true;
    g_p.lastHwndScanFrame = curFrame;
    const DWORD selfPid = GetCurrentProcessId();
    HWND cur = nullptr;
    while ((cur = FindWindowExW(nullptr, cur, L"FFXIVGAME", nullptr)) != nullptr) {
        DWORD pid = 0;
        GetWindowThreadProcessId(cur, &pid);
        if (pid == selfPid) {
            g_p.sharedGameHwnd.store(cur, std::memory_order_relaxed);
            return cur;
        }
    }
    return nullptr;
}

static uint32_t eval_bypass_mask(uint32_t curFrame)
{
    if (!g_p.autoBypass.load(std::memory_order_relaxed)) {
        g_p.activeBypassMask.store(BYPASS_NONE, std::memory_order_relaxed);
        return BYPASS_NONE;
    }

    uint32_t mask = BYPASS_NONE;

    // 1. Cutscene & GPose (engine predicates + ShadowManager+0x1ED special flag)
    uint8_t* const sm = g_p.shadowMgrPtr ? *g_p.shadowMgrPtr : nullptr;
    if (sm && *(const uint8_t*)(sm + 0x1EDu) != 0)
        mask |= BYPASS_CUTSCENE;

    uint8_t* const ef = g_p.evFrameworkPtr ? *g_p.evFrameworkPtr : nullptr;
    if (ef) {
        if (!(mask & BYPASS_CUTSCENE) && g_p.fnIsInCutscene && g_p.fnIsInCutscene(ef, 0) != 0)
            mask |= BYPASS_CUTSCENE;
        if (g_p.fnIsInGPose && g_p.fnIsInGPose(ef + 0x3B0u) != 0)
            mask |= BYPASS_GPOSE;
    }

    // 2. Camera cut cooldown
    if (is_frame_before(curFrame, g_p.camBypassUntil.load(std::memory_order_relaxed)))
        mask |= BYPASS_CAMERACUT;

    // 3. Bazooka Lens / supersampled high-res capture & resolution change transition
    bool resChanged = false;
    AcquireSRWLockExclusive(&g_p.resLock);
    if (g_p.devPtr && *g_p.devPtr) {
        const uint8_t* dev = *g_p.devPtr;
        const uint8_t reqRes = *(const uint8_t*)(dev + 0x7Au);
        const uint32_t newW = *(const uint32_t*)(dev + 0x8Cu);
        const uint32_t newH = *(const uint32_t*)(dev + 0x90u);
        const uint8_t* sc = *(const uint8_t* const*)(dev + 0x70u);
        const uint32_t scW = sc ? *(const uint32_t*)(sc + 0x38u) : 0u;
        const uint32_t scH = sc ? *(const uint32_t*)(sc + 0x3Cu) : 0u;

        if (reqRes != 0) {
            g_p.resBypassUntil.store(curFrame + 180u, std::memory_order_relaxed);
            resChanged = true;
        }
        if (g_p.lastScW != 0 && (scW != g_p.lastScW || scH != g_p.lastScH ||
                                 newW != g_p.lastNewW || newH != g_p.lastNewH)) {
            g_p.resBypassUntil.store(curFrame + 180u, std::memory_order_relaxed);
            resChanged = true;
        }
        g_p.lastScW = scW;
        g_p.lastScH = scH;
        g_p.lastNewW = newW;
        g_p.lastNewH = newH;

        if (!g_p.clientCheckValid || (uint32_t)(curFrame - g_p.lastClientCheckFrame) >= 16u || resChanged) {
            g_p.clientCheckValid = true;
            g_p.lastClientCheckFrame = curFrame;
            HWND hwnd = find_process_game_hwnd(curFrame);
            if (hwnd) {
                RECT rc = {};
                if (GetClientRect(hwnd, &rc)) {
                    g_p.cachedClientW = rc.right - rc.left;
                    g_p.cachedClientH = rc.bottom - rc.top;
                }
            } else {
                g_p.cachedClientW = 0;
                g_p.cachedClientH = 0;
            }
        }
        if (scW > 0 && scH > 0 && g_p.cachedClientW > 0 && g_p.cachedClientH > 0) {
            if ((int64_t)scW > (int64_t)g_p.cachedClientW + 16 ||
                (int64_t)scH > (int64_t)g_p.cachedClientH + 16) {
                g_p.resBypassUntil.store(curFrame + 180u, std::memory_order_relaxed);
            }
        }
    }
    if (is_frame_before(curFrame, g_p.resBypassUntil.load(std::memory_order_relaxed)))
        mask |= BYPASS_HIGHRES;

    const bool enteredBypass = (mask != BYPASS_NONE && g_p.lastBypassMaskSeen == BYPASS_NONE);
    g_p.lastBypassMaskSeen = mask;
    if (mask != BYPASS_NONE && g_p.lastBypassFrameCounted != curFrame) {
        g_p.lastBypassFrameCounted = curFrame;
        g_p.bypassFrames.fetch_add(1, std::memory_order_relaxed);
    }
    ReleaseSRWLockExclusive(&g_p.resLock);

    if (enteredBypass || resChanged) reset_all_perceptual_histories();
    g_p.activeBypassMask.store(mask, std::memory_order_relaxed);
    return mask;
}

static inline uint32_t get_bypass_mask(uint32_t curFrame)
{
    const uint64_t cached = g_p.bypassCache.load(std::memory_order_acquire);
    if ((cached & 1ull) != 0 && (uint32_t)(cached >> 8) == curFrame)
        return (uint32_t)((cached >> 1) & 0x7Fu);
    const uint32_t mask = eval_bypass_mask(curFrame);
    const uint64_t packed = ((uint64_t)curFrame << 8) | ((uint64_t)(mask & 0x7Fu) << 1) | 1ull;
    g_p.bypassCache.store(packed, std::memory_order_release);
    return mask;
}

static inline bool should_bypass(uint32_t curFrame)
{
    return get_bypass_mask(curFrame) != BYPASS_NONE;
}

static void note_camera(const uint8_t* cullMgr)
{
    if (!cullMgr) return;
    if (!any_perceptual_on()) return;
    const float* m = (const float*)(cullMgr + 0x25B0u);
    const float fx = m[3], fy = m[7], fz = m[11];
    const float c3w = m[15];
    const float lenSq = fx * fx + fy * fy + fz * fz;
    if (!(lenSq > 1e-6f)) return;
    const float invLen = 1.0f / sqrtf(lenSq);
    const float nx = fx * invLen, ny = fy * invLen, nz = fz * invLen;

    bool cut = false;
    AcquireSRWLockExclusive(&g_p.camLock);
    if (g_p.camPrevValid) {
        const float dot = nx * g_p.camPrevFwd[0] + ny * g_p.camPrevFwd[1] + nz * g_p.camPrevFwd[2];
        const float dw = fabsf(c3w - g_p.camPrevC3w);
        if (dot < 0.85f || dw > 3.0f) cut = true;
    }
    g_p.camPrevValid = true;
    g_p.camPrevFwd[0] = nx;
    g_p.camPrevFwd[1] = ny;
    g_p.camPrevFwd[2] = nz;
    g_p.camPrevC3w = c3w;
    ReleaseSRWLockExclusive(&g_p.camLock);

    if (cut) {
        const uint32_t f = cur_frame();
        g_p.camBypassUntil.store(f + 4u, std::memory_order_relaxed);
        g_p.bypassCache.store(0ull, std::memory_order_release);
        reset_all_perceptual_histories();
    }
}

// ---------------------------------------------------------------- G-P0: VIEW_28 local-light shadow throttle
static void hk_V28RenderSlot(void* renderer, const uint8_t* light, uint32_t slotIdx)
{
    if (!g_p.v28Seen) g_p.v28Seen = 1;
    if (!g_p.v28On.load(std::memory_order_relaxed) || !light || slotIdx >= 20u) {
        o_V28RenderSlot(renderer, light, slotIdx);
        return;
    }
    const uint8_t* const cfg = g_p.shadowCfgPtr ? *g_p.shadowCfgPtr : nullptr;
    const uint8_t* const sm  = g_p.shadowMgrPtr ? *g_p.shadowMgrPtr : nullptr;
    const uint8_t* const rtMgr = g_p.rtMgrPtr ? *g_p.rtMgrPtr : nullptr;
    if (!cfg || !sm || !rtMgr || *(const uint8_t*)(cfg + g_p.perSlotDsvOff) == 0) {
        o_V28RenderSlot(renderer, light, slotIdx);
        return;
    }
    if (*(const void* const*)(sm + 0x90u + (size_t)slotIdx * 8u) != (const void*)light) {
        o_V28RenderSlot(renderer, light, slotIdx);
        return;
    }
    const uint8_t* const dsvWrap = *(const uint8_t* const*)(rtMgr + 0x188u + (size_t)slotIdx * 8u);
    const void* const dsvRes = dsvWrap ? *(const void* const*)(dsvWrap + 0x68u) : nullptr;
    const float* const xf = *(const float* const*)(light + 0x20u);
    if (!dsvRes || !xf) {
        o_V28RenderSlot(renderer, light, slotIdx);
        return;
    }

    const uint32_t curFrame = cur_frame();
    if (should_bypass(curFrame)) {
        g_p.v28Bypasses.fetch_add(1, std::memory_order_relaxed);
        o_V28RenderSlot(renderer, light, slotIdx);
        return;
    }

    const uint32_t dirtyObjs = *(const uint32_t*)(sm + 0x4B8u);
    const uint8_t lFlags = *(const uint8_t*)(light + 0x18u);
    const uint32_t lType = *(const uint32_t*)(light + 0x1Cu);
    const float px = xf[0], py = xf[1], pz = xf[2];
    const float rx = xf[4], ry = xf[5], rz = xf[6], rw = xf[7];
    const float sx = xf[8], sy = xf[9], sz = xf[10];
    const float p0 = *(const float*)(light + 0x80u);
    const float p1 = *(const float*)(light + 0x84u);
    const float p2 = *(const float*)(light + 0x88u);
    const float resScale = *(const float*)(light + 0x10Cu);

    bool needRender = false;
    AcquireSRWLockExclusive(&g_p.v28Lock);
    V28SlotState& st = g_p.slots[slotIdx];
    const uint32_t gen = g_p.v28ResetGen.load(std::memory_order_relaxed);
    if (st.gen != gen) {
        st = V28SlotState{};
        st.gen = gen;
    }
    // Same-frame repeat call guard (C5.0 transparent pass calls RenderSlot again where vanilla skips curView == 0x55)
    if (st.valid && st.lastSeenFrame == curFrame) {
        const bool sameSkip = st.skipThisFrame;
        ReleaseSRWLockExclusive(&g_p.v28Lock);
        if (!sameSkip) o_V28RenderSlot(renderer, light, slotIdx);
        return;
    }
    if (!st.valid || st.lightPtr != light || st.dsvRes != dsvRes || st.flags != lFlags || st.lightType != lType) {
        needRender = true;
    } else {
        const float dx = px - st.pos[0], dy = py - st.pos[1], dz = pz - st.pos[2];
        if ((dx * dx + dy * dy + dz * dz) > 1e-6f ||
            fabsf(rx - st.rot[0]) > 5e-4f || fabsf(ry - st.rot[1]) > 5e-4f ||
            fabsf(rz - st.rot[2]) > 5e-4f || fabsf(rw - st.rot[3]) > 5e-4f ||
            fabsf(sx - st.scale[0]) > 1e-4f || fabsf(sy - st.scale[1]) > 1e-4f || fabsf(sz - st.scale[2]) > 1e-4f ||
            fabsf(p0 - st.params[0]) > 1e-4f || fabsf(p1 - st.params[1]) > 1e-4f || fabsf(p2 - st.params[2]) > 1e-4f ||
            fabsf(resScale - st.resScale) > 1e-4f) {
            needRender = true;
        } else if (dirtyObjs > 0) {
            st.hadDirtyObjs = true;
            int iv = g_p.movingInterval.load(std::memory_order_relaxed);
            if (iv < 2) iv = 2;
            if (iv > 4) iv = 4;
            if (((curFrame + slotIdx) % (uint32_t)iv) == 0u) needRender = true;
        } else {
            if (st.hadDirtyObjs) {
                needRender = true;
                st.hadDirtyObjs = false;
            } else if ((uint32_t)(curFrame - st.lastRenderFrame) >= 32u && ((curFrame + slotIdx * 7u) & 3u) == 0u) {
                needRender = true;
            }
        }
    }
    st.lastSeenFrame = curFrame;
    st.skipThisFrame = !needRender;
    if (needRender) {
        st.valid = true;
        st.lastRenderFrame = curFrame;
        st.lightPtr = light;
        st.dsvRes = dsvRes;
        st.flags = lFlags;
        st.lightType = lType;
        st.pos[0] = px; st.pos[1] = py; st.pos[2] = pz;
        st.rot[0] = rx; st.rot[1] = ry; st.rot[2] = rz; st.rot[3] = rw;
        st.scale[0] = sx; st.scale[1] = sy; st.scale[2] = sz;
        st.params[0] = p0; st.params[1] = p1; st.params[2] = p2;
        st.resScale = resScale;
        if (dirtyObjs == 0) st.hadDirtyObjs = false;
    }
    ReleaseSRWLockExclusive(&g_p.v28Lock);

    if (!needRender) {
        g_p.v28Skips.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    g_p.v28Renders.fetch_add(1, std::memory_order_relaxed);
    o_V28RenderSlot(renderer, light, slotIdx);
}

static void hk_CsmCameraVf6(uint8_t* cam)
{
    o_CsmVf6(cam);
    if (!cam) return;
    if (*(const uint8_t*)(cam + 0x2A0u) != 0x1Eu) return; // VIEW_30 only
    const int16_t cas = *(const int16_t*)(cam + 0x2A6u);
    if (cas != 2 && cas != 3) return; // CSM0/CSM1 remain 100% 1/1
    const int slot = (int)(cas - 2);

    uint8_t* const dev = g_p.devPtr ? *g_p.devPtr : nullptr;
    const uint32_t recBuf = dev ? (1u - (*(const uint32_t*)(dev + 0x900u) & 1u)) : 0u;

    if (!dev || !g_p.csmOn.load(std::memory_order_relaxed) || *(const uint8_t*)(cam + 0x2A4u) == 0) {
        AcquireSRWLockExclusive(&g_p.csmLock);
        g_p.csmBufPlan[recBuf][slot] = {CSM_ACT_PASSTHROUGH, 0u};
        ReleaseSRWLockExclusive(&g_p.csmLock);
        return;
    }

    if (!g_p.csmSeen) g_p.csmSeen = 1;
    const uint32_t curFrame = cur_frame();
    if (should_bypass(curFrame)) {
        g_p.csmBypasses.fetch_add(1, std::memory_order_relaxed);
        AcquireSRWLockExclusive(&g_p.csmLock);
        g_p.csmBufPlan[recBuf][slot] = {CSM_ACT_PASSTHROUGH, 0u};
        ReleaseSRWLockExclusive(&g_p.csmLock);
        return;
    }

    alignas(16) uint8_t savedLocal[0x8C];
    bool doReuse = false;
    AcquireSRWLockExclusive(&g_p.csmLock);
    const uint32_t gen = g_p.csmResetGen.load(std::memory_order_acquire);
    const bool wantRefresh = (((curFrame + (uint32_t)slot) & 1u) == 0u);
    if (!wantRefresh && o_CameraUpdateConstants &&
        g_p.csmMatReadyGen[slot] == gen &&
        g_p.csmGpuReadyGen[slot].load(std::memory_order_acquire) == gen) {
        memcpy(savedLocal, g_p.csmSavedMat[slot], 0x8Cu);
        g_p.csmBufPlan[recBuf][slot] = {CSM_ACT_REUSE, gen};
        doReuse = true;
    } else {
        memcpy(g_p.csmSavedMat[slot], cam + 0x10u, 0x8Cu);
        g_p.csmMatReadyGen[slot] = gen;
        g_p.csmBufPlan[recBuf][slot] = {CSM_ACT_REFRESH, gen};
    }
    ReleaseSRWLockExclusive(&g_p.csmLock);

    if (doReuse) {
        memcpy(cam + 0x10u, savedLocal, 0x8Cu);
        o_CameraUpdateConstants(cam);
        g_p.csmSkips.fetch_add(1, std::memory_order_relaxed);
    } else {
        g_p.csmRenders.fetch_add(1, std::memory_order_relaxed);
    }
}

static inline int poll_v28_activity()
{
    if (!g_p.v28Installed || !g_p.v28On.load(std::memory_order_relaxed)) return -1;
    const uint8_t v = g_p.v28Seen;
    if (v) g_p.v28Seen = 0;
    return v ? 1 : 0;
}

static inline int poll_csm_activity()
{
    if (!g_p.csmInstalled || !g_p.csmOn.load(std::memory_order_relaxed)) return -1;
    const uint8_t v = g_p.csmSeen;
    if (v) g_p.csmSeen = 0;
    return v ? 1 : 0;
}

static inline int poll_refract_activity()
{
    if (!g_p.refractInstalled || !g_p.refractOn.load(std::memory_order_relaxed)) return -1;
    const uint8_t v = g_p.refractSeen;
    if (v) g_p.refractSeen = 0;
    return v ? 1 : 0;
}

static inline int poll_crowd_activity()
{
    if (!g_p.crowdInstalled || !g_p.crowdOn.load(std::memory_order_relaxed)) return -1;
    const uint8_t v = g_p.crowdSeen;
    if (v) g_p.crowdSeen = 0;
    return v ? 1 : 0;
}

static inline void set_moving_interval(int iv)
{
    if (iv < 2) iv = 2;
    if (iv > 4) iv = 4;
    g_p.movingInterval.store(iv, std::memory_order_relaxed);
    reset_v28_history();
}

static inline void set_shared_game_hwnd(HWND h)
{
    g_p.sharedGameHwnd.store(h, std::memory_order_relaxed);
}

static inline const char* v28_state_str()
{
    if (!g_p.v28Resolved) return "SKIPPED";
    if (!g_p.v28Installed) return "STANDBY";
    if (!v28_intact()) return "OVERWRITTEN";
    return g_p.v28On.load(std::memory_order_relaxed) ? "ON" : "OFF";
}

static inline const char* csm_state_str()
{
    if (!g_p.csmResolved) return "SKIPPED";
    if (!g_p.csmInstalled) return "STANDBY";
    if (!csm_intact() || !gpu_exec_perceptual_intact()) return "OVERWRITTEN";
    return g_p.csmOn.load(std::memory_order_relaxed) ? "ON" : "OFF";
}

static inline const char* refract_state_str()
{
    if (!g_p.refractResolved) return "SKIPPED";
    if (!g_p.refractInstalled) return "STANDBY";
    if (!gpu_exec_perceptual_intact()) return "OVERWRITTEN";
    return g_p.refractOn.load(std::memory_order_relaxed) ? "ON" : "OFF";
}

static inline const char* crowd_state_str()
{
    if (!g_p.crowdResolved) return "SKIPPED";
    if (!g_p.crowdInstalled) return "STANDBY";
    if (!crowd_anim_host_ready()) return "OVERWRITTEN";
    return g_p.crowdOn.load(std::memory_order_relaxed) ? "ON" : "OFF";
}

} // namespace gpu_perceptual

static void gpu_perceptual_note_camera(const uint8_t* cullMgr)
{
    gpu_perceptual::note_camera(cullMgr);
}

static bool gpu_perceptual_set_v28(bool on)
{
    using namespace gpu_perceptual;
    if (!g_p.v28Installed || !g_p.v28Slot || !v28_intact()) return false;
    reset_v28_history();
    if (on) {
        g_p.v28On.store(1, std::memory_order_release);
        InterlockedExchangePointer(g_p.v28Slot, g_p.v28Detour);
    } else {
        InterlockedExchangePointer(g_p.v28Slot, g_p.v28Tramp);
        g_p.v28On.store(0, std::memory_order_release);
        reset_v28_history();
    }
    return true;
}

static bool gpu_perceptual_set_csm(bool on)
{
    using namespace gpu_perceptual;
    if (!g_p.csmInstalled || !g_p.csmSlot || !csm_intact()) return false;
    if (on && !gpu_exec_perceptual_intact()) return false;
    reset_csm_history();
    if (on) {
        g_p.csmOn.store(1, std::memory_order_release);
        InterlockedExchangePointer(g_p.csmSlot, g_p.csmDetour);
    } else {
        InterlockedExchangePointer(g_p.csmSlot, g_p.csmTramp);
        g_p.csmOn.store(0, std::memory_order_release);
        reset_csm_history();
    }
    gpu_exec_notify_perceptual(!on, true);
    return true;
}

static bool gpu_perceptual_set_refract(bool on)
{
    using namespace gpu_perceptual;
    if (!g_p.refractInstalled || !gpu_exec_perceptual_intact()) return false;
    g_p.refractOn.store(on ? 1 : 0, std::memory_order_release);
    gpu_exec_notify_perceptual(false, true);
    return true;
}

static bool gpu_perceptual_set_crowd(bool on)
{
    using namespace gpu_perceptual;
    if (!g_p.crowdInstalled || !crowd_anim_host_ready()) return false;
    reset_crowd_history();
    g_p.crowdOn.store(on ? 1 : 0, std::memory_order_release);
    if (!on) reset_crowd_history();
    return true;
}

static void gpu_perceptual_bind(const aob::Result& r)
{
    using namespace gpu_perceptual;
    g_p.bypassResolved = r.evBypassOk;
    g_p.v28Resolved = r.ok[aob::T_GPU_V28];
    g_p.v28RenderSlotRva = r.ok[aob::T_GPU_V28] ? r.v28RenderSlot : 0u;
    g_p.perSlotDsvOff = r.v28PerSlotDsvOff;
    g_p.csmResolved = r.csmOk && r.evBypassOk && r.ok[aob::T_GPU_EXEC];
    g_p.csmVf6Rva = g_p.csmResolved ? r.csmVf6Rva : 0u;
    g_p.csmUpdateConstRva = g_p.csmResolved ? r.csmUpdateConstRva : 0u;
    g_p.refractResolved = r.evBypassOk && r.ok[aob::T_GPU_EXEC];
    g_p.crowdResolved = r.evBypassOk && r.ok[aob::T_SKINNING];
}

static void gpu_perceptual_install(uint8_t* base)
{
    using namespace gpu_perceptual;
    g_p.csmOn.store(0, std::memory_order_release);
    g_p.refractOn.store(0, std::memory_order_release);
    g_p.crowdOn.store(0, std::memory_order_release);
    g_p.autoBypass.store(g_cfg.gpuAutoBypass != 0 ? 1 : 0, std::memory_order_relaxed);
    set_moving_interval(g_cfg.gpuV28Interval);
    g_p.evFrameworkPtr = g_res.evBypassOk ? (uint8_t**)(base + g_res.evFrameworkPtr) : nullptr;
    g_p.fnIsInCutscene = g_res.evBypassOk ? (PFN_IsInCutscene)(base + g_res.evIsInCutscene) : nullptr;
    g_p.fnIsInGPose    = g_res.evBypassOk ? (PFN_IsInGPose)(base + g_res.evIsInGPose) : nullptr;
    g_p.shadowMgrPtr   = g_res.ok[aob::T_GPU_V28] ? (uint8_t**)(base + g_res.v28ShadowMgrPtr) : nullptr;
    g_p.rtMgrPtr       = g_res.ok[aob::T_GPU_V28] ? (uint8_t**)(base + g_res.v28RtMgrPtr) : nullptr;
    g_p.shadowCfgPtr   = g_res.ok[aob::T_GPU_V28] ? (uint8_t**)(base + g_res.v28ShadowCfgPtr) : nullptr;
    g_p.devPtr         = g_res.ok[aob::T_GPU_EXEC] ? (uint8_t**)(base + g_res.gpuDevicePtr) : nullptr;
    g_p.frameCounterPtr = g_res.mapFrameIdx ? (const volatile uint32_t*)(base + g_res.mapFrameIdx) : nullptr;

#ifdef VERIFY_EQUIVALENCE
    const bool initV28 = false;
    const bool initCsm = false;
    const bool initRefract = false;
    const bool initCrowd = false;
#else
    const bool initV28 = (g_cfg.gpuV28 != 0);
    const bool initCsm = (g_cfg.gpuCsmFar != 0);
    const bool initRefract = (g_cfg.gpuRefract != 0);
    const bool initCrowd = (g_cfg.cpuCrowdAnim != 0);
#endif

    // G-P0: ShadowView28_RenderSlot (5-byte stolen prologue: mov [rsp+8], rbx)
    if (g_res.ok[aob::T_GPU_V28] && g_p.v28RenderSlotRva) {
        static const uint8_t kV28Pro[5] = {0x48, 0x89, 0x5C, 0x24, 0x08};
        uint8_t* target = base + g_p.v28RenderSlotRva;
        if (memcmp(target, kV28Pro, 5) == 0) {
            uint8_t* tramp = stub_alloc(base, 32);
            if (tramp) {
                memcpy(tramp, target, 5);
                write_abs_jmp(tramp + 5, target + 5);
                FlushInstructionCache(GetCurrentProcess(), tramp, 19);
                uint8_t* sw = make_switch(base, initV28 ? (void*)&hk_V28RenderSlot : (void*)tramp);
                if (sw && patch_rel32(target, 0xE9, sw, 5)) {
                    o_V28RenderSlot = (PFN_V28RenderSlot)tramp;
                    g_p.v28Slot = (void* volatile*)(sw + 8);
                    g_p.v28Detour = (void*)&hk_V28RenderSlot;
                    g_p.v28Tramp = (void*)tramp;
                    g_p.v28PatchAt = target;
                    g_p.v28PatchLen = 5;
                    memcpy(g_p.v28PatchBytes, target, 5);
                    g_p.v28Installed = true;
                    g_p.v28On.store(initV28 ? 1 : 0, std::memory_order_release);
                    logf("perceptual gpu_v28: installed at +0x%X (on=%d interval=%d autoBypass=%d perSlotOff=+0x%X)",
                         g_p.v28RenderSlotRva, initV28 ? 1 : 0, g_p.movingInterval.load(),
                         g_p.autoBypass.load(), g_p.perSlotDsvOff);
                }
            }
        } else {
            logf("perceptual gpu_v28: prologue mismatch at +0x%X - NOT hooked", g_p.v28RenderSlotRva);
        }
    }

#ifndef VERIFY_EQUIVALENCE
    // G-P1/G-P2: CSM2+3 & CB.0 refraction coalesce require the shared gpu_exec hook
    if (g_p.csmResolved || g_p.refractResolved) {
        const bool execOk = gpu_exec_ensure_installed(base);
        g_p.refractInstalled = g_p.refractResolved && execOk;
        g_p.refractOn.store((initRefract && g_p.refractInstalled) ? 1 : 0, std::memory_order_release);
        if (g_p.refractInstalled) {
            logf("perceptual gpu_refract: ready (on=%d)", g_p.refractOn.load());
        } else if (g_p.refractResolved) {
            logf("perceptual gpu_refract: gpu_exec unavailable - NOT enabled");
        }

        // CSM2+3: ShadowCsmCamera_Vf6 (11-byte RIP-free stolen prologue)
        if (g_p.csmResolved && execOk && g_p.csmVf6Rva && g_p.csmUpdateConstRva) {
            static const uint8_t kCsmPro[11] = {
                0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x5B, 0x18, 0x49, 0x89, 0x73, 0x20
            };
            uint8_t* target = base + g_p.csmVf6Rva;
            if (memcmp(target, kCsmPro, sizeof(kCsmPro)) == 0) {
                uint8_t* tramp = stub_alloc(base, 32);
                if (tramp) {
                    memcpy(tramp, target, sizeof(kCsmPro));
                    write_abs_jmp(tramp + sizeof(kCsmPro), target + sizeof(kCsmPro));
                    FlushInstructionCache(GetCurrentProcess(), tramp, sizeof(kCsmPro) + 14);
                    uint8_t* sw = make_switch(base, initCsm ? (void*)&hk_CsmCameraVf6 : (void*)tramp);
                    if (sw && patch_rel32(target, 0xE9, sw, sizeof(kCsmPro))) {
                        o_CsmVf6 = (PFN_CsmCameraVf6)tramp;
                        o_CameraUpdateConstants = (PFN_CameraUpdateConstants)(base + g_p.csmUpdateConstRva);
                        g_p.csmSlot = (void* volatile*)(sw + 8);
                        g_p.csmDetour = (void*)&hk_CsmCameraVf6;
                        g_p.csmTramp = (void*)tramp;
                        g_p.csmPatchAt = target;
                        g_p.csmPatchLen = sizeof(kCsmPro);
                        memcpy(g_p.csmPatchBytes, target, sizeof(kCsmPro));
                        g_p.csmInstalled = true;
                        g_p.csmOn.store(initCsm ? 1 : 0, std::memory_order_release);
                        logf("perceptual gpu_csm: installed at +0x%X (updateConst +0x%X, on=%d)",
                             g_p.csmVf6Rva, g_p.csmUpdateConstRva, initCsm ? 1 : 0);
                    }
                }
            } else {
                logf("perceptual gpu_csm: prologue mismatch at +0x%X - NOT hooked", g_p.csmVf6Rva);
            }
        }
        gpu_exec_sync_relays();
    }

    // C-P1: distant crowd animation pacing (uses skinning host)
    g_p.crowdInstalled = g_p.crowdResolved && crowd_anim_host_ready();
    g_p.crowdOn.store((initCrowd && g_p.crowdInstalled) ? 1 : 0, std::memory_order_release);
    if (g_p.crowdInstalled) {
        logf("perceptual cpu_crowd_anim: ready (on=%d)", g_p.crowdOn.load());
    }
#else
    (void)initCsm;
    (void)initRefract;
    (void)initCrowd;
#endif
}
