#pragma once
#include "sig_types.h"

namespace aobsig {

static const Sig kFrustumB = {"FRUSTUM_B", 1, "48 89 5C 24 08 57 48 83 EC 30 48 8B 44 24 68 48 8B FA 44 8B 5C 24 60"};
static const Sig kFrustumSphere = {"FRUSTUM_SPHERE", 1, "48 83 EC 18 0F 29 34 24 41 0F 10 30 0F 28 E6 0F 28 D6 0F C6 E6 00"};
static const Sig kFrustumAabb = {"FRUSTUM_AABB", 1, "48 83 EC 78 41 0F 10 20 0F 10 2A 0F 28 D4 0F 29 74 24 60 0F 28 DC"};
static const Sig kFrustumChunk = {"FRUSTUM_CHUNK", 1, "4C 8B DC 53 56 57 41 54 41 55 48 81 EC 50 01 00 00 48 8B 05 ? ? ? ?"};

static const ConstCheck kFrustumAabbConsts[] = {
    {0x00b6, 3, 7, 16, "\xff\xff\xff\x7f\xff\xff\xff\x7f\xff\xff\xff\x7f\xff\xff\xff\x7f"}, // movaps xmm1, xmmword ptr [rip + 0x1fb4f13] (.rdata)
};
static const ConstCheck kFrustumChunkConsts[] = {
    {0x0095, 4, 8, 16, "\xff\xff\xff\x7f\xff\xff\xff\x7f\xff\xff\xff\x7f\xff\xff\xff\x7f"}, // movaps xmm11, xmmword ptr [rip + 0x1fb61c3] (.rdata)
};

} // namespace aobsig
