// aob_selftest.cpp - the AOB resolver of the DLL (aob.h via resolve_image() of swiftcast.cpp) on read-only mappings of
// both builds, checked against the static analysis table (HANDOFF_Retail_VersionProxy_Prompt.md / IDA_Findings_Phase2.md)
// and against an independent capstone decode of the derived operands (tools/, pe_ro.py):
//   21 targets + kNotifierHead, g_pcbImpl, o_RaySphere, the ICM thunk / callbacks, the PCB decode sites, the matrix
//   stores of PrepareOcclusion, the 4 SST2 constants, 65535.0f and the 21 q32 constants: every one exact.
// The mappings (LoadLibraryExW DONT_RESOLVE_DLL_REFERENCES) are only read. Fail-safe cases run on a private heap copy
// of the retail image: a broken signature, a duplicated function (2 hits) and a changed constant must each disable only
// the targets that depend on it, with a reason, and leave the others resolved.
// --equiv (default when the sibling test exes exist): runs the bit-exact equivalence self-tests on both mappings
// (hook_selftest, icm_hook_selftest, final_selftest_perf, final_selftest_verify) and collects their verdicts.
#define SWIFTCAST_SELFTEST
#include "../src/swiftcast.cpp"
#include "test_common.h"
#include <vector>
#include <string>

static int g_fail;
static void check(bool ok, const char* fmt, ...)
{
    char b[600];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof(b), fmt, ap); va_end(ap);
    printf("  %-118s %s\n", b, ok ? "ok" : "FAIL");
    if (!ok) ++g_fail;
}

struct Expect {
    const char* label;
    const wchar_t* path;
    uint32_t tds, size;
    uint64_t t[aob::T_COUNT];                 // VAs (posttick: loop A, raysphere: the call site, pcbdec: the memcpy call)
    uint64_t ptLoop[3], ptHead, ptFunc;
    uint64_t icmThunk, icmCb[4];
    uint64_t pcbImpl, pcbCall, pcbLoop, pcbExit, pcb65535;
    uint64_t rsCaller, rsFn;
    uint64_t prepMatrix;
    uint64_t gather, rtTri, rtLoopMat, rtLoopAll;
    uint64_t sst[4];
    uint64_t q32[aob::kQ32KFields];
    uint64_t allocPoolRealloc, allocPoolFree, allocHeapAlloc, allocHeapRealloc, allocHeapFree;
    uint64_t notifLink, notifUnlink, notifCs, fnTexMap, fnBufMap[2], fnIbMap, fnCbUpload;
    uint64_t wakeAll, innerRun, innerLoop, innerEpilogue, ringBuf, ringCs, ringHead, ringTail;
    uint64_t dynBufMap, dynBufUpload, vbMap, ibMap, uploadDraw, uploadSrb, texUpload, mapFrameIdx, uploadFrameIdx, allocMgr;
    uint32_t stagingOff, d3dBufOff, mappedPtrOff;
    uint64_t poseModel, poseCalcBone, frustumSphere, frustumAabb, frustumChunk;
    uint64_t cullTrim, cullTrimExit, cullScan, cullScanFn, cullScanExit;
    uint64_t qsToMat4, skinPatch, skinLoopHead, skinOffCont, skinExit;
    uint8_t skinRegLayout, skinTranspose4x3;
    uint64_t gpuRtFrame, gpuExecCmd, gpuDevicePtr, gpuQueryRing, gpuSetRt, gpuSetScissor, gpuSetVp;
    uint64_t dlssUpdate, dlssInit, dlssOptSet, dlssQueueCrt, dlssCrtCb, dlssReleaseFeat, ngxInit, ngxEvalExt;
    uint64_t dlssRmPtr;
    uint32_t dlssRmMinHOff;
    uint64_t boneSpinYield;
    uint64_t evGetFramework, evFrameworkPtr, evIsInCutscene, evIsInGPose;
    uint64_t v28RenderSlot, v28ShadowMgrPtr, v28RtMgrPtr, v28ShadowCfgPtr;
    uint8_t v28PerSlotDsvOff;
    uint64_t csmVf6, csmUpdateConst;
};

