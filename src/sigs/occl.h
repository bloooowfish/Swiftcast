// src/sigs/occl.h - IDA-extracted signatures for occl (tools/ida_gen_sigs.py).
#pragma once
#include "sig_types.h"

namespace aobsig {

// SoftwareOcclusionInner entry | IDA: CullingManager::SoftwareOcclusionInner @ 0x140258bf0 (32 B, expectHits=1)
static const Sig kOccl = {"OCCL", 1, "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 50 65 48 8B 04 25 ? ? ? ? 48 8B F9"};
static const ConstCheck kOcclConsts[] = {
    {0x0064, 5, 9, 4, "\x00\x00\x80\x3f"}, // movss xmm8, dword ptr [rip + 0x1f8d0ab] (.rdata)
    {0x021b, 3, 7, 16, "\x00\x00\x80\x3f\x00\x00\x80\x3f\x00\x00\x00\x00\x00\x00\x00\x00"}, // movaps xmm0, xmmword ptr [rip + 0x1fb400e] (.rdata)
};

// PrepareOcclusion entry | IDA: Client::Graphics::Culling::CullingManager.PrepareOcclusion @ 0x14025ba30 (25 B, expectHits=1)
static const Sig kPrep = {"PREP", 1, "4C 8B DC 49 89 5B 18 57 48 81 EC C0 00 00 00 48 8B 05 ? ? ? ? 48 33 C4"};
} // namespace aobsig
