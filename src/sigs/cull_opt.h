#pragma once
#include "sig_types.h"

namespace aobsig {

static const Sig kCullTrim = {"CULL_TRIM", 1, "F3 0F 7F 00 48 8D 40 10 48 83 E9 01 75 F2 48 8B CE 84 D2 74 07 E8 ? ? ? ?"};
static const Sig kCullScan = {"CULL_SCAN", 1, "33 C0 0F B7 D8 0F B7 F0 0F B7 F8 44 8B F8 66 90"};

} // namespace aobsig