// target order: sst2 icm posttick q40 q32k q32c occl prep pcbwrap pcbdec raysphere pose cmd_sort raytri alloc pt_skip chainwake staging frustum cull_opt skinning gpu_exec gpu_query gpu_batch gpu_dlss bonespin gpu_v28
static const Expect kBench = {
    "Bench", kBenchExe, 0x6B06A7AFu, 0x3946000u,
    {0x141DCA8D0, 0x14213AA80, 0x1402280E8, 0x141FF5B80, 0x141FF5840, 0x141FE4760, 0x140258BF0, 0x14025BA30, 0x14213A3E0, 0x14213920B,
     0x14213859E, 0x141FC0320, 0x140216DF0, 0x14213AC20, 0x14034FF50, 0x140216FF0, 0x14005F980, 0x14021E610, 0x140257D90, 0x140254230, 0x142004930,
     0x140235B10, 0x14023B5D0, 0x14022C660, 0x14038E610, 0x14189CAA0, 0x1402E1160},
    {0x1402280E8, 0x14022816C, 0x140228502}, 0x142A26F98, 0x140227A40,
    0x14213BB90, {0x14213BE80, 0x14213BEB0, 0x14213BD30, 0x14213BDA0},
    0x1421390F0, 0x14213920B, 0x142139220, 0x1421392AE, 0x14221735C,
    0x1421384D0, 0x14213E0C0,
    0x14025BC24,
    0x14023CEE0, 0x14213D3A0, 0x14213AC20, 0x14213B300,
    {0x1421E5D08, 0x14228C930, 0x14220AAD0, 0x14228C930},
    {0x14264F8BC, 0x14264F8C0, 0x142654A80, 0x142A0A890, 0x14264F920, 0x142A0AB90, 0x1426549C0, 0x142654A00, 0x142654A40, 0x142654A10,
     0x142654A20, 0x142654A30, 0x142654990, 0x1426549A0, 0x1426549B0, 0x142654960, 0x142654970, 0x142654980, 0x142654A70, 0x14264F6A0,
     0x14264F650},
    0x14034ECA0, 0x14034ED60, 0x14034FCC0, 0x14034FEA0, 0x14034FF50,
    0x140216FF0, 0x140217050, 0x142A26FB0, 0x14021AEA0, {0x14021EBA0, 0x14021F320}, 0x14021FA50, 0x140220330,
    0x14005F980, 0x14005EA70, 0x14005EB00, 0x14005EC7C, 0x142A20028, 0x142A20000, 0x142A1FFFC, 0x142A1FFF8,
    0x14021E610, 0x14021E6E0, 0x14021EF40, 0x14021F6D0, 0x1402330E0, 0x140233300, 0x140218980,
    0x142A26FA4, 0x142A26FA0, 0x142A25F68, 0x90, 0x48, 0x98,
    0x141FC0390, 0x141FC1780, 0x140257CE0, 0x140257EB0, 0x140256C20,
    0x140254230, 0x14025423E, 0x140254BD0, 0x140254B70, 0x140254F9B,
    0x142004930, 0x14027174E, 0x140271753, 0x140271753, 0x140271948, 0, 0,
    0x1402358A0, 0x140235B10, 0x142A1EDC0, 0x14023B5D0, 0x14022C660, 0x14022CD20, 0x14022CC70,
    0x14038E610, 0x14038EA90, 0x14038F360, 0x14038ED30, 0x14038F530, 0x14038EF40, 0x142128440, 0x140392850,
    0x142A25550, 0x716,
    0x1401FEBE0,
    0x140BC5500, 0x142BFC830, 0x140BD54C0, 0x140B5D0B0,
    0x1402E1230, 0x142A25540, 0x142A25550, 0x142A25530, 0x66,
    0x14026C5F0, 0x1402681A0,
};
static const Expect kRetail = {
    "Retail", kRetailExe, 0x6B05C702u, 0x3822000u,
    {0x141D15380, 0x1420805A0, 0x140227108, 0x141F43D70, 0x141F43A30, 0x141F30D80, 0x140250240, 0x140253080, 0x14207FF00, 0x14207ED2B,
     0x14207E0BE, 0x141F0C940, 0x140216690, 0x142080740, 0x140337230, 0x140216890, 0x140060B70, 0x14021DCB0, 0x14024F3E0, 0x14024B8E0, 0x141F50F50,
     0x140234B10, 0x14023A5A0, 0x14022B680, 0x1403758A0, 0x1417FD540, 0x1402D2BD0},
    {0x140227108, 0x14022718C, 0x140227522}, 0x14290FF28, 0x140226A60,
    0x1420816B0, {0x1420819A0, 0x1420819D0, 0x142081850, 0x1420818C0},
    0x14207EC10, 0x14207ED2B, 0x14207ED40, 0x14207EDCE, 0x14215ACB8,
    0x14207DFF0, 0x142083BE0,
    0x140253274,
    0x14023BEB0, 0x142082EC0, 0x142080740, 0x142080E20,
    {0x14212AFF8, 0x142187430, 0x142150C00, 0x142187430},
    {0x14255307C, 0x142553080, 0x142558060, 0x1428F2840, 0x1425530E0, 0x1428F2B40, 0x142557FA0, 0x142557FE0, 0x142558020, 0x142557FF0,
     0x142558000, 0x142558010, 0x142557F70, 0x142557F80, 0x142557F90, 0x142557F40, 0x142557F50, 0x142557F60, 0x142558050, 0x142552E60,
     0x142552E10},
    0x140335F80, 0x140336040, 0x140336FA0, 0x140337180, 0x140337230,
    0x140216890, 0x1402168F0, 0x14290FF40, 0x14021A740, {0x14021E180, 0x14021E8F0}, 0x14021F020, 0x14021F900,
    0x140060B70, 0x14005FC60, 0x14005FCF0, 0x14005FE6C, 0x142907F68, 0x142907F40, 0x142907F3C, 0x142907F38,
    0x14021DCB0, 0x14021DD80, 0x14021E520, 0x14021ECA0, 0x1402320E0, 0x140232300, 0x140218220,
    0x14290FF34, 0x14290FF30, 0x14290DED8, 0x88, 0x40, 0x90,
    0x141F0C9B0, 0x141F0DDA0, 0x14024F330, 0x14024F500, 0x14024E290,
    0x14024B8E0, 0x14024B8EE, 0x14024C270, 0x14024C210, 0x14024C60B,
    0x141F50F50, 0x140268E21, 0x140268E30, 0x140268E26, 0x14026909A, 1, 1,
    0x1402348A0, 0x140234B10, 0x142906D00, 0x14023A5A0, 0x14022B680, 0x14022BD40, 0x14022BC90,
    0x1403758A0, 0x140375D20, 0x1403765F0, 0x140375FC0, 0x1403767C0, 0x1403761D0, 0x14206DFD0, 0x140379AE0,
    0x14290D490, 0x706,
    0x1401FE4E0,
    0x140B7A9B0, 0x142AE2BE0, 0x140B8A630, 0x140B0C850,
    0x1402D2CA0, 0x14290D480, 0x14290D490, 0x14290D470, 0x62,
    0x140263C30, 0x14025F7E0,
};

struct Row { uint32_t rva[aob::T_COUNT]; bool ok[aob::T_COUNT]; uint32_t hits[aob::P_COUNT]; double ms; };

static uint32_t R(uint64_t va) { return (uint32_t)(va - 0x140000000ull); }

