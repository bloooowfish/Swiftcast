#pragma once
#include "sig_types.h"

namespace aobsig {

static const Sig kQsToMat4 = {"QS_TO_MAT4", 1, "48 89 5C 24 08 57 48 81 EC F0 00 00 00 48 8B FA 48 8B D9"};
static const Sig kSkinLoop = {"SKIN_LOOP", 1, "0F B7 ? 0F B7 D0 48 C1 E8 0C 48 69 C0 30 02 00 00 66 23 D3 4A 8B 8C ? 48 01 00 00 48 85 C9 75 05 49 8B ? EB 25 48 8B 41 28 44 0F B7 C2 42 F6 04 80 02 75 0E 4B 8D 04 40 48 C1 E0 04 48 03 41 18 EB 08 41 8B D0 E8 ? ? ? ? 48 8D 55 F0 48 8B C8 E8 ? ? ? ?"};

} // namespace aobsig
