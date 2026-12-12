// src/sigs/pcb.h - IDA-extracted signatures for pcb (tools/ida_gen_sigs.py).
#pragma once
#include "sig_types.h"

namespace aobsig {

// MeshPCB intersect wrapper (3 sibling hits) | IDA: bench_sub_14213A3E0 @ 0x14213a3e0 (25 B, expectHits=3)
static const Sig kPcbWrap = {"PCB_WRAP", 3, "48 81 EC 48 0C 00 00 48 8B 05 ? ? ? ? 48 33 C4 48 89 84 24 ? ? ? ?"};

// MeshPCB.IntersectImpl entry | IDA: Common::Component::BGCollision::MeshPCB.IntersectImpl @ 0x1421390f0 (41 B, expectHits=1)
static const Sig kPcbHead = {"PCB_HEAD", 1, "48 8B C4 4C 89 48 20 4C 89 40 18 48 89 50 10 55 53 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC C8 01 00 00"};
static const ConstCheck kPcbHeadConsts[] = {
    {0x009c, 4, 8, 4, "\x00\xff\x7f\x47"}, // movss xmm0, dword ptr [rip + 0xde1c8] (.rdata)
};

// IntersectImpl leaf decode window (memcpy call + loop head + jae exit) | IDA: Common::Component::BGCollision::MeshPCB.IntersectImpl @ 0x14213920b (40 B, expectHits=1)
static const Sig kPcbDec = {"PCB_DEC", 1, "E8 ? ? ? ? 49 8B 55 18 0F B7 42 2C 48 8D 0C 40 4C 8D 14 8B 33 DB 44 8B CB 66 3B 5A 28 0F 83 ? ? ? ? 48 8B 4D D0"};
} // namespace aobsig