static bool run_exe(const Expect& e, Row* row)
{
    printf("\n== %s: %ls\n", e.label, e.path);
    uint8_t* base = (uint8_t*)LoadLibraryExW(e.path, nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!base) { check(false, "LoadLibraryExW(DONT_RESOLVE_DLL_REFERENCES) failed (%lu)", GetLastError()); return false; }
    // the scanner reads only: hash the whole image before and after
    const uint32_t size = ((IMAGE_NT_HEADERS64*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew))->OptionalHeader.SizeOfImage;
    auto fnv = [&] {
        uint64_t h = 1469598103934665603ull;
        for (uint32_t off = 0; off < size;) {
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery(base + off, &mbi, sizeof(mbi))) break;
            const uint32_t n = (uint32_t)std::min<uint64_t>((uint64_t)mbi.RegionSize - ((uint8_t*)(base + off) - (uint8_t*)mbi.BaseAddress), size - off);
            if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
                for (uint32_t i = 0; i < n; i += 8) { uint64_t v; memcpy(&v, base + off + i, 8); h = (h ^ v) * 1099511628211ull; }
            off += n;
        }
        return h;
    };
    const uint64_t h0 = fnv();
    const int n = resolve_image(base);
    const aob::Result& r = g_res;
    check(r.im.timeDateStamp == e.tds && r.im.sizeOfImage == e.size, "build: %s, TimeDateStamp 0x%08X, SizeOfImage 0x%X (label only, nothing gated)",
          exe_kind(r.im.timeDateStamp, r.im.sizeOfImage), r.im.timeDateStamp, r.im.sizeOfImage);
    printf("  one-pass masked scan of .text (0x%X bytes, %d signatures): %.1f ms\n", r.im.textSize, (int)aob::P_COUNT, r.scanMs);
    printf("  signature hits:");
    for (int k = 0; k < aob::P_COUNT; ++k) printf(" %s=%u", aob::kSigs[k]->name, r.patHits[k]);
    printf("\n");
    for (int k = 0; k < aob::P_COUNT; ++k)
        check(r.patHits[k] == aob::kSigs[k]->expectHits, "signature %-10s hits %u (expected %u%s)", aob::kSigs[k]->name, r.patHits[k],
              aob::kSigs[k]->expectHits, aob::kSigs[k]->expectHits > 1 ? ", resolved by the structural check below" : "");
    for (int t = 0; t < aob::T_COUNT; ++t) {
        row->ok[t] = r.ok[t]; row->rva[t] = r.rva[t];
        check(r.ok[t] && r.rva[t] == R(e.t[t]), "%-9s %-36s 0x%llX  (want 0x%llX)  %s", aob::kTargetName[t], aob::kTargetDesc[t],
              0x140000000ull + r.rva[t], (unsigned long long)e.t[t], r.why[t]);
    }
    for (int k = 0; k < aob::P_COUNT; ++k) row->hits[k] = r.patHits[k];
    row->ms = r.scanMs;
    check(n == aob::T_COUNT, "resolved %d/%d, 0 ambiguous", n, (int)aob::T_COUNT);
    // derived
    check(r.ptLoop[0] == R(e.ptLoop[0]) && r.ptLoop[1] == R(e.ptLoop[1]) && r.ptLoop[2] == R(e.ptLoop[2]),
          "posttick loops A/C/B 0x%X/0x%X/0x%X (lengths %u/%u/%u)", r.ptLoop[0], r.ptLoop[1], r.ptLoop[2], r.ptLen[0], r.ptLen[1], r.ptLen[2]);
    check(r.ptHead == R(e.ptHead) && kNotifierHeadRva == R(e.ptHead), "kNotifierHead 0x%llX from all three 'mov rbx,[rip+disp32]' (want 0x%llX)",
          0x140000000ull + r.ptHead, (unsigned long long)e.ptHead);
    check(r.ptFunc == R(e.ptFunc), "posttick loops share one pdata function 0x%llX (DeviceDX11.PostTick)", 0x140000000ull + r.ptFunc);
    bool cb = r.icmThunk == R(e.icmThunk);
    for (int i = 0; i < 4; ++i) cb = cb && r.icmCb[i] == R(e.icmCb[i]);
    check(cb, "ICM delegate thunk 0x%llX, callbacks 0x%llX 0x%llX 0x%llX 0x%llX", 0x140000000ull + r.icmThunk, 0x140000000ull + r.icmCb[0],
          0x140000000ull + r.icmCb[1], 0x140000000ull + r.icmCb[2], 0x140000000ull + r.icmCb[3]);
    check(r.pcbImpl == R(e.pcbImpl) && kPcbImplRva == R(e.pcbImpl), "g_pcbImpl (IntersectImpl) 0x%llX via the wrapper's call rel32 (want 0x%llX)",
          0x140000000ull + r.pcbImpl, (unsigned long long)e.pcbImpl);
    check(r.pcbCall == R(e.pcbCall) && r.pcbLoop == R(e.pcbLoop) && r.pcbExit == R(e.pcbExit) && r.pcbCall - r.pcbImpl < aob::kPcbDecWindow,
          "pcb decode memcpy call / loop head / loop exit 0x%X / 0x%X / 0x%X (IntersectImpl+0x%X)", r.pcbCall, r.pcbLoop, r.pcbExit, r.pcbCall - r.pcbImpl);
    check(r.pcb65535 == R(e.pcb65535) && r.pcb65535Bits == 0x477FFF00u, "65535.0f operand 0x%llX bits %08X", 0x140000000ull + r.pcb65535, r.pcb65535Bits);
    check(r.rsCaller == R(e.rsCaller) && r.rsFn == R(e.rsFn) && kRsFnRva == R(e.rsFn) && kRsSiteRva == R(e.t[aob::T_RAYSPHERE]),
          "o_RaySphere 0x%llX from the E8 rel32 at 0x%llX (ColliderMesh.Raycast 0x%llX)", 0x140000000ull + r.rsFn, 0x140000000ull + r.rsSite,
          0x140000000ull + r.rsCaller);
    check(r.prepMatrix == R(e.prepMatrix), "PrepareOcclusion matrix stores 0x%llX", 0x140000000ull + r.prepMatrix);
    check(r.gather == R(e.gather) && r.rtTri == R(e.rtTri) && r.rtLoopMat == R(e.rtLoopMat) && r.rtLoopAll == R(e.rtLoopAll) &&
              r.rtLoopMat != r.rva[aob::T_ICM],
          "Original4: GatherCommands 0x%llX, RT_TRI 0x%llX, ray loops 0x%llX / 0x%llX (!= ICM 0x%llX)",
          0x140000000ull + r.gather, 0x140000000ull + r.rtTri, 0x140000000ull + r.rtLoopMat, 0x140000000ull + r.rtLoopAll,
          0x140000000ull + r.rva[aob::T_ICM]);
    bool sc = true;
    for (int i = 0; i < 4; ++i) sc = sc && r.sstConst[i] == R(e.sst[i]);
    check(sc && r.sstOneBits == 0x3F800000u && r.sstEpsBits == 0x358637BEu && r.sstBigBits == 0x7F7FFFFFu,
          "SST2 constants one/eps/big 0x%X/0x%X/0x%X bits %08X %08X %08X", r.sstConst[0], r.sstConst[1], r.sstConst[2], r.sstOneBits, r.sstEpsBits, r.sstBigBits);
    check(r.allocPoolRealloc == R(e.allocPoolRealloc) && r.allocPoolFree == R(e.allocPoolFree) &&
              r.allocHeapAlloc == R(e.allocHeapAlloc) && r.allocHeapRealloc == R(e.allocHeapRealloc) &&
              r.allocHeapFree == R(e.allocHeapFree),
          "alloc_lock: Pool 0x%X/0x%X, Heap 0x%X/0x%X/0x%X", r.allocPoolRealloc, r.allocPoolFree, r.allocHeapAlloc,
          r.allocHeapRealloc, r.allocHeapFree);
    check(r.notifLink == R(e.notifLink) && r.notifUnlink == R(e.notifUnlink) && r.notifCs == R(e.notifCs) &&
              r.fnTexMap == R(e.fnTexMap) && r.fnBufMap[0] == R(e.fnBufMap[0]) && r.fnBufMap[1] == R(e.fnBufMap[1]) &&
              r.fnIbMap == R(e.fnIbMap) && r.fnCbUpload == R(e.fnCbUpload),
          "pt_skip: Link 0x%X, Unlink 0x%X, CS 0x%X, vtbl Tex/Buf0/Buf1/IB/CB 0x%X/0x%X/0x%X/0x%X/0x%X",
          r.notifLink, r.notifUnlink, r.notifCs, r.fnTexMap, r.fnBufMap[0], r.fnBufMap[1], r.fnIbMap, r.fnCbUpload);
    check(r.wakeAll == R(e.wakeAll) && r.innerRun == R(e.innerRun) && r.innerLoop == R(e.innerLoop) &&
              r.innerEpilogue == R(e.innerEpilogue) && r.ringBuf == R(e.ringBuf) && r.ringCs == R(e.ringCs) &&
              r.ringHead == R(e.ringHead) && r.ringTail == R(e.ringTail),
          "chainwake: WakeAll 0x%X, InnerRun 0x%X (loop 0x%X epi 0x%X), ring 0x%X cs 0x%X head 0x%X tail 0x%X",
          r.wakeAll, r.innerRun, r.innerLoop, r.innerEpilogue, r.ringBuf, r.ringCs, r.ringHead, r.ringTail);
    check(r.dynBufMap == R(e.dynBufMap) && r.dynBufUpload == R(e.dynBufUpload) &&
              r.vbMap == R(e.vbMap) && r.ibMap == R(e.ibMap) &&
              r.uploadDraw == R(e.uploadDraw) && r.uploadSrb == R(e.uploadSrb) && r.texUpload == R(e.texUpload) &&
              r.mapFrameIdx == R(e.mapFrameIdx) && r.uploadFrameIdx == R(e.uploadFrameIdx) &&
              r.allocMgr == R(e.allocMgr) && r.stagingOff == e.stagingOff &&
              r.d3dBufOff == e.d3dBufOff && r.mappedPtrOff == e.mappedPtrOff,
          "staging: Map 0x%X VB 0x%X IB 0x%X Up 0x%X Draw 0x%X SRB 0x%X TexUp 0x%X mf 0x%X uf 0x%X mgr 0x%X off(st=+0x%X d3d=+0x%X map=+0x%X)",
          r.dynBufMap, r.vbMap, r.ibMap, r.dynBufUpload, r.uploadDraw, r.uploadSrb, r.texUpload, r.mapFrameIdx, r.uploadFrameIdx,
          r.allocMgr, r.stagingOff, r.d3dBufOff, r.mappedPtrOff);
    check(r.poseModel == R(e.poseModel) && r.poseCalcBone == R(e.poseCalcBone) &&
              r.frustumSphere == R(e.frustumSphere) && r.frustumAabb == R(e.frustumAabb) &&
              r.frustumChunk == R(e.frustumChunk),
          "pose/frustum subtargets: Model 0x%X CalcBone 0x%X Sphere 0x%X AABB 0x%X Chunk 0x%X",
          r.poseModel, r.poseCalcBone, r.frustumSphere, r.frustumAabb, r.frustumChunk);
    check(r.cullTrim == R(e.cullTrim) && r.cullTrimExit == R(e.cullTrimExit) &&
              r.cullScan == R(e.cullScan) && r.cullScanFn == R(e.cullScanFn) && r.cullScanExit == R(e.cullScanExit),
          "cull_opt subtargets: Trim 0x%X->0x%X, Scan 0x%X (fn 0x%X)->0x%X",
          r.cullTrim, r.cullTrimExit, r.cullScan, r.cullScanFn, r.cullScanExit);
    check(r.qsToMat4 == R(e.qsToMat4) && r.skinPatch == R(e.skinPatch) && r.skinLoopHead == R(e.skinLoopHead) &&
              r.skinOffCont == R(e.skinOffCont) && r.skinExit == R(e.skinExit) &&
              r.skinRegLayout == e.skinRegLayout && r.skinTranspose4x3 == e.skinTranspose4x3,
          "skinning subtargets: QsToMat4 0x%X, Patch 0x%X Loop 0x%X OffCont 0x%X Exit 0x%X (L%u/T%u)",
          r.qsToMat4, r.skinPatch, r.skinLoopHead, r.skinOffCont, r.skinExit, r.skinRegLayout, r.skinTranspose4x3);
    check(r.gpuRtFrame == R(e.gpuRtFrame) && r.gpuExecCmd == R(e.gpuExecCmd) && r.gpuDevicePtr == R(e.gpuDevicePtr) &&
              r.gpuQueryRing == R(e.gpuQueryRing) && r.gpuSetRt == R(e.gpuSetRt) && r.gpuSetScissor == R(e.gpuSetScissor) &&
              r.gpuSetVp == R(e.gpuSetVp) && r.boneSpinYield == R(e.boneSpinYield) && r.occlXaddOk,
          "gpu_opt/bonespin/occl_xadd subtargets: RtFrame 0x%X ExecCmd 0x%X Dev 0x%X Query 0x%X SetRt 0x%X Scis 0x%X VP 0x%X Yield 0x%X Xadd=%d",
          r.gpuRtFrame, r.gpuExecCmd, r.gpuDevicePtr, r.gpuQueryRing, r.gpuSetRt, r.gpuSetScissor, r.gpuSetVp, r.boneSpinYield, r.occlXaddOk ? 1 : 0);
    check(r.dlssUpdate == R(e.dlssUpdate) && r.dlssInit == R(e.dlssInit) && r.dlssOptSet == R(e.dlssOptSet) &&
              r.dlssQueueCrt == R(e.dlssQueueCrt) && r.dlssCrtCb == R(e.dlssCrtCb) &&
              r.dlssReleaseFeat == R(e.dlssReleaseFeat) && r.ngxInit == R(e.ngxInit) && r.ngxEvalExt == R(e.ngxEvalExt) &&
              r.dlssRmPtr == R(e.dlssRmPtr) && r.dlssRmMinHOff == e.dlssRmMinHOff,
          "gpu_dlss subtargets: Upd 0x%X Init 0x%X Opt 0x%X QCrt 0x%X CrtCb 0x%X Rel 0x%X NgxInit 0x%X EvalExt 0x%X Rm 0x%X/+0x%X",
          r.dlssUpdate, r.dlssInit, r.dlssOptSet, r.dlssQueueCrt, r.dlssCrtCb, r.dlssReleaseFeat, r.ngxInit, r.ngxEvalExt,
          r.dlssRmPtr, r.dlssRmMinHOff);
    check(r.evBypassOk && r.evGetFramework == R(e.evGetFramework) && r.evFrameworkPtr == R(e.evFrameworkPtr) &&
              r.evIsInCutscene == R(e.evIsInCutscene) && r.evIsInGPose == R(e.evIsInGPose) &&
              r.v28RenderSlot == R(e.v28RenderSlot) && r.v28ShadowMgrPtr == R(e.v28ShadowMgrPtr) &&
              r.v28RtMgrPtr == R(e.v28RtMgrPtr) && r.v28ShadowCfgPtr == R(e.v28ShadowCfgPtr) &&
              r.v28PerSlotDsvOff == e.v28PerSlotDsvOff,
          "perceptual subtargets: ef 0x%X cs 0x%X gp 0x%X | v28Slot 0x%X sm 0x%X rt 0x%X cfg 0x%X/+0x%X",
          r.evFrameworkPtr, r.evIsInCutscene, r.evIsInGPose,
          r.v28RenderSlot, r.v28ShadowMgrPtr, r.v28RtMgrPtr, r.v28ShadowCfgPtr, r.v28PerSlotDsvOff);
    {
        static const uint8_t kCsmVf6Pro[11] = {0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x5B, 0x18, 0x49, 0x89, 0x73, 0x20};
        static const uint8_t kCsmUpdPro[7]  = {0x40, 0x55, 0x57, 0x48, 0x8D, 0xAC, 0x24};
        const bool vf6Ok = r.csmVf6Rva != 0 && r.csmVf6Rva == R(e.csmVf6) &&
                           memcmp(base + r.csmVf6Rva, kCsmVf6Pro, sizeof(kCsmVf6Pro)) == 0;
        const bool updOk = r.csmUpdateConstRva != 0 && r.csmUpdateConstRva == R(e.csmUpdateConst) &&
                           memcmp(base + r.csmUpdateConstRva, kCsmUpdPro, sizeof(kCsmUpdPro)) == 0;
        check(r.csmOk && vf6Ok && updOk,
              "csm subtargets: ok=%d vf6 0x%X (want 0x%llX) upd 0x%X (want 0x%llX) prologues ok",
              r.csmOk ? 1 : 0, r.csmVf6Rva, (unsigned long long)R(e.csmVf6),
              r.csmUpdateConstRva, (unsigned long long)R(e.csmUpdateConst));
    }
    int qok = 0;
    for (int i = 0; i < aob::kQ32KFields; ++i) qok += r.q32kRef[i] == R(e.q32[i]);
    check(qok == aob::kQ32KFields, "q32k_init constants: %d/%d decoded operands equal the capstone decode", qok, aob::kQ32KFields);
    // what the DLL's installers would use
    check(kHookSST.rva == R(e.t[0]) && kHookICM.rva == R(e.t[1]) && kHookQ40.rva == R(e.t[3]) && kHookQ32C.rva == R(e.t[5]) &&
          kHookOCCL.rva == R(e.t[6]) && kHookPrep.rva == R(e.t[7]) && kHookWrap.rva == R(e.t[8]) && kHookPose.rva == R(e.t[11]) &&
          kHookCmdSort.rva == R(e.t[aob::T_CMDSORT]) && kHookRtMat.rva == R(e.rtLoopMat) && kHookRtAll.rva == R(e.rtLoopAll) &&
          kHookAllocPoolRealloc.rva == R(e.allocPoolRealloc) && kHookAllocPoolFree.rva == R(e.allocPoolFree) &&
          kHookAllocHeapAlloc.rva == R(e.allocHeapAlloc) && kHookAllocHeapRealloc.rva == R(e.allocHeapRealloc) &&
          kHookAllocHeapFree.rva == R(e.allocHeapFree) &&
          kHookNotifLink.rva == R(e.notifLink) && kHookNotifUnlink.rva == R(e.notifUnlink) &&
          kHookWakeAll.rva == R(e.wakeAll) && kHookDynBufMap.rva == R(e.dynBufMap) && kHookDynBufUpload.rva == R(e.dynBufUpload) &&
          kHookVbMap.rva == R(e.vbMap) && kHookIbMap.rva == R(e.ibMap) &&
          kHookUploadDraw.rva == R(e.uploadDraw) && kHookUploadSrb.rva == R(e.uploadSrb) &&
          kHookPoseModel.rva == R(e.poseModel) && kHookCalcBone.rva == R(e.poseCalcBone) &&
          kHookFrustum.rva == R(e.t[aob::T_FRUSTUM]) &&
          kHookFrustumSph.rva == R(e.frustumSphere) && kHookFrustumAabb.rva == R(e.frustumAabb) &&
          kHookFrustumChunk.rva == R(e.frustumChunk) && kHookQsToMat4.rva == R(e.qsToMat4) &&
          kRangeGather.rva == r.gatherSite && r.gather == R(e.gather) && kRangeRtTri.rva == R(e.rtTri) &&
          kRangeRsSite.rva == R(e.t[aob::T_RAYSPHERE]) &&
          kSiteA.rva == R(e.ptLoop[0]) && kSiteC.rva == R(e.ptLoop[1]) && kSiteB.rva == R(e.ptLoop[2]) && kRangeQ32.rva == R(e.t[4]) &&
          kPcbCallRva == R(e.pcbCall) && kPcbLoopRva == R(e.pcbLoop) && kPcbExitRva == R(e.pcbExit),
          "resolve_image(): every HookDef / SiteDef / RangeDef / site rva of the DLL filled from the resolver");
    const uint64_t h1 = fnv();
    check(h0 == h1, "the mapping is unchanged by the scan (image hash %016llX)", h1);
    return true;
}

