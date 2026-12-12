// test_common.h - shared by the offline self-tests that include swiftcast.cpp: which exe to map, resolver, statics.
// The exe is mapped with LoadLibraryExW(DONT_RESOLVE_DLL_REFERENCES): the loader opens the file for reading and maps
// it as an image section. Hooks / primed statics written by a test land in copy-on-write pages of this process only;
// the file is never opened for writing.
#pragma once

#include "test_common_min.h"

// argv[1]: "bench" (default) | "retail" | a path
static const wchar_t* test_exe_path(int argc, wchar_t** argv)
{
    if (argc > 1 && argv[1][0]) {
        if (_wcsicmp(argv[1], L"bench") == 0) return kBenchExe;
        if (_wcsicmp(argv[1], L"retail") == 0) return kRetailExe;
        return argv[1];
    }
    return kBenchExe;
}

// TLS offset of the occl kernel's thread-safe-static epoch: the imm32 of "mov ecx, imm32" at SoftwareOcclusionInner+0x32
static uint32_t test_occl_tls_off(const uint8_t* base)
{
    const uint8_t* p = base + g_res.rva[aob::T_OCCL] + 0x32;
    if (p[0] != 0xB9) return 0;
    uint32_t v; memcpy(&v, p + 1, 4);
    return v;
}

// Maps the exe, resolves all 12 targets (fails the test otherwise) and, with prime, sets what the originals read
// from never-initialised data in a DONT_RESOLVE mapping:
//   * SoftwareOcclusionInner's thread-safe static {1,1,0,0} (movaps operand at +0x59) + TLS epoch = INT_MAX
//   * the 'up' vector {0,1,0} of IntersectSweptSphereTriangle's callee (call at +0x26D, movups operand at callee+0xB6)
static uint8_t* test_map_and_resolve(const wchar_t* path, bool prime, char* tlsPad, size_t tlsPadSize)
{
    uint8_t* base = (uint8_t*)LoadLibraryExW(path, nullptr, DONT_RESOLVE_DLL_REFERENCES);
    if (!base) { printf("cannot map %ls (error %lu)\n", path, GetLastError()); return nullptr; }
    const int n = resolve_image(base);
    printf("exe  %ls\n     %s build, TimeDateStamp 0x%08X, SizeOfImage 0x%X: AOB %d/%d targets resolved (one-pass scan %.1f ms)\n", path,
           exe_kind(g_res.im.timeDateStamp, g_res.im.sizeOfImage), g_res.im.timeDateStamp, g_res.im.sizeOfImage, n, (int)aob::T_COUNT, g_res.scanMs);
    if (n != aob::T_COUNT) {
        for (int t = 0; t < aob::T_COUNT; ++t) if (!g_res.ok[t]) printf("     %-9s %s\n", aob::kTargetName[t], g_res.why[t]);
        return nullptr;
    }
    if (!prime) return base;
    const uint32_t occl = g_res.rva[aob::T_OCCL];
    const uint32_t stat = (base[occl + 0x59] == 0x0F && base[occl + 0x5A] == 0x28 && base[occl + 0x5B] == 0x3D) ? aob::rip_target(g_res.im, occl + 0x59, 3, 7) : 0;
    const uint32_t callee = aob::rel32_target(g_res.im, g_res.rva[aob::T_SST2] + 0x26D);
    const uint32_t up = (callee && base[callee + 0xB6] == 0x0F && base[callee + 0xB7] == 0x10 && base[callee + 0xB8] == 0x05)
                            ? aob::rip_target(g_res.im, callee + 0xB6, 3, 7) : 0;
    const uint32_t tlsOff = test_occl_tls_off(base);
    if (!stat || !aob::data_ok(g_res.im, stat, 16, true) || !up || !aob::data_ok(g_res.im, up, 12, true) || !tlsOff) {
        printf("     cannot locate the occl static (0x%X) / SST 'up' vector (0x%X) / TLS epoch offset (0x%X)\n", stat, up, tlsOff);
        return nullptr;
    }
    uint8_t* block = ((uint8_t**)__readgsqword(0x58))[0];
    if (block + tlsOff < (uint8_t*)tlsPad || block + tlsOff + 4 > (uint8_t*)tlsPad + tlsPadSize) { printf("     TLS pad does not cover +0x%X\n", tlsOff); return nullptr; }
    *(int*)(block + tlsOff) = INT_MAX;
    const float occlStatic[4] = {1, 1, 0, 0}; memcpy(base + stat, occlStatic, 16);
    const float upv[3] = {0, 1, 0}; memcpy(base + up, upv, 12);
    printf("     primed: occl static +0x%X, SST 'up' +0x%X (callee +0x%X), TLS epoch +0x%X\n", stat, up, callee, tlsOff);
    return base;
}
