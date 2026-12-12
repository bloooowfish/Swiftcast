#pragma once
#include "sig_types.h"

namespace aobsig {

static const Sig kRtTri = {"RT_TRI", 1, "48 8B C4 48 81 EC 98 00 00 00 4C 8B 94 24 ? ? ? ? F3 41 0F 10 58 04"};
static const Sig kRtLoop = {"RT_LOOP", 2, "4C 8B DC 4D 89 4B 20 53 56 41 56 48 81 EC 90 00 00 00 33 DB"};

static const ConstCheck kRtTriConsts[] = {
    {0x00fe, 3, 7, 4, "\x6f\x12\x83\x3a"}, // comiss xmm7, dword ptr [rip + 0xa873f] (.rdata)
};

} // namespace aobsig