// ---- fail-safe cases on a private copy of an image (never on the mapping)
static uint8_t* private_copy(const uint8_t* base, uint32_t size)
{
    uint8_t* c = (uint8_t*)VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!c) return nullptr;
    for (uint32_t off = 0; off < size;) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(base + off, &mbi, sizeof(mbi))) break;
        const uint32_t n = (uint32_t)std::min<uint64_t>((uint64_t)mbi.RegionSize - ((const uint8_t*)(base + off) - (const uint8_t*)mbi.BaseAddress), size - off);
        if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) memcpy(c + off, base + off, n);
        off += n;
    }
    return c;
}

static void failsafe(const Expect& e)
{
    printf("\n== fail-safe (private copy of the %s image; the mapping is not written)\n", e.label);
    uint8_t* base = (uint8_t*)LoadLibraryExW(e.path, nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!base) { check(false, "map"); return; }
    const uint32_t size = ((IMAGE_NT_HEADERS64*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew))->OptionalHeader.SizeOfImage;
    uint8_t* c = private_copy(base, size);
    if (!c) { check(false, "copy"); return; }
    auto expect_only = [&](const char* what, std::initializer_list<int> off) {
        aob::Result r;
        aob::resolve(c, &r);
        bool ok = true;
        std::string lost;
        for (int t = 0; t < aob::T_COUNT; ++t) {
            bool shouldFail = false;
            for (int x : off) shouldFail |= x == t;
            if (r.ok[t] == shouldFail) ok = false;
            if (!r.ok[t]) { lost += aob::kTargetName[t]; lost += " ("; lost += r.why[t]; lost += ") "; }
            if (r.ok[t] && r.rva[t] != R(e.t[t])) ok = false;
        }
        check(ok, "%s: %d/%d resolved; disabled: %s", what, r.resolved(), (int)aob::T_COUNT, lost.c_str());
    };
    expect_only("untouched copy", {});
    // 1) Q40 signature broken (one fixed byte in its body) -> q40 only
    const uint32_t q40 = R(e.t[aob::T_Q40]);
    const aob::Pat& pq = aob::g_pats[aob::P_Q40];
    uint32_t at = pq.n / 2; while (at < pq.n && pq.m[at] != 0xFF) ++at;   // a fixed (non-wildcard) byte
    const uint8_t saved = c[q40 + at]; c[q40 + at] ^= 0x5A;
    expect_only("q40 body changed at a fixed byte (0 hits)", {aob::T_Q40});
    c[q40 + at] = saved;
    // 2) second copy of setPoseLocalSpace over unrelated code near the start of .text (private copy) -> pose ambiguous
    aob::Image im; aob::image_open(c, &im);
    const uint32_t poseLen = aob::g_pats[aob::P_POSE].n, pose = R(e.t[aob::T_POSE]);
    const uint32_t gap = im.textRva + 0x1000;
    bool clear = true;
    for (int t = 0; t < aob::T_COUNT; ++t) clear = clear && (R(e.t[t]) > gap + 0x10000 || R(e.t[t]) + 0x1000 < gap);
    if (!clear) check(false, "duplicate site overlaps a target");
    else {
        std::vector<uint8_t> keep(c + gap, c + gap + poseLen);
        memcpy(c + gap, c + pose, poseLen);
        expect_only("pose duplicated at .text+0x1000 (2 hits, ambiguous)", {aob::T_POSE, aob::T_SKINNING});
        memcpy(c + gap, keep.data(), poseLen);
    }
    // 3) SST2 epsilon constant changed -> sst2 and icm (icm needs sst2 to reject its twin)
    aob::Result r0; aob::resolve(c, &r0);
    const uint32_t eps = r0.sstConst[1];
    uint32_t keepEps; memcpy(&keepEps, c + eps, 4);
    const uint32_t bad = keepEps ^ 1; memcpy(c + eps, &bad, 4);
    expect_only("SST2 epsilon bits changed", {aob::T_SST2, aob::T_ICM});
    memcpy(c + eps, &keepEps, 4);
    // 4) ICM's call to SST2 re-pointed -> icm only (both twins fail the call check)
    const uint32_t icm = R(e.t[aob::T_ICM]), kIcmCallOff = 0xDEu;
    int32_t rel; memcpy(&rel, c + icm + kIcmCallOff + 1, 4);
    const int32_t rel2 = rel + 16; memcpy(c + icm + kIcmCallOff + 1, &rel2, 4);
    expect_only("ICM's +0xDE call no longer reaches SST2", {aob::T_ICM});
    memcpy(c + icm + kIcmCallOff + 1, &rel, 4);
    // 5) one posttick loop reads another list -> posttick and pt_skip (pt_skip needs posttick)
    const uint32_t lb = R(e.ptLoop[2]);
    int32_t d; memcpy(&d, c + lb + 3, 4); const int32_t d2 = d + 8; memcpy(c + lb + 3, &d2, 4);
    expect_only("posttick loop B reads a different head", {aob::T_POSTTICK, aob::T_PTSKIP});
    memcpy(c + lb + 3, &d, 4);
    // 6) the raysphere call re-pointed to a sibling -> raysphere only
    const uint32_t site = R(e.t[aob::T_RAYSPHERE]);
    memcpy(&rel, c + site + 1, 4); const int32_t rel3 = rel + 0x40; memcpy(c + site + 1, &rel3, 4);
    expect_only("raysphere call site no longer calls IntersectRaySphere", {aob::T_RAYSPHERE});
    memcpy(c + site + 1, &rel, 4);
    // 7) GatherCommands's first sort call re-pointed -> cmd_sort only
    const uint32_t gCall = R(e.gather) + 0x147u + 1;
    memcpy(&rel, c + gCall, 4); const int32_t rel4 = rel + 16; memcpy(c + gCall, &rel4, 4);
    expect_only("GatherCommands' first sort call re-pointed", {aob::T_CMDSORT});
    memcpy(c + gCall, &rel, 4);
    // 8) RT_TRI 0.001f constant bits changed -> raytri only (ICM stays OK)
    const uint32_t rtConst = aob::rip_target(im, R(e.rtTri) + 0xFE, 3, 7);
    uint32_t keepRt; memcpy(&keepRt, c + rtConst, 4);
    const uint32_t badRt = keepRt ^ 1; memcpy(c + rtConst, &badRt, 4);
    expect_only("RT_TRI 0.001f constant bits changed", {aob::T_RAYTRI});
    memcpy(c + rtConst, &keepRt, 4);
    // 9) rtLoopMat's +0xDE call re-pointed -> raytri only (ICM stays OK)
    const uint32_t rtMatCall = R(e.rtLoopMat) + 0xDEu + 1;
    memcpy(&rel, c + rtMatCall, 4); const int32_t rel5 = rel + 16; memcpy(c + rtMatCall, &rel5, 4);
    expect_only("rtLoopMat +0xDE call no longer reaches RT_TRI", {aob::T_RAYTRI});
    memcpy(c + rtMatCall, &rel, 4);
    // 10) ALLOC_HEAP_FREE fixed byte changed -> alloc_lock only
    const uint32_t ahf = R(e.allocHeapFree);
    const aob::Pat& pah = aob::g_pats[aob::P_ALLOC_HEAP_FREE];
    at = pah.n / 2; while (at < pah.n && pah.m[at] != 0xFF) ++at;
    const uint8_t savedAhf = c[ahf + at]; c[ahf + at] ^= 0x5A;
    expect_only("ALLOC_HEAP_FREE fixed byte changed (0 hits)", {aob::T_ALLOC});
    c[ahf + at] = savedAhf;
    // 11) NOTIF_LINK CS disp32 changed -> posttick_skip_idle only (CS cross-check fails)
    const uint32_t nlCs = R(e.notifLink) + 12;
    int32_t nlDisp; memcpy(&nlDisp, c + nlCs, 4);
    const int32_t nlDisp2 = nlDisp + 8; memcpy(c + nlCs, &nlDisp2, 4);
    expect_only("NOTIF_LINK CS disp32 mismatch vs NOTIF_UNLINK", {aob::T_PTSKIP});
    memcpy(c + nlCs, &nlDisp, 4);
    // 12) INNER_RUN +0x90 loop instruction mutated -> worker_chain_wake only
    const uint32_t irLoop = R(e.innerLoop);
    const uint8_t savedIr = c[irLoop]; c[irLoop] ^= 0x5A;
    expect_only("INNER_RUN +0x90 fixed byte changed (0 hits)", {aob::T_CHAINWAKE});
    c[irLoop] = savedIr;
    // 13) DYNBUF_UPLOAD staging offset mismatch vs DYNBUF_MAP -> staging_pool only
    const uint32_t upSt = R(e.dynBufUpload) + 0x0F;
    uint32_t savedUpSt; memcpy(&savedUpSt, c + upSt, 4);
    const uint32_t badUpSt = savedUpSt + 8; memcpy(c + upSt, &badUpSt, 4);
    expect_only("DYNBUF_UPLOAD staging offset mismatch vs DYNBUF_MAP", {aob::T_STAGING});
    memcpy(c + upSt, &savedUpSt, 4);
    // 14) UPLOAD_SRB AllocatorManager disp32 mismatch -> staging_pool only
    const uint32_t srMgr = R(e.uploadSrb) + 0x7F;
    int32_t savedSrMgr; memcpy(&savedSrMgr, c + srMgr, 4);
    const int32_t badSrMgr = savedSrMgr + 8; memcpy(c + srMgr, &badSrMgr, 4);
    expect_only("UPLOAD_SRB AllocatorManager disp32 mismatch", {aob::T_STAGING});
    memcpy(c + srMgr, &savedSrMgr, 4);
    // 15) FRUSTUM_B fixed byte mutated -> frustum only
    const aob::Pat& pfr = aob::g_pats[aob::P_FRUSTUM_B];
    uint32_t atFr = pfr.n / 2; while (atFr < pfr.n && pfr.m[atFr] != 0xFF) ++atFr;
    const uint32_t frAt = R(e.t[aob::T_FRUSTUM]) + atFr;
    const uint8_t savedFr = c[frAt]; c[frAt] ^= 0x5A;
    expect_only("FRUSTUM_B fixed byte changed (0 hits)", {aob::T_FRUSTUM});
    c[frAt] = savedFr;
    // 16) POSE_CALCBONE 0.5f constant mutated -> pose only
    aob::Image copyIm{}; aob::image_open(c, &copyIm);
    const uint32_t cbConst = aob::rip_target(copyIm, R(e.poseCalcBone) + 0x11F, 3, 7);
    const uint8_t savedCbC = c[cbConst]; c[cbConst] ^= 1;
    expect_only("POSE_CALCBONE 0.5f constant changed", {aob::T_POSE, aob::T_SKINNING});
    c[cbConst] = savedCbC;
    // 17) FRUSTUM_AABB abs-mask constant mutated -> frustum only
    const uint32_t abConst = aob::rip_target(copyIm, R(e.frustumAabb) + 0xB6, 3, 7);
    const uint8_t savedAbC = c[abConst]; c[abConst] ^= 1;
    expect_only("FRUSTUM_AABB abs-mask constant changed", {aob::T_FRUSTUM});
    c[abConst] = savedAbC;
    // 18) FRUSTUM_CHUNK abs-mask constant mutated -> frustum only
    const uint32_t chConst = aob::rip_target(copyIm, R(e.frustumChunk) + 0x95, 4, 8);
    const uint8_t savedChC = c[chConst]; c[chConst] ^= 1;
    expect_only("FRUSTUM_CHUNK abs-mask constant changed", {aob::T_FRUSTUM});
    c[chConst] = savedChC;
    // 19) CULL_TRIM fixed byte mutated -> cull_opt only
    const uint32_t ctAt = R(e.cullTrim) + 4;
    const uint8_t savedCt = c[ctAt]; c[ctAt] ^= 0x5A;
    expect_only("CULL_TRIM fixed byte changed (0 hits)", {aob::T_CULLOPT});
    c[ctAt] = savedCt;
    // 20) SKIN_LOOP call rel32 to CalcBone changed -> skinning only
    const uint32_t skCall = R(e.skinLoopHead) + 0x47;
    int32_t skRel; memcpy(&skRel, c + skCall, 4);
    const int32_t skRelBad = skRel + 16; memcpy(c + skCall, &skRelBad, 4);
    expect_only("SKIN_LOOP call rel32 no longer reaches CalcBone", {aob::T_SKINNING});
    memcpy(c + skCall, &skRel, 4);
    // 21) DLSS_UPDATE fixed byte changed -> gpu_dlss only
    const uint32_t dlAt = R(e.dlssUpdate) + 4;
    const uint8_t savedDl = c[dlAt]; c[dlAt] ^= 0x5A;
    expect_only("DLSS_UPDATE fixed byte changed (0 hits)", {aob::T_GPU_DLSS});
    c[dlAt] = savedDl;
    // 22) SHADOW_V28_DISP fixed byte changed -> gpu_v28 only
    const uint32_t v28At = R(e.t[aob::T_GPU_V28]) + 4;
    const uint8_t savedV28 = c[v28At]; c[v28At] ^= 0x5A;
    expect_only("SHADOW_V28_DISP fixed byte changed (0 hits)", {aob::T_GPU_V28});
    c[v28At] = savedV28;
    // 23) SHADOW_CS_GPOSE fixed byte changed -> disables gpu_v28 (auto-bypass required)
    const uint32_t csGpSite = aob::g_pats[aob::P_SHADOW_CS_GPOSE].hits[0];
    const uint32_t csGpAt = csGpSite + 6; // fixed byte inside 33 D2 48 8B C8
    const uint8_t savedCsGp = c[csGpAt]; c[csGpAt] ^= 0x5A;
    expect_only("SHADOW_CS_GPOSE fixed byte changed (0 hits)", {aob::T_GPU_V28});
    c[csGpAt] = savedCsGp;
    // 24) CSM vf6 prologue mutated -> csmOk=false while T_COUNT stays intact
    {
        const uint32_t vf6At = R(e.csmVf6) + 2;
        const uint8_t savedVf6 = c[vf6At]; c[vf6At] ^= 0x5A;
        aob::Result rc; aob::resolve(c, &rc);
        check(!rc.csmOk && rc.resolved() == aob::T_COUNT,
              "CSM vf6 prologue mutated: csmOk=false while %d/%d T_COUNT intact (%s)",
              rc.resolved(), (int)aob::T_COUNT, rc.csmWhy);
        c[vf6At] = savedVf6;
    }
    // 25) CSM UpdateConstants prologue mutated -> csmOk=false while T_COUNT stays intact
    {
        const uint32_t updAt = R(e.csmUpdateConst) + 3;
        const uint8_t savedUpd = c[updAt]; c[updAt] ^= 0x5A;
        aob::Result rc; aob::resolve(c, &rc);
        check(!rc.csmOk && rc.resolved() == aob::T_COUNT,
              "CSM UpdateConstants prologue mutated: csmOk=false while %d/%d T_COUNT intact (%s)",
              rc.resolved(), (int)aob::T_COUNT, rc.csmWhy);
        c[updAt] = savedUpd;
    }
    expect_only("copy restored", {});
    VirtualFree(c, 0, MEM_RELEASE);
}

