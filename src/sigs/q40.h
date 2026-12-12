// src/sigs/q40.h - IDA-extracted signatures for q40 (tools/ida_gen_sigs.py).
#pragma once
#include "sig_types.h"

namespace aobsig {

// unpackQuaternion40 entry | IDA: Havok::PoseOrCloth_1F43D70 @ 0x141ff5b80 (25 B, expectHits=1)
static const Sig kQ40 = {"Q40", 1, "48 83 EC 38 F3 0F 10 05 ? ? ? ? 4C 8D 0D ? ? ? ? F3 0F 11 44 24 48"};
static const ConstCheck kQ40Consts[] = {
    {0x0004, 4, 8, 4, "\x00\xe0\xff\x44"}, // movss xmm0, dword ptr [rip + 0x659d48] (.rdata)
    {0x000c, 3, 7, 16, "\x00\x01\x00\x00\x01\x02\x00\x00\x03\x04\x00\x00\x00\x00\x00\x00"}, // lea r9, [rip + 0x659ced] (.rdata)
    {0x0025, 4, 8, 4, "\x97\x1b\xb5\x39"}, // movss xmm0, dword ptr [rip + 0x659d0b] (.rdata)
    {0x00a7, 3, 7, 16, "\x00\x00\x00\x00\xff\xff\xff\xff\x00\x00\x00\x00\x00\x00\x00\x00"}, // movaps xmm1, xmmword ptr [rip + 0x659a42] (.rdata)
    {0x00c9, 4, 8, 16, "\xff\x0f\x00\x00\xff\x0f\x00\x00\xff\x0f\x00\x00\x00\x00\x00\x00"}, // pand xmm2, xmmword ptr [rip + 0x659c3f] (.rdata)
    {0x00d1, 4, 8, 16, "\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\xff\x07\x00\x00"}, // por xmm2, xmmword ptr [rip + 0x659c47] (.rdata)
    {0x00f7, 3, 7, 16, "\x00\x00\x80\x3f\x00\x00\x80\x3f\x00\x00\x80\x3f\x00\x00\x80\x3f"}, // movaps xmm3, xmmword ptr [rip + 0xa14c12] (.data)
};
} // namespace aobsig
