#pragma once
#include "sig_types.h"

namespace aobsig {

static const Sig kGather = {"GATHER", 1, "E8 ? ? ? ? 44 8D 66 01 44 8B CB 45 8B C4 49 8B D6 49 8B CF E8 ? ? ? ? 33 ED"};
static const Sig kCmdSort = {"CMD_SORT", 2, "40 56 57 41 54 41 56 48 83 EC 28 49 63 F9 4C 8B F2 49 63 F0"};

} // namespace aobsig