// ---- bit-exact equivalence: the VERIFY / perf self-tests on both mappings
static int run_child(const std::wstring& exe, const wchar_t* arg, std::string* last)
{
    wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH);
    *wcsrchr(self, L'\\') = 0;
    std::wstring path = std::wstring(self) + L"\\" + exe;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) { *last = "(missing)"; return -1; }
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    std::wstring logPath = std::wstring(tmp) + L"swiftcast_aob_child.txt";
    SECURITY_ATTRIBUTES sa = {sizeof(sa), nullptr, TRUE};
    HANDLE out = CreateFileW(logPath.c_str(), GENERIC_WRITE | GENERIC_READ, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    STARTUPINFOW si = {}; si.cb = sizeof(si); si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = out; si.hStdError = out;
    PROCESS_INFORMATION pi = {};
    std::wstring cmd = L"\"" + path + L"\" " + arg;
    std::vector<wchar_t> cl(cmd.begin(), cmd.end()); cl.push_back(0);
    if (!CreateProcessW(nullptr, cl.data(), nullptr, nullptr, TRUE, 0, nullptr, self, &si, &pi)) { CloseHandle(out); *last = "(spawn failed)"; return -1; }
    WaitForSingleObject(pi.hProcess, 30 * 60 * 1000);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    CloseHandle(out);
    // last non-empty line
    HANDLE in = CreateFileW(logPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    std::string all;
    if (in != INVALID_HANDLE_VALUE) {
        char buf[65536]; DWORD rd;
        while (ReadFile(in, buf, sizeof(buf), &rd, nullptr) && rd) all.append(buf, rd);
        CloseHandle(in);
    }
    DeleteFileW(logPath.c_str());
    while (!all.empty() && (all.back() == '\n' || all.back() == '\r')) all.pop_back();
    const size_t p = all.find_last_of('\n');
    *last = p == std::string::npos ? all : all.substr(p + 1);
    if (!last->empty() && last->back() == '\r') last->pop_back();
    return (int)code;
}

int wmain(int argc, wchar_t** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    bool equiv = true;
    for (int i = 1; i < argc; ++i) if (_wcsicmp(argv[i], L"--no-equiv") == 0) equiv = false;
    printf("aob self-test: source_hash %s, %d signatures (tools/gen_sigs.py -> src/sigs/*.h)\n", SOURCE_HASH, (int)aob::P_COUNT);
    Row rb = {}, rr = {};
    run_exe(kBench, &rb);
    run_exe(kRetail, &rr);
    printf("\n== bench vs retail (VA)\n  %-9s %-36s %-14s %-14s\n", "target", "function", "bench", "retail");
    for (int t = 0; t < aob::T_COUNT; ++t)
        printf("  %-9s %-36s %s0x%llX  %s0x%llX\n", aob::kTargetName[t], aob::kTargetDesc[t], rb.ok[t] ? "OK " : "-- ", 0x140000000ull + rb.rva[t],
               rr.ok[t] ? "OK " : "-- ", 0x140000000ull + rr.rva[t]);
    int nb = 0, nr = 0; for (int t = 0; t < aob::T_COUNT; ++t) { nb += rb.ok[t]; nr += rr.ok[t]; }
    printf("  resolved: bench %d/%d (%.1f ms), retail %d/%d (%.1f ms)\n", nb, (int)aob::T_COUNT, rb.ms, nr, (int)aob::T_COUNT, rr.ms);
    failsafe(kRetail);
    if (equiv) {
        printf("\n== bit-exact equivalence on both mappings (detour / patched entry vs the original code of the same mapping; default MXCSR + FTZ|DAZ)\n");
        static const wchar_t* const kTests[] = {L"hook_selftest.exe", L"icm_hook_selftest.exe", L"final_selftest_perf.exe", L"final_selftest_verify.exe",
                                                L"o4_selftest_perf.exe", L"o4_selftest_verify.exe", L"v04_selftest_perf.exe", L"v04_selftest_verify.exe",
                                                L"v05_selftest_perf.exe", L"v05_selftest_verify.exe", L"v08_selftest_perf.exe", L"v08_selftest_verify.exe",
                                                L"gpu_opt_selftest_perf.exe", L"gpu_opt_selftest_verify.exe",
                                                L"perceptual_selftest.exe"};
        static const wchar_t* const kWhich[] = {L"bench", L"retail"};
        for (const wchar_t* w : kWhich)
            for (const wchar_t* t : kTests) {
                std::string last;
                const int code = run_child(t, w, &last);
                check(code == 0, "%-6ls %-26ls exit %d: %s", w, t, code, last.c_str());
            }
    }
    printf("\naob self-test: %s (%d failed checks)\n", g_fail ? "FAIL" : "PASS", g_fail);
    return g_fail ? 1 : 0;
}
