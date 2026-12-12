#pragma once
#include "sig_types.h"

namespace aobsig {

static const Sig kWakeAll = {"WAKE_ALL", 1, "48 89 5C 24 08 57 48 83 EC 20 33 DB 48 8B F9 39 59 10 76 ?"};
static const Sig kInnerRun = {"INNER_RUN", 1, "40 56 48 83 EC 40 48 8B F1 48 8B 0D ? ? ? ? E8 ? ? ? ?"};

} // namespace aobsig
