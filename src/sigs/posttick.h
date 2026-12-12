// src/sigs/posttick.h - IDA-extracted signatures for posttick (tools/ida_gen_sigs.py).
#pragma once
#include "sig_types.h"

namespace aobsig {

// DeviceDX11.PostTick notifier loop A (vtbl+0x10; exact patch span) | IDA: Client::Graphics::Kernel::DeviceDX11.PostTick @ 0x1402280e8 (30 B, expectHits=1)
static const Sig kPtLoopA = {"PT_LOOP_A", 1, "48 8B 1D ? ? ? ? 48 85 DB 74 12 48 8B 03 48 8B CB FF 50 10 48 8B 5B 10 48 85 DB 75 EE"};

// DeviceDX11.PostTick notifier loop C (vtbl+0x10; exact patch span) | IDA: Client::Graphics::Kernel::DeviceDX11.PostTick @ 0x14022816c (38 B, expectHits=1)
static const Sig kPtLoopC = {"PT_LOOP_C", 1, "48 8B 1D ? ? ? ? 48 85 DB 74 1A 0F 1F 84 00 00 00 00 00 48 8B 03 48 8B CB FF 50 10 48 8B 5B 10 48 85 DB 75 EE"};

// DeviceDX11.PostTick notifier loop B (vtbl+0x08; exact patch span) | IDA: Client::Graphics::Kernel::DeviceDX11.PostTick @ 0x140228502 (32 B, expectHits=1)
static const Sig kPtLoopB = {"PT_LOOP_B", 1, "48 8B 1D ? ? ? ? 48 85 DB 74 14 66 90 48 8B 03 48 8B CB FF 50 08 48 8B 5B 10 48 85 DB 75 EE"};

// Notifier.Link entry | IDA: Client::Graphics::Kernel::Notifier.Link @ 0x140216ff0 (31 B, expectHits=1)
static const Sig kNotifLink = {"NOTIF_LINK", 1, "40 53 48 83 EC 20 48 8B D9 48 8D 0D ? ? ? ? FF 15 ? ? ? ? 48 8B 05 ? ? ? ? 33 C9"};

// Notifier.Unlink entry | IDA: Client::Graphics::Kernel::Notifier.Unlink @ 0x140217050 (28 B, expectHits=1)
static const Sig kNotifUnlink = {"NOTIF_UNLINK", 1, "40 53 48 83 EC 20 48 8B D9 48 8D 0D ? ? ? ? FF 15 ? ? ? ? 48 8B 4B 08 33 D2"};

// Texture Notifier[1] Map callback | IDA: bench_sub_14021AEA0 @ 0x14021aea0 (22 B, expectHits=1)
static const Sig kTexMap = {"TEX_MAP", 1, "40 53 48 83 EC 40 8B 41 3C 48 8B D9 25 10 00 10 00 3D 10 00 10 00"};

// DynBuf/VB Notifier[1] Map body (+0x14 of function; 2 hits) | IDA: Client::Graphics::Kernel::IndexBuffer.Unmap @ 0x14021f334 (23 B, expectHits=2)
static const Sig kBufMap = {"BUF_MAP", 2, "48 85 D2 74 ? 8B 49 1C F6 C1 11 74 ? 8B C1 48 89 7C 24 50 83 E0 01"};

// IndexBuffer Notifier[1] Map callback | IDA: bench_sub_14021FA50 @ 0x14021fa50 (23 B, expectHits=1)
static const Sig kIbMap = {"IB_MAP", 1, "40 53 48 83 EC 40 8B 05 ? ? ? ? 48 8B D9 4C 8B 54 C1 28 4D 85 D2"};

// ConstantBuffer Notifier[2] Upload callback | IDA: bench_sub_140220330 @ 0x140220330 (19 B, expectHits=1)
static const Sig kCbUpload = {"CB_UPLOAD", 1, "48 89 5C 24 10 57 48 83 EC 40 8B 05 ? ? ? ? 48 8B D9"};
} // namespace aobsig
