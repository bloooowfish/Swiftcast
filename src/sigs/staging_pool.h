#pragma once
#include "sig_types.h"

namespace aobsig {

static const Sig kDynbufMap = {"DYNBUF_MAP", 1, "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 8B 49 38 41 8B F8 45 85 C0 75 ? 8B F9 2B FA 8D 04 3A 3B C8 0F 82 ? ? ? ? 8B 4B 3C F6 C1 03"};
static const Sig kDynbufUpload = {"DYNBUF_UPLOAD", 1, "40 53 48 83 EC 40 48 8B D9 4C 8B D2 48 8B 89 ? ? ? ? 48 85 C9"};
static const Sig kVtxbufMap = {"VTXBUF_MAP", 1, "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 8B 49 38 41 8B F8 45 85 C0 75 ? 8B F9 2B FA 8D 04 3A 3B C8 72 ? 8B 4B 3C"};
static const Sig kIdxbufMap = {"IDXBUF_MAP", 1, "48 89 5C 24 08 57 48 83 EC 20 48 8B D9 8B 49 38 41 8B F8 45 85 C0 75 ? 8B F9 2B FA 8D 04 3A 3B C8 0F 82 ? ? ? ? 8B 4B 40 F6 C1 03"};
static const Sig kUploadDraw = {"UPLOAD_DRAW", 1, "4C 8B DC 55 41 57 48 83 EC 58 49 89 5B 08 45 33 C0 48 8B 5A 30"};
static const Sig kUploadSrb = {"UPLOAD_SRB", 1, "45 85 C0 0F 84 ? ? ? ? 48 89 7C 24 20 41 56 48 83 EC 40"};

} // namespace aobsig
