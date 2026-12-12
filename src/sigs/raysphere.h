// src/sigs/raysphere.h - IDA-extracted signatures for raysphere (tools/ida_gen_sigs.py).
#pragma once
#include "sig_types.h"

namespace aobsig {

// ColliderMesh.Raycast call IntersectRaySphere site | IDA: Common::Component::BGCollision::ColliderMesh.Raycast @ 0x14213859e (35 B, expectHits=1)
static const Sig kRsCaller = {"RS_CALLER", 1, "E8 ? ? ? ? 84 C0 0F 84 ? ? ? ? 48 83 BF ? ? ? ? 00 0F 84 ? ? ? ? 48 8B 07 48 8D 54 24 20"};

// IntersectRaySphere entry prefix (match_at-only; never scanned) | IDA: IntersectRaySphere @ 0x14213e0c0 (48 B, expectHits=0)
static const Sig kRsFn = {"RS_FN", 0,
    "40 53 48 83 EC 40 F3 0F 10 19 49 8B D9 F3 0F 10 61 04 F3 41 0F 5C 60 04 "
    "F3 41 0F 5C 18 F3 0F 10 51 08 F3 41 0F 5C 50 08 0F 29 74 24 30 0F 28 F4"};
} // namespace aobsig
