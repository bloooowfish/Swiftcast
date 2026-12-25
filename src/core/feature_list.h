#pragma once
// Single source of truth for all runtime features.
// To add or remove a feature:
//   1. Add/remove its module (src/features/<name>.h + src/sigs/<name>.h) and include line in all_features.h / aob_sigs.h.
//   2. Add/remove its row below.
//   3. Add/remove LANG_EN_<ENUM> and LANG_KO_<ENUM> in src/ui/lang/{en,ko}.h.
// Nothing in config_log.h, hook_engine.h, aob_bind.h, swiftcast.cpp, or src/ui/ needs editing.
//
// X(ENUM, cfgField, iniKey, target, depTarget, iniOnVal, uiGroup, uiOrder, opsSym)
//   uiGroup: 0 Scene Rendering, 1 Graphics Card, 2 Memory & Multitasking, 3 Character Animation, 4 Terrain & Collision
//            (Detail tab: column 0 = groups 0, 1; column 1 = groups 2, 3, 4). uiOrder: position inside its group.
#define SWIFTCAST_FEATURES(X) \
    X(F_SST,        sst,         "sst_prefilter",      T_SST2,      T_COUNT,    2, 4, 0, kOps_Sst)       \
    X(F_ICM,        icm,         "icm_batch",          T_ICM,       T_COUNT,    1, 4, 1, kOps_Icm)       \
    X(F_POSTTICK,   posttick,    "posttick_prefetch",  T_POSTTICK,  T_COUNT,    1, 0, 0, kOps_Posttick)  \
    X(F_Q40,        q40,         "q40",                T_Q40,       T_COUNT,    1, 3, 0, kOps_Q40)       \
    X(F_Q32,        q32,         "q32_batch",          T_Q32C,      T_Q32K,     1, 3, 1, kOps_Q32)       \
    X(F_OCCL,       occl,        "occl",               T_OCCL,      T_COUNT,    1, 0, 6, kOps_Occl)      \
    X(F_OCCLSNAP,   occlSnap,    "occl_snapshot",      T_PREP,      T_COUNT,    1, 0, 7, kOps_OcclSnap)  \
    X(F_PCBWRAP,    pcbWrap,     "pcb_wrapper",        T_PCBWRAP,   T_COUNT,    1, 4, 4, kOps_PcbWrap)   \
    X(F_PCBDEC,     pcbDecode,   "pcb_decode",         T_PCBDEC,    T_COUNT,    1, 4, 5, kOps_PcbDec)    \
    X(F_RAYSPHERE,  raySphere,   "raysphere_nosqrt",   T_RAYSPHERE, T_COUNT,    1, 4, 3, kOps_RaySphere) \
    X(F_POSE,       pose,        "pose_avx2",          T_POSE,      T_COUNT,    1, 3, 2, kOps_Pose)      \
    X(F_CMDSORT,    cmdSort,     "cmd_sort",           T_CMDSORT,   T_COUNT,    1, 0, 2, kOps_CmdSort)   \
    X(F_RAYTRI,     rayTri,      "raytri_batch",       T_RAYTRI,    T_COUNT,    1, 4, 2, kOps_RayTri)    \
    X(F_ALLOC,      allocLock,   "alloc_lock",         T_ALLOC,     T_COUNT,    1, 2, 0, kOps_Alloc)     \
    X(F_PTSKIP,     ptSkipIdle,  "posttick_skip_idle", T_PTSKIP,    T_POSTTICK, 1, 0, 1, kOps_PtSkip)    \
    X(F_CHAINWAKE,  chainWake,   "worker_chain_wake",  T_CHAINWAKE, T_COUNT,    1, 2, 1, kOps_ChainWake) \
    X(F_STAGING,    stagingPool, "staging_pool",       T_STAGING,   T_COUNT,    1, 0, 3, kOps_Staging)   \
    X(F_FRUSTUM,    frustum,     "frustum_avx2",       T_FRUSTUM,   T_COUNT,    1, 0, 4, kOps_Frustum)   \
    X(F_CULLOPT,    cullOpt,     "cull_opt",           T_CULLOPT,   T_COUNT,    1, 0, 5, kOps_CullOpt)   \
    X(F_SKINNING,   skinning,    "skinning_avx2",      T_SKINNING,  T_COUNT,    1, 3, 3, kOps_Skinning)  \
    X(F_GPU_COPY,   gpuCopy,     "gpu_copy_dedup",     T_GPU_EXEC,  T_COUNT,    1, 1, 0, kOps_GpuCopy)   \
    X(F_GPU_SHADOW, gpuShadow,   "gpu_shadow_cache",   T_GPU_EXEC,  T_COUNT,    1, 1, 1, kOps_GpuShadow) \
    X(F_GPU_QUERY,  gpuQuery,    "gpu_query_dnf",      T_GPU_QUERY, T_COUNT,    1, 1, 2, kOps_GpuQuery)  \
    X(F_GPU_BATCH,  gpuBatch,    "gpu_cmd_batch",      T_GPU_BATCH, T_GPU_EXEC, 1, 1, 3, kOps_GpuBatch)  \
    X(F_BONESPIN,   boneSpin,    "bone_spinlock",      T_BONESPIN,  T_COUNT,    1, 2, 2, kOps_BoneSpin)
