// src/sigs/bone_spin.h - IDA-style signature for BoneSimulatorTask TTAS spinlock (C-C3).
#pragma once
#include "sig_types.h"

namespace aobsig {

// BoneSimulatorTask spinlock acquire (bench 0x14189caa0 / retail 0x1417fd540, 28 B, expectHits=1)
static const Sig kBoneSpin = {"BONE_SPIN", 1,
    "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 BF 01 00 00 00 33 C9 33 C0 F0 0F "
    "B1 3B 74 38"};

} // namespace aobsig
