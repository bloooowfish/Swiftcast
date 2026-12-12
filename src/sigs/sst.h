// src/sigs/sst.h - IDA-extracted signatures for sst (tools/ida_gen_sigs.py).
#pragma once
#include "sig_types.h"

namespace aobsig {

// IntersectSweptSphereTriangle entry (X/Z early-out consts checked by ConstCheck) | IDA: IntersectSweptSphereTriangle @ 0x141dca8d0 (26 B, expectHits=1)
static const Sig kSst2 = {"SST2", 1, "48 8B C4 48 89 70 20 55 57 41 55 41 56 41 57 48 8D 68 C8 48 81 EC 10 01 00 00"};
static const ConstCheck kSst2Consts[] = {
    {0x00f7, 5, 9, 4, "\x00\x00\x80\x3f"}, // movss xmm10, dword ptr [rip + 0x41b338] (.rdata)
    {0x0119, 4, 8, 4, "\xbe\x37\x86\x35"}, // movss xmm5, dword ptr [rip + 0x4c1f3f] (.rdata)
    {0x014d, 4, 8, 4, "\xff\xff\x7f\x7f"}, // movss xmm5, dword ptr [rip + 0x4400ab] (.rdata)
    {0x0190, 4, 8, 4, "\xbe\x37\x86\x35"}, // movss xmm4, dword ptr [rip + 0x4c1ec8] (.rdata)
};
} // namespace aobsig
