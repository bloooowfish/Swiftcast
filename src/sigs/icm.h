// src/sigs/icm.h - IDA-extracted signatures for icm (tools/ida_gen_sigs.py).
#pragma once
#include "sig_types.h"

namespace aobsig {

// IntersectCheckMaterial entry (2 hits; disambiguated via fn_calls) | IDA: Common::Component::BGCollision::ColliderMesh::RayIntersectFunctor.IntersectCheckMaterial @ 0x14213aa80 (24 B, expectHits=2)
static const Sig kIcm = {"ICM", 2, "48 8B C4 4C 89 48 20 44 89 40 18 55 56 57 48 81 EC 90 00 00 00 48 8B F1"};

// delegate thunk + xor al,al; ret neighbour | IDA: sub_14213BB90 @ 0x14213bb90 (24 B, expectHits=1)
static const Sig kIcmThunk = {"ICM_THUNK", 1, "4C 8B D1 48 63 49 48 49 03 CA 49 FF 62 40 CC CC 32 C0 C3 CC CC CC CC CC"};

// ICM callback 0 (leaf) | IDA: sub_14213BE80 @ 0x14213be80 (20 B, expectHits=1)
static const Sig kIcmCb0 = {"ICM_CB0", 1, "48 8B 54 24 48 F3 0F 10 4C 24 40 F3 0F 10 02 0F 2F C1 72 ?"};

// ICM callback 1 (leaf) | IDA: sub_14213BEB0 @ 0x14213beb0 (22 B, expectHits=1)
static const Sig kIcmCb1 = {"ICM_CB1", 1, "4C 8B 4C 24 48 4C 8B C1 F3 0F 10 5C 24 40 F3 41 0F 10 21 0F 28 C4"};

// ICM callback 2 | IDA: IntersectCallbackNonHoriz @ 0x14213bd30 (21 B, expectHits=1)
static const Sig kIcmCb2 = {"ICM_CB2", 1, "48 89 5C 24 08 57 48 83 EC 30 48 8B 9C 24 ? ? ? ? 48 8B F9"};

// ICM callback 3 | IDA: IntersectCallbackMoreOrthoNonHoriz @ 0x14213bda0 (21 B, expectHits=1)
static const Sig kIcmCb3 = {"ICM_CB3", 1, "48 89 5C 24 08 57 48 83 EC 40 48 8B BC 24 ? ? ? ? 4C 8B D2"};
} // namespace aobsig
