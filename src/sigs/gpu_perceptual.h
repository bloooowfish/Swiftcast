// src/sigs/gpu_perceptual.h - IDA-style signatures for Phase C opt-in perceptual GPU optimizations and auto-bypass.
#pragma once
#include "sig_types.h"

namespace aobsig {

// ShadowManager.UpdateShadows Cutscene + GPose predicate call block (bench 0x1402ca059 / retail 0x1402bef39, 45 B, expectHits=1)
static const Sig kShadowCsGpose = {"SHADOW_CS_GPOSE", 1,
    "E8 ?? ?? ?? ?? 33 D2 48 8B C8 E8 ?? ?? ?? ?? 44 0F B6 E8 E8 ?? ?? ?? ?? "
    "48 8D 88 B0 03 00 00 E8 ?? ?? ?? ?? 48 8B 54 24 70 88 44 24 20"};

// ShadowView28_Dispatch entry (bench 0x1402e1160 / retail 0x1402d2bd0, 51 B, expectHits=1)
static const Sig kShadowV28Disp = {"SHADOW_V28_DISP", 1,
    "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 0F B6 42 18 48 8B FA C0 E8 "
    "02 48 8B F1 A8 01 74 27 48 8B 15 ?? ?? ?? ?? 33 DB 44 8B C3 48 8D 82 90 "
    "00 00 00"};

// ShadowCsmCamera_Vf6 entry (bench 0x14026c5f0 / retail 0x140263c30, 63 B, expectHits=1)
static const Sig kShadowCsmVf6 = {"SHADOW_CSM_VF6", 1,
    "4C 8B DC 49 89 5B 18 49 89 73 20 57 48 81 EC F0 00 00 00 48 8B 05 ?? ?? ?? ?? "
    "48 33 C4 48 89 84 24 E8 00 00 00 48 0F BF 91 A6 02 00 00 48 8B F1 "
    "66 0F 6F 05 ?? ?? ?? ?? 48 8B 3D ?? ?? ?? ??"};

} // namespace aobsig
