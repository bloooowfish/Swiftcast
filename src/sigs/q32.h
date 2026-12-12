// src/sigs/q32.h - IDA-extracted signatures for q32 (tools/ida_gen_sigs.py).
#pragma once
#include "sig_types.h"

namespace aobsig {

// unpackQuaternion32 kernel entry | IDA: Havok::PoseOrCloth_1F43A30 @ 0x141ff5840 (24 B, expectHits=1)
static const Sig kQ32K = {"Q32K", 1, "4C 8B DC 48 81 EC 98 00 00 00 44 8B 01 41 8B C8 F3 0F 10 05 ? ? ? ?"};

// q32 B-spline caller entry | IDA: bench_sub_141FE4760 @ 0x141fe4760 (70 B, expectHits=1)
static const Sig kQ32C = {"Q32C", 1,
    "48 89 74 24 20 41 56 48 83 EC 20 48 8B 02 45 8B F0 48 83 C0 03 48 8B F2 "
    "48 83 E0 FC 48 89 02 45 85 C9 78 ? 8B 44 24 50 48 89 5C 24 30 41 2B C1 "
    "48 8B 5C 24 58 48 89 6C 24 38 41 8D 69 01 C1 E0 02 48 89 7C 24 40"};
} // namespace aobsig
