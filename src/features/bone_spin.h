#pragma once

// ------------------------------------------------------------------------------------------------
// C-C3: BoneSimulatorTask TTAS + _mm_pause spinlock (bench 0x14189CAA0 / retail 0x1417FD540)
// Original spins 100,000 times issuing `lock cmpxchg` unconditionally on every iteration,
// hammering the cache line under contention. Replace with read-only TTAS + _mm_pause (256 spins)
// before falling back to the game's original yield thunk (SwitchToThread/Sleep(0)).
// ------------------------------------------------------------------------------------------------
static HookDef kHookBoneSpin = {"BoneSpinlock", 0, 6, -1, 0, aob::P_BONE_SPIN, F_BONESPIN};

typedef void(__fastcall* PFN_BoneSpinAcquire)(volatile long* lock);
typedef void(__fastcall* PFN_BoneYieldThunk)(uint32_t zeroArg);

static PFN_BoneSpinAcquire o_BoneSpinAcquire = nullptr;
static PFN_BoneYieldThunk  o_BoneYieldThunk = nullptr;

static std::atomic<long long> g_boneSpinCalls{0};
static std::atomic<long long> g_boneSpinContended{0};
static std::atomic<long long> g_boneSpinYields{0};

#ifdef VERIFY_EQUIVALENCE
static FStats g_vBoneSpin;
#endif

static void __fastcall hk_BoneSpinAcquire(volatile long* lock)
{
    feat_seen(F_BONESPIN);
    if (!lock) return;
    nt_add(g_boneSpinCalls, 1);

    if (_InterlockedCompareExchange(lock, 1L, 0L) != 0L) {
        g_boneSpinContended.fetch_add(1, std::memory_order_relaxed);
        for (;;) {
            for (int spin = 0; spin < 256; ++spin) {
                if (*lock == 0L && _InterlockedCompareExchange(lock, 1L, 0L) == 0L) {
                    goto acquired;
                }
                _mm_pause();
            }
            g_boneSpinYields.fetch_add(1, std::memory_order_relaxed);
            if (o_BoneYieldThunk) o_BoneYieldThunk(0u);
            else SwitchToThread();
        }
    }

acquired:
#ifdef VERIFY_EQUIVALENCE
    {
        const long long vIdx = g_vBoneSpin.calls.fetch_add(1, std::memory_order_relaxed);
        if (fin_verify(g_vBoneSpin, vIdx)) {
            long val = *lock;
#ifdef SWIFTCAST_SELFTEST
            if (g_finTestCorrupt & 4194304u) val = 0L;
#endif
            g_vBoneSpin.verified.fetch_add(1, std::memory_order_relaxed);
            if (val != 1L) {
                if (fin_fail(g_vBoneSpin))
                    logf("VERIFY MISMATCH bone_spinlock: lock=%p value=%ld after acquire (expected 1)", (const void*)lock, val);
            } else {
                g_vBoneSpin.ok.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
#endif
    return;
}

static void bone_spin_bind(const aob::Result& r)
{
    kHookBoneSpin.rva = r.ok[aob::T_BONESPIN] ? r.boneSpin : 0u;
}

static bool bone_spin_install(uint8_t* base, const CpuCaps&)
{
    if (!g_res.ok[aob::T_BONESPIN] || !g_res.boneSpinYield || !prologue_ok(base, kHookBoneSpin)) {
        logf("bone_spinlock: %s - NOT hooked",
             g_res.ok[aob::T_BONESPIN] ? "prologue mismatch / yield thunk missing" : g_res.why[aob::T_BONESPIN]);
        return false;
    }
    o_BoneYieldThunk = (PFN_BoneYieldThunk)(base + g_res.boneSpinYield);
    o_BoneSpinAcquire = (PFN_BoneSpinAcquire)install_hook(base, kHookBoneSpin, (void*)&hk_BoneSpinAcquire);
    if (o_BoneSpinAcquire) {
        feat_track(F_BONESPIN);
        logf("bone_spinlock: TTAS+_mm_pause (256 spins -> yield thunk +0x%X)", g_res.boneSpinYield);
    }
    return o_BoneSpinAcquire != nullptr;
}

static int bone_spin_extra_json(char* dst, size_t cap)
{
    return snprintf(dst, cap, ", \"bone_spin_calls\": %lld, \"bone_spin_contended\": %lld, \"bone_spin_yields\": %lld",
                    g_boneSpinCalls.load(std::memory_order_relaxed),
                    g_boneSpinContended.load(std::memory_order_relaxed),
                    g_boneSpinYields.load(std::memory_order_relaxed));
}

static void bone_spin_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_BONESPIN])
        logf("aob: bone_spinlock +0x%X yieldThunk +0x%X", r.boneSpin, r.boneSpinYield);
}

#ifdef VERIFY_EQUIVALENCE
static FStats* bone_spin_fstats() { return &g_vBoneSpin; }
#endif

static const FeatureOps kOps_BoneSpin = {
    bone_spin_bind, bone_spin_install, nullptr, nullptr,
    "bone_spinlock", "boneSpin", nullptr, bone_spin_extra_json, bone_spin_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , bone_spin_fstats
#endif
};
