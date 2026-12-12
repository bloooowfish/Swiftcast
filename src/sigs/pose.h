// src/sigs/pose.h - IDA-extracted signatures for pose (tools/ida_gen_sigs.py).
#pragma once
#include "sig_types.h"

namespace aobsig {

// hkaPose::setPoseLocalSpace entry | IDA: sub_141FC0320 @ 0x141fc0320 (21 B, expectHits=1)
static const Sig kPose = {"POSE", 1, "48 8B 01 4C 8B C1 4C 63 48 30 48 8B 02 48 8B 51 08 43 8D 0C 49"};

// hkaPose::setPoseModelSpace entry | IDA: sub_141FC0390 @ 0x141fc0390 (21 B, expectHits=1)
static const Sig kPoseModel = {"POSE_MODEL", 1, "48 8B 01 4C 8B C1 4C 63 48 30 48 8B 02 48 8B 51 18 43 8D 0C 49"};

// hkaPose::calculateBoneModelSpace entry | IDA: ?calculateBoneModelSpace@hkaPose@@AEBAAEBVhkQsTransformf@@H@Z @ 0x141fc1780 (19 B, expectHits=1)
static const Sig kPoseCalcbone = {"POSE_CALCBONE", 1, "40 53 48 83 EC 10 4C 8B 49 28 4C 8B D1 4C 63 DA 49 8B DB"};
static const ConstCheck kPoseCalcboneConsts[] = {
    {0x011f, 3, 7, 16, "\x00\x00\x00\x3f\x00\x00\x00\x3f\x00\x00\x00\x3f\x00\x00\x00\x3f"}, // subps xmm0, xmmword ptr [rip + 0xa490da] (.data)
};
} // namespace aobsig
