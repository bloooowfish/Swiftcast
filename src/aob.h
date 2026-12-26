// aob.h - masked AOB scanner + RIP-relative decoder + structural resolver for the Swiftcast targets.
// Works on any mapping of ffxiv_dx11.exe laid out as an image (the running process, or LoadLibraryEx with
// DONT_RESOLVE_DLL_REFERENCES in the offline tests). Reads only; never writes to the image.
//
// No address of any build is written here. Every target is found by an IDA-style masked signature (src/sigs/*.h,
// validated by tools/gen_sigs.py) in .text and then checked structurally:
//   SST2        1 hit; X/Z constants decoded from its own movss operands and compared bit for bit
//   ICM         2 hits (twin function, see RAYTRI): the hit calling SST2 in its pdata extent; thunk + 4 callbacks by
//               their own signatures within 8 KB after ICM; callbacks 2 & 3 share a material-check callee
//   POSTTICK    loops A/C/B 1 hit each, in one function, in order; the notifier head decoded from each loop's
//               "mov rbx,[rip+disp32]" and identical in all three
//   Q40, OCCL   1 hit; the constants the shipped kernels embed are compared bit for bit
//   Q32K        1 hit; the 21 constants q32_batch reads are decoded from its own operands
//   Q32C        hit(s) calling Q32K inside its pdata extent: exactly one
//   PREP        1 hit (PrepareOcclusion entry)
//   PCB_WRAP    3 hits (siblings): the one calling a function matching PCB_HEAD with one PCB_DEC in its first 0x250 bytes;
//               65535.0f located dynamically in IntersectImpl
//   PCB_DEC     derived from PCB_WRAP; loop exit decoded dynamically from its jae rel32 target
//   RAYSPHERE   RS_CALLER 1 hit directly at call site (+0xCE); parent derived via pdata; target verified against RS_FN
//   POSE        1 hit
//   CMD_SORT    GATHER 1 hit directly at its two-sort-call window (+0x147); parent via pdata; both calls reach CMD_SORT
//   RAYTRI      RT_TRI (IntersectRayTriangleWithNormal) 1 hit, 0.001f compared bit for bit; loop 1 = ICM hit calling
//               RT_TRI (not SST2); loop 2 = RT_LOOP hit calling RT_TRI inside its pdata extent
// A target whose checks fail is reported with the reason and left unresolved; nothing else depends on guesses.
#pragma once
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include "aob_sigs.h"

namespace aob {

#define SWIFTCAST_TARGETS(X) \
    X(T_SST2,      "sst2",       "IntersectSweptSphereTriangle") \
    X(T_ICM,       "icm",        "IntersectCheckMaterial") \
    X(T_POSTTICK,  "posttick",   "DeviceDX11.PostTick loops A/C/B") \
    X(T_Q40,       "q40",        "unpackQuaternion40") \
    X(T_Q32K,      "q32k",       "unpackQuaternion32 (kernel)") \
    X(T_Q32C,      "q32c",       "q32 B-spline caller") \
    X(T_OCCL,      "occl",       "SoftwareOcclusionInner") \
    X(T_PREP,      "prep",       "PrepareOcclusion") \
    X(T_PCBWRAP,   "pcbwrap",    "MeshPCB intersect wrapper") \
    X(T_PCBDEC,    "pcbdec",     "IntersectImpl leaf decode") \
    X(T_RAYSPHERE, "raysphere",  "ColliderMesh.Raycast -> IntersectRaySphere") \
    X(T_POSE,      "pose",       "hkaPose::setLocal / setModel / calcBoneModel") \
    X(T_CMDSORT,   "cmd_sort",   "GatherCommands -> command merge sort") \
    X(T_RAYTRI,    "raytri",     "ray vs leaf triangle loops (2)") \
    X(T_ALLOC,     "alloc_lock", "AllocatorPool/Heap lock scope") \
    X(T_PTSKIP,    "pt_skip",    "Notifier Link/Unlink active list") \
    X(T_CHAINWAKE, "chainwake",  "JobPool chain worker wakeup") \
    X(T_STAGING,   "staging",    "Staging block reuse/pool (Dyn/VB/IB/Upload)") \
    X(T_FRUSTUM,   "frustum",    "Culling::Frustum (Batch/Sphere/AABB/Chunk)") \
    X(T_CULLOPT,   "cull_opt",   "Culling vis trim-clear + bucket bitscan") \
    X(T_SKINNING,  "skinning",   "Skinning matrix loop + get4x4ColumnMajor") \
    X(T_GPU_EXEC,  "gpu_exec",   "ExecuteCommands copy dedup & shadow cache") \
    X(T_GPU_QUERY, "gpu_query",  "QueryRingPoll GetData DONOTFLUSH") \
    X(T_GPU_BATCH, "gpu_batch",  "CommandSetRenderTarget + CS UAV batch") \
    X(T_GPU_DLSS,  "gpu_dlss",   "NVIDIA NGX DLSS bridge & RCAS") \
    X(T_BONESPIN,  "bonespin",   "BoneSimulatorTask TTAS spinlock") \
    X(T_GPU_V28,   "gpu_v28",    "VIEW_28 local-light shadow throttle")

#define SWIFTCAST_TARGET_ENUM(e, n, d) e,
enum Target { SWIFTCAST_TARGETS(SWIFTCAST_TARGET_ENUM) T_COUNT };
#undef SWIFTCAST_TARGET_ENUM
#define SWIFTCAST_TARGET_NAME(e, n, d) n,
static const char* const kTargetName[T_COUNT] = { SWIFTCAST_TARGETS(SWIFTCAST_TARGET_NAME) };
#undef SWIFTCAST_TARGET_NAME
#define SWIFTCAST_TARGET_DESC(e, n, d) d,
static const char* const kTargetDesc[T_COUNT] = { SWIFTCAST_TARGETS(SWIFTCAST_TARGET_DESC) };
#undef SWIFTCAST_TARGET_DESC

// q32_batch constants: Q32K instruction offset, disp32 offset, instruction length (field order of kern::Q32K)
struct RipRef { uint16_t at; uint8_t disp, end; };
static const int kQ32KFields = 21;
static const char* const kQ32KFieldName[kQ32KFields] = {"c1023", "c511", "i1", "one", "big", "halfpi", "sgn", "fourpi", "k_a40", "dp1", "dp2",
                                                       "dp3", "c0", "c1", "c2", "s0", "s1", "s2", "half", "sel", "tbl"};
static const RipRef kQ32KRef[kQ32KFields] = {
    {0x010, 4, 8},   // movss  xmm0, [c1023]
    {0x0D0, 4, 8},   // movss  xmm0, [c511]
    {0x04D, 5, 9},   // movdqa xmm10, [i1]
    {0x072, 4, 8},   // movaps xmm12, [one]
    {0x0A0, 3, 7},   // movaps xmm2, [big]
    {0x101, 4, 8},   // mulps  xmm11, [halfpi]
    {0x12C, 3, 7},   // movaps xmm3, [sgn]
    {0x170, 3, 7},   // mulps  xmm0, [fourpi]
    {0x177, 3, 7},   // movaps xmm4, [k_a40]
    {0x1AA, 3, 7},   // mulps  xmm5, [dp1]
    {0x1B4, 3, 7},   // mulps  xmm0, [dp2]
    {0x1C0, 3, 7},   // mulps  xmm1, [dp3]
    {0x1F3, 3, 7},   // mulps  xmm3, [c0]
    {0x20B, 3, 7},   // addps  xmm3, [c1]
    {0x21F, 3, 7},   // addps  xmm3, [c2]
    {0x1FD, 3, 7},   // mulps  xmm2, [s0]
    {0x212, 3, 7},   // addps  xmm2, [s1]
    {0x226, 3, 7},   // addps  xmm2, [s2]
    {0x204, 3, 7},   // mulps  xmm0, [half]
    {0x26B, 3, 7},   // movaps xmm3, [sel]
    {0x2D7, 3, 7},   // lea    rcx, [tbl]
};
// second uses of three of them (must decode to the same address)
static const RipRef kQ32KDup[3][2] = {{{0x101, 4, 8}, {0x158, 3, 7}}, {{0x12C, 3, 7}, {0x17E, 4, 8}}, {{0x26B, 3, 7}, {0x27D, 4, 8}}};

// structural offsets inside localized windows / short patch sites
static const uint32_t kPcbDecWindow = 0x250;       // PCB_DEC must lie within IntersectImpl + [0, 0x250)
static const uint32_t kPcbDecLoopOff = 0x15, kPcbDecJaeOff = 0x1E;
static const uint32_t kPrepMatrixOff = 0x1F4, kPrepMatrixLen = 0x80;   // PREP: the 9 x float4 stores (informational)
static const uint32_t kGatherLocalSortOff[2] = {0, 0x15};              // GATHER local window: the two calls of the command merge sort
static const uint32_t kNotifCsOff = 0x09;          // NOTIF_LINK / NOTIF_UNLINK: lea rcx, [rip+disp32] (stru_142A26FB0)
static const uint32_t kNotifLinkHeadOff = 0x16, kNotifUnlinkHeadOff = 0x30;   // mov rax/rcx, [rip+disp32] (qword_142A26F98)
static const uint32_t kBufMapBodyOff = 0x14;       // offset of BUF_MAP inside DynBuf.Map / VB.Map
static const uint32_t kIcmNeighbourhood = 0x2000;  // thunk / callbacks lie within ICM + (0, 8 KB)

// ------------------------------------------------------------------------------------------------
// image helpers
// ------------------------------------------------------------------------------------------------
struct Image {
    const uint8_t* base = nullptr;
    uint32_t sizeOfImage = 0, timeDateStamp = 0;
    uint32_t textRva = 0, textSize = 0;
    const IMAGE_SECTION_HEADER* sec = nullptr;
    int nsec = 0;
    const RUNTIME_FUNCTION* pdata = nullptr;
    uint32_t npdata = 0;
};

static inline bool image_open(const uint8_t* base, Image* im)
{
    *im = Image();
    if (!base) return false;
    auto dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    if (dos->e_lfanew < (LONG)sizeof(IMAGE_DOS_HEADER) || dos->e_lfanew >= 0x100000) return false;
    auto nt = (const IMAGE_NT_HEADERS64*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
    im->base = base;
    im->sizeOfImage = nt->OptionalHeader.SizeOfImage;
    if ((uint64_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > im->sizeOfImage) return false;
    im->timeDateStamp = nt->FileHeader.TimeDateStamp;
    im->sec = IMAGE_FIRST_SECTION(nt);
    im->nsec = nt->FileHeader.NumberOfSections;
    if (im->nsec < 0 || (uintptr_t)im->sec < (uintptr_t)base ||
        (uint64_t)((uintptr_t)im->sec - (uintptr_t)base) + (uint64_t)im->nsec * sizeof(IMAGE_SECTION_HEADER) > im->sizeOfImage)
        return false;
    for (int i = 0; i < im->nsec; ++i)
        if (memcmp(im->sec[i].Name, ".text\0\0", 8) == 0) { im->textRva = im->sec[i].VirtualAddress; im->textSize = im->sec[i].Misc.VirtualSize; }
    const IMAGE_DATA_DIRECTORY& ex = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
    if (ex.VirtualAddress && ex.Size && (uint64_t)ex.VirtualAddress + ex.Size <= im->sizeOfImage) {
        im->pdata = (const RUNTIME_FUNCTION*)(base + ex.VirtualAddress);
        im->npdata = ex.Size / sizeof(RUNTIME_FUNCTION);
    }
    return im->textRva && im->textSize && (uint64_t)im->textRva + im->textSize <= im->sizeOfImage;
}

static inline const IMAGE_SECTION_HEADER* section_of(const Image& im, uint32_t rva)
{
    for (int i = 0; i < im.nsec; ++i) {
        const uint32_t va = im.sec[i].VirtualAddress, vs = im.sec[i].Misc.VirtualSize;
        if (rva >= va && rva < va + vs) return &im.sec[i];
    }
    return nullptr;
}
// a data operand: inside the image, in an initialised, readable, non-executable section, n bytes fit
static inline bool data_ok(const Image& im, uint32_t rva, uint32_t n, bool writable)
{
    const IMAGE_SECTION_HEADER* s = section_of(im, rva);
    if (!s || (s->Characteristics & IMAGE_SCN_MEM_EXECUTE) || !(s->Characteristics & IMAGE_SCN_MEM_READ)) return false;
    if (writable && !(s->Characteristics & IMAGE_SCN_MEM_WRITE)) return false;
    return (uint64_t)rva + n <= (uint64_t)s->VirtualAddress + s->Misc.VirtualSize;
}
static inline bool in_text(const Image& im, uint32_t rva) { return rva >= im.textRva && rva < im.textRva + im.textSize; }

static inline int32_t rd32(const uint8_t* p) { int32_t v; memcpy(&v, p, 4); return v; }
// RIP-relative operand of the instruction at rva: target rva (or 0 if it leaves .text or image)
static inline uint32_t rip_target(const Image& im, uint32_t insn, uint32_t dispOff, uint32_t end)
{
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if (insn < im.textRva || (uint64_t)insn + dispOff + 4 > textEnd || (uint64_t)insn + end > textEnd) return 0;
    const int64_t t = (int64_t)insn + end + rd32(im.base + insn + dispOff);
    return (t > 0 && t < (int64_t)im.sizeOfImage) ? (uint32_t)t : 0;
}
// E8/E9 rel32 at rva: target rva (0 if not a rel32 call/jmp or outside .text)
static inline uint32_t rel32_target(const Image& im, uint32_t insn)
{
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if (insn < im.textRva || (uint64_t)insn + 5 > textEnd) return 0;
    const uint8_t op = im.base[insn];
    if (op != 0xE8 && op != 0xE9) return 0;
    const int64_t t = (int64_t)insn + 5 + rd32(im.base + insn + 1);
    return (t > 0 && in_text(im, (uint32_t)t)) ? (uint32_t)t : 0;
}

// primary function (pdata entry, following UNW_FLAG_CHAININFO) containing rva; 0 if none (leaf functions)
static inline uint32_t pdata_primary(const Image& im, uint32_t rva)
{
    if (!im.pdata) return 0;
    for (int depth = 0; depth < 16; ++depth) {
        uint32_t lo = 0, hi = im.npdata;
        while (lo < hi) { const uint32_t mid = (lo + hi) / 2; if (im.pdata[mid].BeginAddress <= rva) lo = mid + 1; else hi = mid; }
        if (lo == 0) return 0;
        const RUNTIME_FUNCTION& f = im.pdata[lo - 1];
        if (rva >= f.EndAddress) return 0;
        if ((uint64_t)f.UnwindData + 4 > im.sizeOfImage) return 0;
        const uint8_t* ui = im.base + f.UnwindData;
        if (!((ui[0] >> 3) & UNW_FLAG_CHAININFO)) return f.BeginAddress;
        const uint32_t codes = (ui[2] + 1u) & ~1u;
        if ((uint64_t)f.UnwindData + 4 + 2ull * codes + sizeof(RUNTIME_FUNCTION) > im.sizeOfImage) return 0;
        RUNTIME_FUNCTION parent; memcpy(&parent, ui + 4 + 2 * codes, sizeof(parent));
        rva = parent.BeginAddress;
    }
    return 0;
}

// full extent of a primary function in .pdata (follows chained regions within maxSpan; leaf fallback = 0x200 B)
static inline void pdata_extent(const Image& im, uint32_t fn, uint32_t* outLo, uint32_t* outHi, uint32_t maxSpan = 0x2000)
{
    const uint32_t textEnd = im.textRva + im.textSize;
    uint32_t fLo = fn, fHi = fn + 0x200 < textEnd ? fn + 0x200 : textEnd;
    if (im.pdata && im.npdata) {
        uint32_t lo = 0, hi = im.npdata;
        while (lo < hi) { const uint32_t mid = (lo + hi) / 2; if (im.pdata[mid].BeginAddress <= fn) lo = mid + 1; else hi = mid; }
        if (lo > 0 && fn < im.pdata[lo - 1].EndAddress) {
            fLo = im.pdata[lo - 1].BeginAddress;
            fHi = im.pdata[lo - 1].EndAddress;
            for (uint32_t i = lo; i < im.npdata && im.pdata[i].BeginAddress < fn + maxSpan; ++i) {
                if (pdata_primary(im, im.pdata[i].BeginAddress) == fn && im.pdata[i].EndAddress > fHi)
                    fHi = im.pdata[i].EndAddress;
            }
            if (fLo < im.textRva) fLo = im.textRva;
            if (fHi > textEnd) fHi = textEnd;
            if (fLo > fHi) fLo = fHi;
        }
    }
    *outLo = fLo; *outHi = fHi;
}
static inline bool fn_calls(const Image& im, uint32_t fn, uint32_t target)
{
    uint32_t lo, hi; pdata_extent(im, fn, &lo, &hi);
    for (uint32_t a = lo; a + 5 <= hi; ++a)
        if (im.base[a] == 0xE8 && rel32_target(im, a) == target) return true;
    return false;
}
static inline uint32_t fn_find_bytes(const Image& im, uint32_t fn, const void* needle, uint32_t len, uint32_t* outCount = nullptr)
{
    uint32_t lo, hi; pdata_extent(im, fn, &lo, &hi);
    uint32_t first = 0, cnt = 0;
    for (uint32_t a = lo; a + len <= hi; ++a) {
        if (memcmp(im.base + a, needle, len) == 0) { if (!cnt) first = a; ++cnt; }
    }
    if (outCount) *outCount = cnt;
    return first;
}
static inline uint32_t shared_call_target(const Image& im, uint32_t fn1, uint32_t fn2)
{
    uint32_t lo1, hi1, lo2, hi2;
    pdata_extent(im, fn1, &lo1, &hi1);
    pdata_extent(im, fn2, &lo2, &hi2);
    uint32_t shared = 0;
    for (uint32_t a = lo1; a + 5 <= hi1; ++a) {
        if (im.base[a] != 0xE8) continue;
        const uint32_t t = rel32_target(im, a);
        if (!t) continue;
        for (uint32_t b = lo2; b + 5 <= hi2; ++b)
            if (im.base[b] == 0xE8 && rel32_target(im, b) == t) {
                if (shared && shared != t) return 0;
                shared = t;
                break;
            }
    }
    return shared;
}

// ------------------------------------------------------------------------------------------------
// compiled signatures and the one-pass scanner
// ------------------------------------------------------------------------------------------------
static const int kMaxHits = 8;
struct Pat {
    const aobsig::Sig* sig = nullptr;
    const uint8_t* b = nullptr;     // bytes (0 under wildcards)
    const uint8_t* m = nullptr;     // 0xFF = must match, 0x00 = wildcard
    uint32_t n = 0, anchor = 0, a32 = 0;
    bool scan = true;
    uint32_t nhits = 0, hits[kMaxHits] = {};
};

static inline int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

// arena for the parsed patterns (no heap: usable from DllMain)
static uint8_t g_patArena[2][8192];
static size_t g_patUsed;

static inline int anchor_score(const uint8_t* b)
{
    const uint8_t b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3];
    int s = 100;
    if (!b0 || !b1 || !b2 || !b3) s -= 30;
    if (b0 == 0xFF || b1 == 0xFF || b2 == 0xFF || b3 == 0xFF) s -= 25;
    if (b0 == 0xCC || b1 == 0xCC || b0 == 0x90 || b1 == 0x90) s -= 40;
    if (b0 == b1) s -= 25;
    if (b0 == 0x48 && (b1 == 0x89 || b1 == 0x8B || b1 == 0x83 || b1 == 0x8D || b1 == 0x85 || b1 == 0x0F || b1 == 0x33)) s -= 45;
    if ((b0 == 0x4C || b0 == 0x44) && (b1 == 0x89 || b1 == 0x8B || b1 == 0x8D)) s -= 35;
    if (b0 == 0x40 && (b1 >= 0x53 && b1 <= 0x57)) s -= 40;
    if (b0 == 0x41 && (b1 >= 0x54 && b1 <= 0x57)) s -= 35;
    if (b0 == 0x0F && (b1 == 0x84 || b1 == 0x85 || b1 == 0x28 || b1 == 0x29 || b1 == 0xB6 || b1 == 0xB7)) s -= 35;
    if (b0 == 0x83 && b1 == 0xEC) s -= 35;
    if (b1 == 0x24) s -= 30;
    if ((b0 == 0xF3 || b0 == 0xF2 || b0 == 0x66) && b1 == 0x0F) s -= 20;
    if (b0 != b1 && b0 != b2 && b0 != b3 && b1 != b2 && b1 != b3 && b2 != b3) s += 15;
    return s;
}

static inline bool compile(const aobsig::Sig& s, Pat* p)
{
    uint8_t* b = g_patArena[0] + g_patUsed;
    uint8_t* m = g_patArena[1] + g_patUsed;
    const size_t avail = sizeof(g_patArena[0]) - g_patUsed;
    uint32_t n = 0;
    for (const char* c = s.pat; *c;) {
        if (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n') { ++c; continue; }
        if ((size_t)n >= avail) return false;
        if (c[0] == '?') {
            b[n] = 0; m[n] = 0;
            c += (c[1] == '?') ? 2 : 1;
        } else {
            const int hi = hexv(c[0]), lo = hexv(c[1]);
            if (hi < 0 || lo < 0) return false;
            b[n] = (uint8_t)(hi * 16 + lo); m[n] = 0xFF;
            c += 2;
        }
        ++n;
    }
    if (n < 4) return false;
    int bestAnchor = -1, bestScore = -999999;
    for (uint32_t i = 0; i + 4 <= n; ++i) {
        if ((m[i] & m[i + 1] & m[i + 2] & m[i + 3]) != 0xFF) continue;
        const int sc = anchor_score(b + i);
        if (sc > bestScore) { bestScore = sc; bestAnchor = (int)i; }
    }
    if (bestAnchor < 0) return false;
    g_patUsed += n;
    p->sig = &s; p->b = b; p->m = m; p->n = n; p->anchor = (uint32_t)bestAnchor;
    memcpy(&p->a32, b + bestAnchor, 4);
    p->nhits = 0;
    p->scan = s.expectHits != 0;
    return true;
}

static inline bool match(const uint8_t* at, const Pat& p)
{
    uint32_t i = 0;
    for (; i + 8 <= p.n; i += 8) {
        uint64_t x, y, k; memcpy(&x, at + i, 8); memcpy(&y, p.b + i, 8); memcpy(&k, p.m + i, 8);
        if ((x ^ y) & k) return false;
    }
    for (; i < p.n; ++i) if ((at[i] ^ p.b[i]) & p.m[i]) return false;
    return true;
}
// the signature at rva (bounds-checked against .text)
static inline bool match_at(const Image& im, uint32_t rva, const Pat& p)
{
    return rva >= im.textRva && (uint64_t)rva + p.n <= (uint64_t)im.textRva + im.textSize && match(im.base + rva, p);
}

// One pass over .text for all scanned patterns: a 64 Kbit filter on the anchor's first two bytes, then the anchor dword,
// then the masked compare. Up to kMaxHits hits per pattern (counts beyond that are reported as kMaxHits + 1).
static inline void scan(const Image& im, Pat* pats, int np)
{
    static uint64_t bloom[1024];
    memset(bloom, 0, sizeof(bloom));
    for (int k = 0; k < np; ++k) {
        pats[k].nhits = 0;
        if (!pats[k].scan) continue;
        const uint32_t v = pats[k].a32 & 0xFFFF;
        bloom[v >> 6] |= 1ull << (v & 63);
    }
    const uint8_t* t = im.base + im.textRva;
    const uint32_t size = im.textSize;
    for (uint32_t i = 0; i + 4 <= size; ++i) {
        uint16_t v; memcpy(&v, t + i, 2);
        if (!((bloom[v >> 6] >> (v & 63)) & 1)) continue;
        uint32_t w; memcpy(&w, t + i, 4);
        for (int k = 0; k < np; ++k) {
            Pat& p = pats[k];
            if (!p.scan || p.a32 != w || i < p.anchor || (uint64_t)i - p.anchor + p.n > size) continue;
            if (!match(t + i - p.anchor, p)) continue;
            if (p.nhits < kMaxHits) p.hits[p.nhits] = im.textRva + i - p.anchor;
            if (p.nhits <= kMaxHits) ++p.nhits;
        }
    }
}

static inline bool consts_ok(const Image& im, uint32_t fn, const aobsig::ConstCheck* c, int n, char* why, size_t whyN)
{
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    for (int i = 0; i < n; ++i) {
        if ((uint64_t)fn + c[i].at + c[i].end > textEnd) { snprintf(why, whyN, "constant operand +0x%X extends past .text", c[i].at); return false; }
        const uint32_t t = rip_target(im, fn + c[i].at, c[i].disp, c[i].end);
        if (!t || !data_ok(im, t, c[i].n, false)) { snprintf(why, whyN, "constant operand +0x%X points outside the image data", c[i].at); return false; }
        if (memcmp(im.base + t, c[i].bytes, c[i].n) != 0) { snprintf(why, whyN, "constant at +0x%X (rva 0x%X) differs from the verified bits", c[i].at, t); return false; }
    }
    return true;
}

// ------------------------------------------------------------------------------------------------
// resolver
// ------------------------------------------------------------------------------------------------
enum PatId { P_SST2, P_ICM, P_ICM_THUNK, P_ICM_CB0, P_ICM_CB1, P_ICM_CB2, P_ICM_CB3, P_PT_A, P_PT_C, P_PT_B, P_Q40, P_Q32K, P_Q32C, P_OCCL,
             P_PREP, P_PCB_WRAP, P_PCB_HEAD, P_PCB_DEC, P_RS_CALLER, P_RS_FN, P_POSE, P_GATHER, P_CMDSORT, P_RT_TRI,
             P_RT_LOOP, P_ALLOC_POOL_REALLOC, P_ALLOC_POOL_FREE, P_ALLOC_HEAP_ALLOC, P_ALLOC_HEAP_REALLOC, P_ALLOC_HEAP_FREE,
             P_NOTIF_LINK, P_NOTIF_UNLINK, P_TEX_MAP, P_BUF_MAP, P_IB_MAP, P_CB_UPLOAD,
             P_WAKE_ALL, P_INNER_RUN, P_DYNBUF_MAP, P_DYNBUF_UPLOAD, P_VTXBUF_MAP, P_IDXBUF_MAP, P_UPLOAD_DRAW, P_UPLOAD_SRB, P_FRUSTUM_B,
             P_FRUSTUM_SPHERE, P_FRUSTUM_AABB, P_FRUSTUM_CHUNK, P_POSE_MODEL, P_POSE_CALCBONE, P_CULL_TRIM, P_CULL_SCAN,
             P_QS_TO_MAT4, P_SKIN_LOOP, P_GPU_RT_FRAME, P_GPU_EXEC_CMD, P_GPU_QUERY_RING, P_GPU_SET_RT, P_GPU_SET_VP,
             P_DLSS_UPDATE, P_DLSS_INIT, P_DLSS_OPT_SET, P_DLSS_QUEUE_CRT, P_DLSS_CRT_CB, P_NGX_INIT, P_NGX_EVAL_EXT,
             P_BONE_SPIN, P_OCCL_X48, P_OCCL_X4C,
             P_SHADOW_CS_GPOSE, P_SHADOW_V28_DISP, P_SHADOW_CSM_VF6, P_COUNT };
static const aobsig::Sig* const kSigs[P_COUNT] = {
    &aobsig::kSst2, &aobsig::kIcm, &aobsig::kIcmThunk, &aobsig::kIcmCb0, &aobsig::kIcmCb1, &aobsig::kIcmCb2, &aobsig::kIcmCb3,
    &aobsig::kPtLoopA, &aobsig::kPtLoopC, &aobsig::kPtLoopB, &aobsig::kQ40, &aobsig::kQ32K, &aobsig::kQ32C, &aobsig::kOccl,
    &aobsig::kPrep, &aobsig::kPcbWrap, &aobsig::kPcbHead, &aobsig::kPcbDec, &aobsig::kRsCaller, &aobsig::kRsFn, &aobsig::kPose,
    &aobsig::kGather, &aobsig::kCmdSort, &aobsig::kRtTri, &aobsig::kRtLoop,
    &aobsig::kAllocPoolRealloc, &aobsig::kAllocPoolFree, &aobsig::kAllocHeapAlloc, &aobsig::kAllocHeapRealloc, &aobsig::kAllocHeapFree,
    &aobsig::kNotifLink, &aobsig::kNotifUnlink, &aobsig::kTexMap, &aobsig::kBufMap, &aobsig::kIbMap, &aobsig::kCbUpload,
    &aobsig::kWakeAll, &aobsig::kInnerRun, &aobsig::kDynbufMap, &aobsig::kDynbufUpload,
    &aobsig::kVtxbufMap, &aobsig::kIdxbufMap, &aobsig::kUploadDraw, &aobsig::kUploadSrb, &aobsig::kFrustumB,
    &aobsig::kFrustumSphere, &aobsig::kFrustumAabb, &aobsig::kFrustumChunk, &aobsig::kPoseModel, &aobsig::kPoseCalcbone,
    &aobsig::kCullTrim, &aobsig::kCullScan, &aobsig::kQsToMat4, &aobsig::kSkinLoop,
    &aobsig::kGpuRtFrame, &aobsig::kGpuExecCmd, &aobsig::kGpuQueryRing, &aobsig::kGpuSetRt, &aobsig::kGpuSetVp,
    &aobsig::kDlssUpdate, &aobsig::kDlssInit, &aobsig::kDlssOptSet, &aobsig::kDlssQueueCrt, &aobsig::kDlssCrtCb,
    &aobsig::kNgxInit, &aobsig::kNgxEvalExt,
    &aobsig::kBoneSpin, &aobsig::kOcclXadd48, &aobsig::kOcclXadd4C,
    &aobsig::kShadowCsGpose, &aobsig::kShadowV28Disp, &aobsig::kShadowCsmVf6};

struct Result {
    bool compiled = false;
    Image im;
    double scanMs = 0;
    uint32_t patHits[P_COUNT] = {};
    bool ok[T_COUNT] = {};
    uint32_t rva[T_COUNT] = {};          // function / site of each target (posttick: loop A)
    char why[T_COUNT][160] = {};
    // derived (all rvas)
    uint32_t sstConst[4] = {}, sstOneBits = 0, sstEpsBits = 0, sstBigBits = 0;
    uint32_t icmThunk = 0, icmCb[4] = {};
    uint32_t ptLoop[3] = {}, ptLen[3] = {}, ptHead = 0, ptFunc = 0;   // A, C, B
    uint32_t q32kRef[kQ32KFields] = {};
    uint32_t prepMatrix = 0;
    uint32_t pcbImpl = 0, pcbCall = 0, pcbLoop = 0, pcbJae = 0, pcbExit = 0, pcbExitCont = 0, pcb65535 = 0, pcb65535Bits = 0;
    uint32_t rsCaller = 0, rsSite = 0, rsFn = 0;
    uint32_t gather = 0, gatherSite = 0;                    // Context.GatherCommands (entry + localized two-sort-call site)
    uint32_t rtTri = 0, rtLoopMat = 0, rtLoopAll = 0;       // triangle test, loop with / without the material filter
    uint32_t allocPoolRealloc = 0, allocPoolFree = 0, allocHeapAlloc = 0, allocHeapRealloc = 0, allocHeapFree = 0;
    uint32_t notifLink = 0, notifUnlink = 0, notifCs = 0, fnTexMap = 0, fnBufMap[2] = {}, fnIbMap = 0, fnCbUpload = 0;
    uint32_t wakeAll = 0, innerRun = 0, innerLoop = 0, innerEpilogue = 0, ringBuf = 0, ringCs = 0, ringHead = 0, ringTail = 0;
    uint32_t dynBufMap = 0, dynBufUpload = 0, vbMap = 0, ibMap = 0, uploadDraw = 0, uploadSrb = 0, texUpload = 0;
    uint32_t mapFrameIdx = 0, uploadFrameIdx = 0, allocMgr = 0, stagingOff = 0, d3dBufOff = 0, mappedPtrOff = 0;
    uint32_t poseModel = 0, poseCalcBone = 0, frustumSphere = 0, frustumAabb = 0, frustumChunk = 0;
    uint32_t cullTrim = 0, cullTrimExit = 0, cullScan = 0, cullScanFn = 0, cullScanExit = 0, cullScanSkipType3 = 0;
    uint32_t qsToMat4 = 0, skinPatch = 0, skinLoopHead = 0, skinOffCont = 0, skinExit = 0;
    uint8_t skinRegLayout = 0, skinTranspose4x3 = 0;
    uint32_t gpuRtFrame = 0, gpuExecCmd = 0, gpuDevicePtr = 0, gpuUavLoop8 = 0, gpuUavLoop9 = 0, gpuUavExit = 0;
    uint32_t gpuQueryRing = 0, gpuQueryDevPtr = 0;
    uint32_t gpuSetRt = 0, gpuSetScissor = 0, gpuSetVp = 0;
    uint32_t dlssUpdate = 0, dlssInit = 0, dlssOptSet = 0, dlssQueueCrt = 0, dlssCrtCb = 0;
    uint32_t dlssReleaseFeat = 0, ngxInit = 0, ngxEvalExt = 0;
    uint32_t dlssRmPtr = 0, dlssRmMinHOff = 0;
    uint32_t boneSpin = 0, boneSpinYield = 0;
    uint32_t occlXaddSites[4] = {};
    bool occlXaddOk = false;
    bool evBypassOk = false;
    char evBypassWhy[160] = {};
    uint32_t evGetFramework = 0, evFrameworkPtr = 0, evIsInCutscene = 0, evIsInGPose = 0;
    uint32_t v28Dispatch = 0, v28RenderSlot = 0, v28ShadowMgrPtr = 0, v28RtMgrPtr = 0, v28ShadowCfgPtr = 0;
    uint8_t v28PerSlotDsvOff = 0;
    bool csmOk = false;
    char csmWhy[160] = {};
    uint32_t csmVf6Rva = 0;
    uint32_t csmUpdateConstRva = 0;
    int resolved() const { int n = 0; for (int i = 0; i < T_COUNT; ++i) n += ok[i]; return n; }
};

static Pat g_pats[P_COUNT];

static inline bool hit_one(int k, uint32_t* out, char* why)
{
    const Pat& p = g_pats[k];
    if (p.nhits == 1) { *out = p.hits[0]; return true; }
    if (p.nhits == 0) snprintf(why, 160, "SKIPPED: signature %s not found (0 hits)", p.sig->name);
    else snprintf(why, 160, "SKIPPED: signature %s ambiguous (%u%s hits)", p.sig->name, p.nhits > kMaxHits ? kMaxHits : p.nhits, p.nhits > kMaxHits ? "+" : "");
    return false;
}

#define AOB_FAIL(T, ...) do { snprintf(r->why[T], sizeof(r->why[T]), __VA_ARGS__); return; } while (0)

static inline void resolve_sst2(const uint8_t* base, const Image& im, Result* r)
{
    uint32_t fn;
    if (!hit_one(P_SST2, &fn, r->why[T_SST2])) return;
    char w[120];
    if (!consts_ok(im, fn, aobsig::kSst2Consts, 4, w, sizeof(w))) AOB_FAIL(T_SST2, "SKIPPED: %s", w);
    for (int i = 0; i < 4; ++i) r->sstConst[i] = rip_target(im, fn + aobsig::kSst2Consts[i].at, aobsig::kSst2Consts[i].disp, aobsig::kSst2Consts[i].end);
    if (r->sstConst[1] != r->sstConst[3]) AOB_FAIL(T_SST2, "SKIPPED: the two epsilon operands decode to different addresses");
    memcpy(&r->sstOneBits, base + r->sstConst[0], 4); memcpy(&r->sstEpsBits, base + r->sstConst[1], 4); memcpy(&r->sstBigBits, base + r->sstConst[2], 4);
    r->rva[T_SST2] = fn; r->ok[T_SST2] = true;
    snprintf(r->why[T_SST2], 160, "OK");
}

static inline void resolve_icm(const Image& im, Result* r)
{
    const Pat& p = g_pats[P_ICM];
    if (!r->ok[T_SST2]) AOB_FAIL(T_ICM, "SKIPPED: needs sst2 to tell ICM from its twin");
    if (p.nhits == 0) AOB_FAIL(T_ICM, "SKIPPED: signature ICM not found (0 hits)");
    if (p.nhits > kMaxHits) AOB_FAIL(T_ICM, "SKIPPED: signature ICM has too many hits");
    uint32_t found = 0, nf = 0;
    for (uint32_t i = 0; i < p.nhits; ++i)
        if (fn_calls(im, p.hits[i], r->rva[T_SST2])) { found = p.hits[i]; ++nf; }
    if (nf != 1) AOB_FAIL(T_ICM, "SKIPPED: %u of %u ICM candidates call sst2 (need exactly 1)", nf, p.nhits);
    uint32_t th, cb[4];
    if (!hit_one(P_ICM_THUNK, &th, r->why[T_ICM])) return;
    for (int i = 0; i < 4; ++i) if (!hit_one(P_ICM_CB0 + i, &cb[i], r->why[T_ICM])) return;
    const uint32_t all[5] = {th, cb[0], cb[1], cb[2], cb[3]};
    for (uint32_t a : all)
        if (a <= found || a - found >= kIcmNeighbourhood) AOB_FAIL(T_ICM, "SKIPPED: thunk/callback 0x%X is not within 8 KB after ICM 0x%X", a, found);
    if (!shared_call_target(im, cb[2], cb[3])) AOB_FAIL(T_ICM, "SKIPPED: callbacks 2/3 share no common material check callee");
    r->icmThunk = th; memcpy(r->icmCb, cb, sizeof(cb));
    r->rva[T_ICM] = found; r->ok[T_ICM] = true;
    snprintf(r->why[T_ICM], 160, "OK (twin rejected by SST2 call target)");
}

static inline void resolve_posttick(const Image& im, Result* r)
{
    uint32_t L[3];
    const int ids[3] = {P_PT_A, P_PT_C, P_PT_B};
    for (int i = 0; i < 3; ++i) if (!hit_one(ids[i], &L[i], r->why[T_POSTTICK])) return;
    uint32_t head[3];
    for (int i = 0; i < 3; ++i) {
        head[i] = rip_target(im, L[i], 3, 7);                               // 48 8B 1D disp32: mov rbx, [rip+disp32]
        r->ptLen[i] = g_pats[ids[i]].n;
    }
    if (!head[0] || head[0] != head[1] || head[0] != head[2])
        AOB_FAIL(T_POSTTICK, "SKIPPED: loop heads decode to different lists (0x%X / 0x%X / 0x%X)", head[0], head[1], head[2]);
    if (!data_ok(im, head[0], 8, true)) AOB_FAIL(T_POSTTICK, "SKIPPED: notifier head 0x%X is not in a writable data section", head[0]);
    if (!(L[0] < L[1] && L[1] < L[2] && L[2] - L[0] < 0x1000)) AOB_FAIL(T_POSTTICK, "SKIPPED: loops are not A < C < B within 4 KB");
    const uint32_t fa = pdata_primary(im, L[0]);
    if (!fa || fa != pdata_primary(im, L[1]) || fa != pdata_primary(im, L[2])) AOB_FAIL(T_POSTTICK, "SKIPPED: loops are not in one function");
    memcpy(r->ptLoop, L, sizeof(L)); r->ptHead = head[0]; r->ptFunc = fa;
    r->rva[T_POSTTICK] = L[0]; r->ok[T_POSTTICK] = true;
    snprintf(r->why[T_POSTTICK], 160, "OK (3 loops, one notifier head)");
}

static inline void resolve_q40(const Image& im, Result* r)
{
    uint32_t fn; char w[120];
    if (!hit_one(P_Q40, &fn, r->why[T_Q40])) return;
    if (!consts_ok(im, fn, aobsig::kQ40Consts, 7, w, sizeof(w))) AOB_FAIL(T_Q40, "SKIPPED: %s", w);
    r->rva[T_Q40] = fn; r->ok[T_Q40] = true; snprintf(r->why[T_Q40], 160, "OK");
}

static inline void resolve_q32k(const Image& im, Result* r)
{
    uint32_t fn;
    if (!hit_one(P_Q32K, &fn, r->why[T_Q32K])) return;
    if ((uint64_t)fn + 0x2DE > (uint64_t)im.textRva + im.textSize) AOB_FAIL(T_Q32K, "SKIPPED: Q32K extends past .text");
    for (int i = 0; i < kQ32KFields; ++i) {
        const uint32_t t = rip_target(im, fn + kQ32KRef[i].at, kQ32KRef[i].disp, kQ32KRef[i].end);
        const uint32_t need = i == 20 ? 256u : i < 2 ? 4u : 16u;     // tbl: 16 x 16 B; c1023 / c511: scalar
        if (!t || !data_ok(im, t, need, false)) AOB_FAIL(T_Q32K, "SKIPPED: constant %s does not decode into image data", kQ32KFieldName[i]);
        r->q32kRef[i] = t;
    }
    for (const auto& d : kQ32KDup)
        if (rip_target(im, fn + d[0].at, d[0].disp, d[0].end) != rip_target(im, fn + d[1].at, d[1].disp, d[1].end))
            AOB_FAIL(T_Q32K, "SKIPPED: repeated constant operands +0x%X / +0x%X disagree", d[0].at, d[1].at);
    r->rva[T_Q32K] = fn; r->ok[T_Q32K] = true; snprintf(r->why[T_Q32K], 160, "OK (21 constants decoded)");
}

static inline void resolve_q32c(const Image& im, Result* r)
{
    const Pat& p = g_pats[P_Q32C];
    if (!r->ok[T_Q32K]) AOB_FAIL(T_Q32C, "SKIPPED: needs the q32 kernel");
    if (p.nhits == 0 || p.nhits > kMaxHits) AOB_FAIL(T_Q32C, "SKIPPED: signature Q32C has %u hits", p.nhits);
    uint32_t found = 0, nf = 0;
    for (uint32_t i = 0; i < p.nhits; ++i)
        if (fn_calls(im, p.hits[i], r->rva[T_Q32K])) { found = p.hits[i]; ++nf; }
    if (nf != 1) AOB_FAIL(T_Q32C, "SKIPPED: %u of %u candidates call the q32 kernel (need exactly 1)", nf, p.nhits);
    r->rva[T_Q32C] = found; r->ok[T_Q32C] = true; snprintf(r->why[T_Q32C], 160, "OK (calls q32 kernel)");
}

static inline void resolve_occl(const Image& im, Result* r)
{
    uint32_t fn; char w[120];
    if (!hit_one(P_OCCL, &fn, r->why[T_OCCL])) return;
    if (!consts_ok(im, fn, aobsig::kOcclConsts, 2, w, sizeof(w))) AOB_FAIL(T_OCCL, "SKIPPED: %s", w);
    r->rva[T_OCCL] = fn; r->ok[T_OCCL] = true; snprintf(r->why[T_OCCL], 160, "OK");
}

static inline void resolve_prep(const Image& im, Result* r)
{
    uint32_t fn;
    if (!hit_one(P_PREP, &fn, r->why[T_PREP])) return;
    r->prepMatrix = fn + kPrepMatrixOff;
    r->rva[T_PREP] = fn; r->ok[T_PREP] = true;
    // C-C8: optionally validate the 4 dead write-only lock xadd sites on CullingManager +0x2648/+0x264C
    const Pat& p48 = g_pats[P_OCCL_X48];
    const Pat& p4C = g_pats[P_OCCL_X4C];
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if (p48.nhits == 2 && p4C.nhits == 2) {
        uint32_t h48[2] = {p48.hits[0], p48.hits[1]};
        uint32_t h4C[2] = {p4C.hits[0], p4C.hits[1]};
        if (h48[0] > h48[1]) { uint32_t t = h48[0]; h48[0] = h48[1]; h48[1] = t; }
        if (h4C[0] > h4C[1]) { uint32_t t = h4C[0]; h4C[0] = h4C[1]; h4C[1] = t; }
        const uint32_t c0 = ((uint64_t)h48[0] + 0x4Cu <= textEnd) ? rel32_target(im, h48[0] + 0x47u) : 0u;
        const uint32_t c1 = ((uint64_t)h48[1] + 0x4Cu <= textEnd) ? rel32_target(im, h48[1] + 0x47u) : 0u;
        static const uint8_t kXorR8[3] = {0x45, 0x33, 0xC0};
        static const uint8_t kMovRdi[5] = {0x48, 0x8B, 0x7C, 0x24, 0x70};
        static const uint8_t kFunc2Dead[13] = {0x48, 0x8B, 0x43, 0x20, 0x81, 0xE6, 0xFF, 0xFF, 0xFF, 0xFC, 0x89, 0x34, 0xA8};
        const bool pairOk = (h4C[0] == h48[0] + 0x50u) && (h4C[1] == h48[1] + 0x50u) &&
                            pdata_primary(im, h48[0]) == pdata_primary(im, h4C[0]) &&
                            pdata_primary(im, h48[1]) == pdata_primary(im, h4C[1]) &&
                            c0 != 0 && c0 == c1 &&
                            (uint64_t)h4C[0] + 13u <= textEnd &&
                            (uint64_t)h4C[1] + 0x1Au <= textEnd &&
                            memcmp(im.base + h48[0] + 8u, kXorR8, 3) == 0 &&
                            memcmp(im.base + h48[1] + 8u, kXorR8, 3) == 0 &&
                            memcmp(im.base + h4C[0] + 8u, kMovRdi, 5) == 0 &&
                            memcmp(im.base + h4C[1] + 8u, kFunc2Dead, 13) == 0 &&
                            memcmp(im.base + h4C[1] + 0x15u, kMovRdi, 5) == 0;
        if (pairOk) {
            r->occlXaddSites[0] = h48[0];
            r->occlXaddSites[1] = h4C[0];
            r->occlXaddSites[2] = h48[1];
            r->occlXaddSites[3] = h4C[1];
            r->occlXaddOk = true;
        }
    }
    snprintf(r->why[T_PREP], 160, "OK (matrix stores at +0x%X%s)", kPrepMatrixOff, r->occlXaddOk ? ", 4 xadd bypass" : "");
}

static inline void resolve_pcb(const Image& im, Result* r)
{
    const Pat& p = g_pats[P_PCB_WRAP];
    if (p.nhits == 0 || p.nhits > kMaxHits) {
        snprintf(r->why[T_PCBWRAP], 160, "SKIPPED: signature PCB_WRAP has %u hits", p.nhits);
        snprintf(r->why[T_PCBDEC], 160, "SKIPPED: IntersectImpl comes from the PCB wrapper");
        return;
    }
    uint32_t found = 0, impl = 0, dec = 0, nf = 0;
    for (uint32_t i = 0; i < p.nhits; ++i) {
        uint32_t wLo, wHi; pdata_extent(im, p.hits[i], &wLo, &wHi);
        for (uint32_t a = wLo; a + 5 <= wHi; ++a) {
            if (im.base[a] != 0xE8) continue;
            const uint32_t t = rel32_target(im, a);
            if (!t || !match_at(im, t, g_pats[P_PCB_HEAD])) continue;
            uint32_t d = 0, nd = 0;
            for (uint32_t o = 0; o < kPcbDecWindow; ++o)
                if (match_at(im, t + o, g_pats[P_PCB_DEC])) { d = t + o; ++nd; }
            if (nd != 1) continue;
            found = p.hits[i]; impl = t; dec = d; ++nf;
            break;
        }
    }
    if (nf != 1) {
        snprintf(r->why[T_PCBWRAP], 160, "SKIPPED: %u of %u wrapper candidates reach an IntersectImpl with one leaf decode", nf, p.nhits);
        snprintf(r->why[T_PCBDEC], 160, "SKIPPED: IntersectImpl not determined");
        return;
    }
    r->rva[T_PCBWRAP] = found; r->ok[T_PCBWRAP] = true; r->pcbImpl = impl;
    snprintf(r->why[T_PCBWRAP], 160, "OK (calls IntersectImpl)");
    if (pdata_primary(im, dec) != impl) AOB_FAIL(T_PCBDEC, "SKIPPED: leaf decode is not inside IntersectImpl's function");
    uint32_t iLo, iHi; pdata_extent(im, impl, &iLo, &iHi);
    uint32_t c65535 = 0, nConst = 0;
    for (uint32_t a = iLo; a + 8 <= iHi; ++a) {
        if (im.base[a] == 0xF3 && im.base[a + 1] == 0x0F && im.base[a + 2] == 0x10 && im.base[a + 3] == 0x05) {
            const uint32_t t = rip_target(im, a, 4, 8);
            if (t && data_ok(im, t, 4, false) && (uint32_t)rd32(im.base + t) == 0x477FFF00u) { c65535 = t; ++nConst; }
        }
    }
    if (nConst != 1) AOB_FAIL(T_PCBDEC, "SKIPPED: 65535.0f operand found %u time(s) in IntersectImpl", nConst);
    if (im.base[dec + kPcbDecJaeOff] != 0x0F || im.base[dec + kPcbDecJaeOff + 1] != 0x83)
        AOB_FAIL(T_PCBDEC, "SKIPPED: leaf decode jae exit differs");
    const uint32_t exitRva = (uint32_t)((int64_t)(dec + kPcbDecJaeOff + 6) + rd32(im.base + dec + kPcbDecJaeOff + 2));
    if (pdata_primary(im, exitRva) != impl || !in_text(im, exitRva) ||
        (uint64_t)exitRva + 8 > (uint64_t)im.textRva + im.textSize ||
        memcmp(im.base + exitRva, "\x48\x8B\x46\x18\xF3\x0F\x10\x00", 8) != 0)
        AOB_FAIL(T_PCBDEC, "SKIPPED: leaf decode loop exit instructions differ");
    r->pcb65535 = c65535;
    memcpy(&r->pcb65535Bits, im.base + c65535, 4);
    r->pcbCall = dec; r->pcbLoop = dec + kPcbDecLoopOff; r->pcbJae = dec + kPcbDecJaeOff;
    r->pcbExit = exitRva; r->pcbExitCont = exitRva + 8;
    r->rva[T_PCBDEC] = dec; r->ok[T_PCBDEC] = true;
    snprintf(r->why[T_PCBDEC], 160, "OK (IntersectImpl+0x%X, unique in the first 0x%X bytes)", dec - impl, kPcbDecWindow);
}

static inline void resolve_raysphere(const Image& im, Result* r)
{
    uint32_t site;
    if (!hit_one(P_RS_CALLER, &site, r->why[T_RAYSPHERE])) return;
    const uint32_t caller = pdata_primary(im, site);
    if (!caller) AOB_FAIL(T_RAYSPHERE, "SKIPPED: raysphere call site +0x%X has no parent pdata function", site);
    const uint32_t fn = rel32_target(im, site);
    if (!fn || im.base[site] != 0xE8) AOB_FAIL(T_RAYSPHERE, "SKIPPED: no call rel32 at ColliderMesh.Raycast site +0x%X", site);
    if (!match_at(im, fn, g_pats[P_RS_FN])) AOB_FAIL(T_RAYSPHERE, "SKIPPED: call target 0x%X is not IntersectRaySphere", fn);
    r->rsCaller = caller; r->rsSite = site; r->rsFn = fn;
    r->rva[T_RAYSPHERE] = site; r->ok[T_RAYSPHERE] = true;
    snprintf(r->why[T_RAYSPHERE], 160, "OK (IntersectRaySphere derived from the call site)");
}

static inline void resolve_pose(const Image& im, Result* r)
{
    uint32_t fn = 0, pm = 0, cb = 0;
    if (!hit_one(P_POSE, &fn, r->why[T_POSE]) || !hit_one(P_POSE_MODEL, &pm, r->why[T_POSE]) ||
        !hit_one(P_POSE_CALCBONE, &cb, r->why[T_POSE])) return;
    if (pdata_primary(im, cb) != cb)
        AOB_FAIL(T_POSE, "SKIPPED: calculateBoneModelSpace is not a function entry");
    if (!consts_ok(im, cb, aobsig::kPoseCalcboneConsts, 1, r->why[T_POSE], sizeof(r->why[T_POSE]))) return;
    r->poseModel = pm; r->poseCalcBone = cb;
    r->rva[T_POSE] = fn; r->ok[T_POSE] = true;
    snprintf(r->why[T_POSE], 160, "OK (Local +0x%X, Model +0x%X, CalcBone +0x%X)", fn, pm, cb);
}

static inline void resolve_cmd_sort(const Image& im, Result* r)
{
    uint32_t site;
    if (!hit_one(P_GATHER, &site, r->why[T_CMDSORT])) return;
    const uint32_t g = pdata_primary(im, site);
    if (!g) AOB_FAIL(T_CMDSORT, "SKIPPED: GatherCommands site +0x%X has no parent pdata function", site);
    const uint32_t a = rel32_target(im, site + kGatherLocalSortOff[0]), b = rel32_target(im, site + kGatherLocalSortOff[1]);
    if (!a || a != b) AOB_FAIL(T_CMDSORT, "SKIPPED: GatherCommands' two sort calls reach different functions (0x%X / 0x%X)", a, b);
    if (!match_at(im, a, g_pats[P_CMDSORT])) AOB_FAIL(T_CMDSORT, "SKIPPED: call target 0x%X is not the command merge sort", a);
    if (pdata_primary(im, a) != a) AOB_FAIL(T_CMDSORT, "SKIPPED: 0x%X is not a function entry", a);
    r->gather = g; r->gatherSite = site;
    r->rva[T_CMDSORT] = a; r->ok[T_CMDSORT] = true;
    snprintf(r->why[T_CMDSORT], 160, "OK (both sort calls of GatherCommands; function entry)");
}

static inline void resolve_raytri(const Image& im, Result* r)
{
    uint32_t tri; char w[120];
    if (!hit_one(P_RT_TRI, &tri, r->why[T_RAYTRI])) return;
    if (!consts_ok(im, tri, aobsig::kRtTriConsts, 1, w, sizeof(w))) AOB_FAIL(T_RAYTRI, "SKIPPED: %s", w);
    const struct { int pat; uint32_t* out; } L[2] = {{P_ICM, &r->rtLoopMat}, {P_RT_LOOP, &r->rtLoopAll}};
    uint32_t fn[2] = {};
    for (int k = 0; k < 2; ++k) {
        const Pat& p = g_pats[L[k].pat];
        if (p.nhits == 0 || p.nhits > kMaxHits) AOB_FAIL(T_RAYTRI, "SKIPPED: signature %s has %u hits", p.sig->name, p.nhits);
        uint32_t nf = 0;
        for (uint32_t i = 0; i < p.nhits; ++i) if (fn_calls(im, p.hits[i], tri)) { fn[k] = p.hits[i]; ++nf; }
        if (nf != 1) AOB_FAIL(T_RAYTRI, "SKIPPED: %u of %u %s candidates call the ray-triangle test (need exactly 1)", nf, p.nhits, p.sig->name);
        if (pdata_primary(im, fn[k]) != fn[k]) AOB_FAIL(T_RAYTRI, "SKIPPED: 0x%X is not a function entry", fn[k]);
    }
    if (r->ok[T_ICM] && fn[0] == r->rva[T_ICM]) AOB_FAIL(T_RAYTRI, "SKIPPED: loop 0x%X is IntersectCheckMaterial itself", fn[0]);
    r->rtTri = tri;
    for (int k = 0; k < 2; ++k) *L[k].out = fn[k];
    r->rva[T_RAYTRI] = fn[0]; r->ok[T_RAYTRI] = true;
    snprintf(r->why[T_RAYTRI], 160, "OK (loops +0x%X / +0x%X, told from ICM by their call target)", fn[0], fn[1]);
}

static inline void resolve_alloc(const Image& im, Result* r)
{
    const int pids[5] = {P_ALLOC_POOL_REALLOC, P_ALLOC_POOL_FREE, P_ALLOC_HEAP_ALLOC, P_ALLOC_HEAP_REALLOC, P_ALLOC_HEAP_FREE};
    uint32_t fns[5] = {};
    for (int i = 0; i < 5; ++i) {
        if (!hit_one(pids[i], &fns[i], r->why[T_ALLOC])) return;
        if (pdata_primary(im, fns[i]) != fns[i]) AOB_FAIL(T_ALLOC, "SKIPPED: %s 0x%X is not a function entry", kSigs[pids[i]]->name, fns[i]);
    }
    auto free_pro = [&](uint32_t fn) { const uint8_t* p = im.base + fn; return p[0] == 0x48 && p[1] == 0x85 && p[2] == 0xD2 && p[3] == 0x0F && p[4] == 0x84; };
    if (!free_pro(fns[1]) || !free_pro(fns[4])) AOB_FAIL(T_ALLOC, "SKIPPED: Free prologue is not 'test rdx, rdx; je rel32'");
    r->allocPoolRealloc = fns[0]; r->allocPoolFree = fns[1];
    r->allocHeapAlloc = fns[2]; r->allocHeapRealloc = fns[3]; r->allocHeapFree = fns[4];
    r->rva[T_ALLOC] = fns[4]; r->ok[T_ALLOC] = true;
    snprintf(r->why[T_ALLOC], 160, "OK (5 hooks: Pool Realloc/Free + Heap Alloc/Realloc/Free)");
}

static inline void resolve_pt_skip(const Image& im, Result* r)
{
    if (!r->ok[T_POSTTICK]) AOB_FAIL(T_PTSKIP, "SKIPPED: needs posttick (PostTick loops / notifier head)");
    uint32_t lnk = 0, unlnk = 0, tex = 0, ib = 0, cb = 0;
    if (!hit_one(P_NOTIF_LINK, &lnk, r->why[T_PTSKIP]) || !hit_one(P_NOTIF_UNLINK, &unlnk, r->why[T_PTSKIP])) return;
    if (pdata_primary(im, lnk) != lnk || pdata_primary(im, unlnk) != unlnk) AOB_FAIL(T_PTSKIP, "SKIPPED: Link/Unlink not a function entry");
    if ((uint64_t)lnk + 0x1D > (uint64_t)im.textRva + im.textSize || (uint64_t)unlnk + 0x37 > (uint64_t)im.textRva + im.textSize)
        AOB_FAIL(T_PTSKIP, "SKIPPED: Link/Unlink extends past .text");
    const uint32_t cs1 = rip_target(im, lnk + kNotifCsOff, 3, 7), cs2 = rip_target(im, unlnk + kNotifCsOff, 3, 7);
    const uint32_t h1 = rip_target(im, lnk + kNotifLinkHeadOff, 3, 7), h2 = rip_target(im, unlnk + kNotifUnlinkHeadOff, 3, 7);
    if (!cs1 || cs1 != cs2 || !data_ok(im, cs1, 40, true)) AOB_FAIL(T_PTSKIP, "SKIPPED: Notifier CS operands disagree (0x%X / 0x%X)", cs1, cs2);
    if (!h1 || h1 != h2 || h1 != r->ptHead || cs1 != r->ptHead + 0x18)
        AOB_FAIL(T_PTSKIP, "SKIPPED: Link/Unlink head (0x%X / 0x%X) != PostTick head (0x%X)", h1, h2, r->ptHead);
    if (!hit_one(P_TEX_MAP, &tex, r->why[T_PTSKIP]) || !hit_one(P_IB_MAP, &ib, r->why[T_PTSKIP]) || !hit_one(P_CB_UPLOAD, &cb, r->why[T_PTSKIP])) return;
    if (pdata_primary(im, tex) != tex || pdata_primary(im, ib) != ib || pdata_primary(im, cb) != cb)
        AOB_FAIL(T_PTSKIP, "SKIPPED: callback is not a function entry");
    const Pat& bm = g_pats[P_BUF_MAP];
    if (bm.nhits != 2) AOB_FAIL(T_PTSKIP, "SKIPPED: signature BUF_MAP has %u hits (expected 2: DynBuf + VB)", bm.nhits);
    uint32_t bfn[2] = {};
    for (int i = 0; i < 2; ++i) {
        bfn[i] = pdata_primary(im, bm.hits[i]);
        if (!bfn[i] || bm.hits[i] - bfn[i] != kBufMapBodyOff)
            AOB_FAIL(T_PTSKIP, "SKIPPED: BUF_MAP hit +0x%X not at +0x%X of function 0x%X", bm.hits[i], kBufMapBodyOff, bfn[i]);
    }
    if (bfn[0] == bfn[1]) AOB_FAIL(T_PTSKIP, "SKIPPED: BUF_MAP hits share one function 0x%X", bfn[0]);
    r->notifLink = lnk; r->notifUnlink = unlnk; r->notifCs = cs1;
    r->fnTexMap = tex; r->fnBufMap[0] = bfn[0]; r->fnBufMap[1] = bfn[1]; r->fnIbMap = ib; r->fnCbUpload = cb;
    r->rva[T_PTSKIP] = lnk; r->ok[T_PTSKIP] = true;
    snprintf(r->why[T_PTSKIP], 160, "OK (Link +0x%X, Unlink +0x%X, 5 notifier callbacks)", lnk, unlnk);
}

static inline void resolve_chainwake(const Image& im, Result* r)
{
    uint32_t wa = 0, ir = 0;
    if (!hit_one(P_WAKE_ALL, &wa, r->why[T_CHAINWAKE]) || !hit_one(P_INNER_RUN, &ir, r->why[T_CHAINWAKE])) return;
    if (pdata_primary(im, wa) != wa || pdata_primary(im, ir) != ir)
        AOB_FAIL(T_CHAINWAKE, "SKIPPED: WakeAll/InnerRun not a function entry");
    uint32_t nLoop = 0, nEpi = 0;
    const uint32_t loop = fn_find_bytes(im, ir, "\xB8\xFF\xFF\xFF\xFF\xF0\x0F\xC1\x46\x38", 10, &nLoop);
    const uint32_t epi  = fn_find_bytes(im, ir, "\x4C\x8B\x7C\x24\x20", 5, &nEpi);
    if (nLoop != 1 || nEpi != 1 || loop < ir + 0x14 || loop >= epi || (uint64_t)loop + 0x3D > (uint64_t)im.textRva + im.textSize)
        AOB_FAIL(T_CHAINWAKE, "SKIPPED: InnerRun loop/epilogue sites not uniquely found (%u/%u)", nLoop, nEpi);
    const uint32_t rb  = rip_target(im, loop - 0x14, 3, 7);
    const uint32_t rcs = rip_target(im, loop + 0x24, 3, 7);
    const uint32_t rhd = rip_target(im, loop + 0x31, 2, 6);
    const uint32_t rtl = rip_target(im, loop + 0x37, 2, 6);
    if (!rb || rcs != rb - 0x28 || rhd != rb - 0x2C || rtl != rb - 0x30 ||
        !data_ok(im, rcs, 40, true) || !data_ok(im, rb, 152u * 128u, true))
        AOB_FAIL(T_CHAINWAKE, "SKIPPED: JobPool ring operands inconsistent (rb=0x%X cs=0x%X h=0x%X t=0x%X)", rb, rcs, rhd, rtl);
    r->wakeAll = wa; r->innerRun = ir; r->innerLoop = loop; r->innerEpilogue = epi;
    r->ringBuf = rb; r->ringCs = rcs; r->ringHead = rhd; r->ringTail = rtl;
    r->rva[T_CHAINWAKE] = wa; r->ok[T_CHAINWAKE] = true;
    snprintf(r->why[T_CHAINWAKE], 160, "OK (WakeAll +0x%X, InnerRun +0x%X, binary chain fan-out)", wa, ir);
}

static inline void resolve_staging(const Image& im, Result* r)
{
    uint32_t mp = 0, up = 0, vbm = 0, ibm = 0, upDr = 0, upSr = 0;
    if (!hit_one(P_DYNBUF_MAP, &mp, r->why[T_STAGING]) || !hit_one(P_DYNBUF_UPLOAD, &up, r->why[T_STAGING]) ||
        !hit_one(P_VTXBUF_MAP, &vbm, r->why[T_STAGING]) || !hit_one(P_IDXBUF_MAP, &ibm, r->why[T_STAGING]) ||
        !hit_one(P_UPLOAD_DRAW, &upDr, r->why[T_STAGING]) || !hit_one(P_UPLOAD_SRB, &upSr, r->why[T_STAGING])) return;
    if (pdata_primary(im, mp) != mp || pdata_primary(im, up) != up ||
        pdata_primary(im, vbm) != vbm || pdata_primary(im, ibm) != ibm ||
        pdata_primary(im, upDr) != upDr || pdata_primary(im, upSr) != upSr)
        AOB_FAIL(T_STAGING, "SKIPPED: Staging Map/Upload target is not a function entry");
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if ((uint64_t)up + 0x6E > textEnd || (uint64_t)mp + 0xA2 > textEnd ||
        (uint64_t)vbm + 0x7C > textEnd || (uint64_t)ibm + 0x9F > textEnd ||
        (uint64_t)upDr + 0x1C7 > textEnd || (uint64_t)upSr + 0xB0 > textEnd)
        AOB_FAIL(T_STAGING, "SKIPPED: Staging target extends past .text");
    uint32_t stOff = 0, stOff2 = 0, stOff3 = 0;
    memcpy(&stOff, im.base + up + 0x0F, 4);
    memcpy(&stOff2, im.base + up + 0x4D, 4);
    memcpy(&stOff3, im.base + up + 0x6A, 4);
    const uint32_t d3Off  = im.base[up + 0x43];
    const uint32_t ufIdx  = rip_target(im, up + 0x1E, 2, 6);
    const uint32_t amgr   = rip_target(im, up + 0x56, 3, 7);
    const uint32_t mfIdx  = rip_target(im, mp + 0x35, 2, 6);
    const uint32_t d3OffM = im.base[mp + 0x3F];
    uint32_t mpOff = 0, stM1 = 0, stM2 = 0, stM3 = 0;
    memcpy(&mpOff, im.base + mp + 0x4B, 4);
    memcpy(&stM1, im.base + mp + 0x5D, 4);
    memcpy(&stM2, im.base + mp + 0x7A, 4);
    memcpy(&stM3, im.base + mp + 0x9E, 4);
    const uint32_t amgrM1 = rip_target(im, mp + 0x66, 3, 7);
    const uint32_t amgrM2 = rip_target(im, mp + 0x82, 3, 7);
    const uint32_t mfIdxV = rip_target(im, vbm + 0x31, 2, 6);
    const uint32_t amgrV1 = rip_target(im, vbm + 0x5C, 3, 7);
    const uint32_t amgrV2 = rip_target(im, vbm + 0x75, 3, 7);
    const uint32_t mfIdxI = rip_target(im, ibm + 0x39, 2, 6);
    const uint32_t amgrI1 = rip_target(im, ibm + 0x7F, 3, 7);
    const uint32_t amgrI2 = rip_target(im, ibm + 0x98, 3, 7);
    const uint32_t ufIdxD1 = rip_target(im, upDr + 0x3C, 2, 6);
    const uint32_t ufIdxD2 = rip_target(im, upDr + 0xC6, 2, 6);
    const uint32_t amgrD1 = rip_target(im, upDr + 0x6C, 3, 7);
    const uint32_t amgrD2 = rip_target(im, upDr + 0xFC, 3, 7);
    const uint32_t ufIdxS = rip_target(im, upSr + 0x46, 2, 6);
    const uint32_t amgrS  = rip_target(im, upSr + 0x7C, 3, 7);
    const uint32_t d3OffS = im.base[upSr + 0x61];
    uint32_t stS1 = 0, stS2 = 0, stS3 = 0;
    memcpy(&stS1, im.base + upSr + 0x3D, 4);
    memcpy(&stS2, im.base + upSr + 0x73, 4);
    memcpy(&stS3, im.base + upSr + 0x90, 4);
    const uint32_t texUp = rel32_target(im, upSr + 0xAB);
    static const uint32_t kSrbCalls[5] = {0x141, 0x155, 0x188, 0x1A7, 0x1C2};
    bool drawCallsSrb = true;
    for (int i = 0; i < 5; ++i)
        if (rel32_target(im, upDr + kSrbCalls[i]) != upSr) drawCallsSrb = false;
    if (!stOff || stOff >= 0x400 || (stOff & 7) != 0 || stOff != stOff2 || stOff != stOff3 ||
        stOff != stM1 || stOff != stM2 || stOff != stM3 || stOff != stS1 || stOff != stS2 || stOff != stS3 ||
        mpOff != stOff + 8 || !d3Off || d3Off >= 0x200 || (d3Off & 7) != 0 || d3Off != d3OffM || d3Off != d3OffS ||
        !amgr || amgr != amgrM1 || amgr != amgrM2 || amgr != amgrV1 || amgr != amgrV2 ||
        amgr != amgrI1 || amgr != amgrI2 || amgr != amgrD1 || amgr != amgrD2 || amgr != amgrS ||
        !ufIdx || mfIdx != ufIdx + 4 || mfIdxV != mfIdx || mfIdxI != mfIdx ||
        ufIdxD1 != ufIdx || ufIdxD2 != ufIdx || ufIdxS != ufIdx || !drawCallsSrb ||
        !texUp || pdata_primary(im, texUp) != texUp ||
        !data_ok(im, amgr, 8, true) || !data_ok(im, ufIdx, 4, true) || !data_ok(im, mfIdx, 4, true))
        AOB_FAIL(T_STAGING, "SKIPPED: Staging Map/Upload offsets or globals disagree");
    r->dynBufMap = mp; r->dynBufUpload = up; r->vbMap = vbm; r->ibMap = ibm;
    r->uploadDraw = upDr; r->uploadSrb = upSr; r->texUpload = texUp;
    r->mapFrameIdx = mfIdx; r->uploadFrameIdx = ufIdx; r->allocMgr = amgr;
    r->stagingOff = stOff; r->d3dBufOff = d3Off; r->mappedPtrOff = mpOff;
    r->rva[T_STAGING] = mp; r->ok[T_STAGING] = true;
    snprintf(r->why[T_STAGING], 160, "OK (Map +0x%X/VB+0x%X/IB+0x%X, Draw+0x%X, SRB+0x%X)", mp, vbm, ibm, upDr, upSr);
}

static inline void resolve_frustum(const Image& im, Result* r)
{
    uint32_t fr = 0, sph = 0, aabb = 0, chunk = 0;
    if (!hit_one(P_FRUSTUM_B, &fr, r->why[T_FRUSTUM]) || !hit_one(P_FRUSTUM_SPHERE, &sph, r->why[T_FRUSTUM]) ||
        !hit_one(P_FRUSTUM_AABB, &aabb, r->why[T_FRUSTUM]) || !hit_one(P_FRUSTUM_CHUNK, &chunk, r->why[T_FRUSTUM])) return;
    if (pdata_primary(im, fr) != fr || pdata_primary(im, sph) != sph ||
        pdata_primary(im, aabb) != aabb || pdata_primary(im, chunk) != chunk)
        AOB_FAIL(T_FRUSTUM, "SKIPPED: Frustum target is not a function entry");
    if (!consts_ok(im, aabb, aobsig::kFrustumAabbConsts, 1, r->why[T_FRUSTUM], sizeof(r->why[T_FRUSTUM]))) return;
    if (!consts_ok(im, chunk, aobsig::kFrustumChunkConsts, 1, r->why[T_FRUSTUM], sizeof(r->why[T_FRUSTUM]))) return;
    r->frustumSphere = sph; r->frustumAabb = aabb; r->frustumChunk = chunk;
    r->rva[T_FRUSTUM] = fr; r->ok[T_FRUSTUM] = true;
    snprintf(r->why[T_FRUSTUM], 160, "OK (Batch+0x%X, Sph+0x%X, AABB+0x%X, Chunk+0x%X)", fr, sph, aabb, chunk);
}

static inline void resolve_cullopt(const Image& im, Result* r)
{
    uint32_t ct = 0, cs = 0;
    if (!hit_one(P_CULL_TRIM, &ct, r->why[T_CULLOPT]) || !hit_one(P_CULL_SCAN, &cs, r->why[T_CULLOPT])) return;
    const uint32_t ctFn = pdata_primary(im, ct), csFn = pdata_primary(im, cs);
    if (!ctFn || !csFn) AOB_FAIL(T_CULLOPT, "SKIPPED: CullOpt site not inside a pdata function");
    if (!in_text(im, ct + 0x20) || memcmp(im.base + ct + 0x0E, "\x48\x8B\xCE\x84\xD2\x74\x07\xE8", 8) != 0)
        AOB_FAIL(T_CULLOPT, "SKIPPED: CullTrim continuation differs at +0x0E");
    if (memcmp(im.base + csFn, "\x48\x89\x5C\x24\x10", 5) != 0)
        AOB_FAIL(T_CULLOPT, "SKIPPED: CullScan function prologue differs");
    bool hasAlloca = false;
    for (uint32_t a = csFn; a + 6 <= cs; ++a)
        if (memcmp(im.base + a, "\xB8\x70\xC0\x03\x00\xE8", 6) == 0) { hasAlloca = true; break; }
    if (!hasAlloca) AOB_FAIL(T_CULLOPT, "SKIPPED: CullScan function lacks 0x3C070 stack probe");
    uint32_t scanExit = 0;
    const uint32_t textEnd = im.textRva + im.textSize;
    for (uint32_t a = cs + 0x10; a + 28 <= textEnd && a < cs + 0x500; ++a) {
        if (memcmp(im.base + a, "\x41\x81\xFF\x00\x05\x00\x00\x0F\x82", 9) == 0) {
            const uint32_t jbTgt = (uint32_t)((int64_t)(a + 13) + rd32(im.base + a + 9));
            if (jbTgt == cs + 0x10 && memcmp(im.base + a + 13, "\x8B\x0D", 2) == 0 &&
                memcmp(im.base + a + 19, "\x65\x48\x8B\x04\x25\x58\x00\x00\x00", 9) == 0) {
                scanExit = a + 13;
                break;
            }
        }
    }
    if (!scanExit) AOB_FAIL(T_CULLOPT, "SKIPPED: CullScan loop exit not found");
    if (!in_text(im, cs + 0x70) ||
        im.base[cs + 0x51] != 0x41 || im.base[cs + 0x52] != 0x80 ||
        (im.base[cs + 0x53] != 0xF9 && im.base[cs + 0x53] != 0xFB) ||
        im.base[cs + 0x54] != 0x02 || im.base[cs + 0x55] != 0x75 || im.base[cs + 0x56] != 0x0D)
        AOB_FAIL(T_CULLOPT, "SKIPPED: CullScan type dispatch differs");
    const uint8_t regMod = im.base[cs + 0x53];
    if (im.base[cs + 0x64] == 0x41 && im.base[cs + 0x65] == 0x80 && im.base[cs + 0x66] == regMod &&
        im.base[cs + 0x67] == 0x03 && im.base[cs + 0x68] == 0x74 &&
        im.base[cs + 0x6A] == 0x41 && im.base[cs + 0x6B] == 0x80 && im.base[cs + 0x6C] == regMod &&
        im.base[cs + 0x6D] == 0x01 && im.base[cs + 0x6E] == 0x75) {
        r->cullScanSkipType3 = 1;
    } else if (im.base[cs + 0x64] == 0x41 && im.base[cs + 0x65] == 0x80 && im.base[cs + 0x66] == regMod &&
               im.base[cs + 0x67] == 0x01 && im.base[cs + 0x68] == 0x75) {
        r->cullScanSkipType3 = 0;
    } else {
        AOB_FAIL(T_CULLOPT, "SKIPPED: CullScan type dispatch differs");
    }
    r->cullTrim = ct; r->cullTrimExit = ct + 0x0E;
    r->cullScan = cs; r->cullScanFn = csFn; r->cullScanExit = scanExit;
    r->rva[T_CULLOPT] = ct; r->ok[T_CULLOPT] = true;
    snprintf(r->why[T_CULLOPT], 160, "OK (Trim +0x%X, Scan +0x%X->+0x%X, skip3=%u)", ct, cs, scanExit, r->cullScanSkipType3);
}

static inline void resolve_skinning(const Image& im, Result* r)
{
    if (!r->ok[T_POSE]) AOB_FAIL(T_SKINNING, "SKIPPED: needs pose (calculateBoneModelSpace)");
    uint32_t qm = 0, sl = 0;
    if (!hit_one(P_QS_TO_MAT4, &qm, r->why[T_SKINNING]) || !hit_one(P_SKIN_LOOP, &sl, r->why[T_SKINNING])) return;
    if (pdata_primary(im, qm) != qm || !pdata_primary(im, sl))
        AOB_FAIL(T_SKINNING, "SKIPPED: Skinning target invalid pdata");
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if ((uint64_t)sl + 0x57 > textEnd)
        AOB_FAIL(T_SKINNING, "SKIPPED: SkinLoop extends past .text");
    if (rel32_target(im, sl + 0x46) != r->poseCalcBone || rel32_target(im, sl + 0x52) != qm)
        AOB_FAIL(T_SKINNING, "SKIPPED: Skinning loop calls disagree with CalcBone/QsToMat4");
    uint8_t layout = 0xFF;
    if (im.base[sl + 2] == 0x07) layout = 0;
    else if (im.base[sl + 2] == 0x06) layout = 1;
    else AOB_FAIL(T_SKINNING, "SKIPPED: unrecognized SkinLoop boneIdx register encoding (0x%02X)", im.base[sl + 2]);
    uint32_t patch = 0, offCont = 0;
    if (sl >= im.textRva + 5 && memcmp(im.base + sl - 5, "\xBB\xFF\x0F\x00\x00", 5) == 0) {
        patch = sl - 5; offCont = sl;
    } else if (sl >= im.textRva + 15 &&
               memcmp(im.base + sl - 15, "\xBB\xFF\x0F\x00\x00\x44\x0F\x29\x94\x24\x90\x01\x00\x00\x90", 15) == 0) {
        patch = sl - 15; offCont = sl - 10;
    } else {
        AOB_FAIL(T_SKINNING, "SKIPPED: unrecognized SkinLoop pre-loop mov ebx, 0xFFF");
    }
    uint32_t exitRva = 0;
    for (uint32_t a = sl + 0x150; (uint64_t)a + 11 <= textEnd && a < sl + 0x350; ++a) {
        if (im.base[a] == 0x0F && im.base[a + 1] == 0x85) {
            const uint32_t tgt = (uint32_t)((int64_t)(a + 6) + rd32(im.base + a + 2));
            if (tgt == sl && memcmp(im.base + a + 6, "\x48\x8B\x5C\x24\x20", 5) == 0) {
                exitRva = a + 6;
                break;
            }
        }
    }
    if (!exitRva) AOB_FAIL(T_SKINNING, "SKIPPED: SkinLoop exit not found");
    uint8_t trans = 0;
    for (uint32_t a = sl + 0x100; a + 5 <= exitRva; ++a) {
        if (memcmp(im.base + a, "\x42\x8B\x44\x37\xF0", 5) == 0) { trans = 1; break; }
    }
    r->qsToMat4 = qm; r->skinPatch = patch; r->skinLoopHead = sl; r->skinOffCont = offCont;
    r->skinExit = exitRva; r->skinRegLayout = layout; r->skinTranspose4x3 = trans;
    r->rva[T_SKINNING] = qm; r->ok[T_SKINNING] = true;
    snprintf(r->why[T_SKINNING], 160, "OK (QsToMat4 +0x%X, Loop +0x%X->+0x%X, L%u/T%u)", qm, patch, exitRva, layout, trans);
}

static inline void resolve_gpu_exec(const Image& im, Result* r)
{
    uint32_t rtFn = 0, execFn = 0;
    if (!hit_one(P_GPU_RT_FRAME, &rtFn, r->why[T_GPU_EXEC]) || !hit_one(P_GPU_EXEC_CMD, &execFn, r->why[T_GPU_EXEC])) return;
    if (pdata_primary(im, rtFn) != rtFn || pdata_primary(im, execFn) != execFn)
        AOB_FAIL(T_GPU_EXEC, "SKIPPED: RenderThread_Frame/ExecuteCommands not a function entry");
    if (rel32_target(im, rtFn + 0x10Cu) != execFn)
        AOB_FAIL(T_GPU_EXEC, "SKIPPED: RenderThread_Frame +0x10C does not call ExecuteCommands");
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if ((uint64_t)execFn + 0x600u > textEnd)
        AOB_FAIL(T_GPU_EXEC, "SKIPPED: ExecuteCommands extends past .text");
    const uint32_t dev = rip_target(im, execFn + 0x24u, 3, 7);
    if (!dev || !data_ok(im, dev, 8, true))
        AOB_FAIL(T_GPU_EXEC, "SKIPPED: Device* global 0x%X invalid or not writable", dev);
    static const uint8_t kLoop8[9] = {0x83, 0xBB, 0xAC, 0x17, 0x00, 0x00, 0x00, 0x74, 0x6A};
    static const uint8_t kExit[7]  = {0xC6, 0x83, 0xB0, 0x17, 0x00, 0x00, 0x01};
    static const uint8_t kLoop9[13] = {0x83, 0xBB, 0xAC, 0x17, 0x00, 0x00, 0x00, 0x0F, 0x84, 0x5D, 0xFF, 0xFF, 0xFF};
    if (memcmp(im.base + execFn + 0x4E9u, kLoop8, sizeof(kLoop8)) != 0 ||
        memcmp(im.base + execFn + 0x55Cu, kExit, sizeof(kExit)) != 0 ||
        memcmp(im.base + execFn + 0x5F2u, kLoop9, sizeof(kLoop9)) != 0)
        AOB_FAIL(T_GPU_EXEC, "SKIPPED: ExecuteCommands case 8/9 UAV unbind bytes differ");
    r->gpuRtFrame = rtFn;
    r->gpuExecCmd = execFn;
    r->gpuDevicePtr = dev;
    r->gpuUavLoop8 = execFn + 0x4E9u;
    r->gpuUavLoop9 = execFn + 0x5F2u;
    r->gpuUavExit = execFn + 0x55Cu;
    r->rva[T_GPU_EXEC] = execFn;
    r->ok[T_GPU_EXEC] = true;
    snprintf(r->why[T_GPU_EXEC], 160, "OK (RtFrame +0x%X, ExecCmd +0x%X, dev +0x%X)", rtFn, execFn, dev);
}

static inline void resolve_gpu_query(const Image& im, Result* r)
{
    uint32_t fn = 0;
    if (!hit_one(P_GPU_QUERY_RING, &fn, r->why[T_GPU_QUERY])) return;
    if (pdata_primary(im, fn) != fn)
        AOB_FAIL(T_GPU_QUERY, "SKIPPED: QueryRingPoll is not a function entry");
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if ((uint64_t)fn + 0xD0u > textEnd)
        AOB_FAIL(T_GPU_QUERY, "SKIPPED: QueryRingPoll extends past .text");
    const uint32_t dev = rip_target(im, fn + 0x88u, 3, 7);
    if (!dev || !data_ok(im, dev, 8, true))
        AOB_FAIL(T_GPU_QUERY, "SKIPPED: QueryRingPoll Device* global 0x%X invalid", dev);
    if (r->ok[T_GPU_EXEC] && dev != r->gpuDevicePtr)
        AOB_FAIL(T_GPU_QUERY, "SKIPPED: QueryRingPoll Device* (0x%X) != ExecuteCommands Device* (0x%X)", dev, r->gpuDevicePtr);
    static const uint8_t kCtxLoad[7] = {0x48, 0x8B, 0x88, 0xB0, 0x0A, 0x0E, 0x00};
    static const uint8_t kGetData[6] = {0xFF, 0x90, 0xE8, 0x00, 0x00, 0x00};
    if (memcmp(im.base + fn + 0xAFu, kCtxLoad, sizeof(kCtxLoad)) != 0 ||
        memcmp(im.base + fn + 0xBDu, kGetData, sizeof(kGetData)) != 0)
        AOB_FAIL(T_GPU_QUERY, "SKIPPED: QueryRingPoll context/GetData bytes differ");
    r->gpuQueryRing = fn;
    r->gpuQueryDevPtr = dev;
    r->rva[T_GPU_QUERY] = fn;
    r->ok[T_GPU_QUERY] = true;
    snprintf(r->why[T_GPU_QUERY], 160, "OK (QueryRingPoll +0x%X, dev +0x%X)", fn, dev);
}

static inline void resolve_gpu_batch(const Image& im, Result* r)
{
    if (!r->ok[T_GPU_EXEC]) AOB_FAIL(T_GPU_BATCH, "SKIPPED: needs gpu_exec (ExecuteCommands UAV loop sites)");
    uint32_t fn = 0;
    if (!hit_one(P_GPU_SET_RT, &fn, r->why[T_GPU_BATCH])) return;
    if (pdata_primary(im, fn) != fn)
        AOB_FAIL(T_GPU_BATCH, "SKIPPED: CommandSetRenderTarget is not a function entry");
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if ((uint64_t)fn + 0x5E0u > textEnd)
        AOB_FAIL(T_GPU_BATCH, "SKIPPED: CommandSetRenderTarget extends past .text");
    const uint32_t scis = rel32_target(im, fn + 0x557u);
    if (!scis || pdata_primary(im, scis) != scis)
        AOB_FAIL(T_GPU_BATCH, "SKIPPED: CommandSetScissorRects target 0x%X invalid", scis);
    uint32_t vp = 0;
    if (hit_one(P_GPU_SET_VP, &vp, r->why[T_GPU_BATCH])) {
        if (pdata_primary(im, vp) != vp || rel32_target(im, r->gpuExecCmd + 0x102u) != vp ||
            rel32_target(im, r->gpuExecCmd + 0x133u) != scis)
            AOB_FAIL(T_GPU_BATCH, "SKIPPED: CommandSetViewport/Scissor ExecuteCommands call targets disagree");
    } else {
        return;
    }
    static const uint8_t kOmSetRt[9] = {0x48, 0x8B, 0x01, 0xFF, 0x90, 0x08, 0x01, 0x00, 0x00};
    static const uint8_t kRsSetVp[9] = {0x48, 0x8B, 0x01, 0xFF, 0x90, 0x60, 0x01, 0x00, 0x00};
    if (memcmp(im.base + fn + 0x50Eu, kOmSetRt, sizeof(kOmSetRt)) != 0 ||
        memcmp(im.base + fn + 0x5D4u, kRsSetVp, sizeof(kRsSetVp)) != 0)
        AOB_FAIL(T_GPU_BATCH, "SKIPPED: CommandSetRenderTarget OMSetRT/RSSetVP bytes differ");
    r->gpuSetRt = fn;
    r->gpuSetScissor = scis;
    r->gpuSetVp = vp;
    r->rva[T_GPU_BATCH] = fn;
    r->ok[T_GPU_BATCH] = true;
    snprintf(r->why[T_GPU_BATCH], 160, "OK (SetRT +0x%X, Scissor +0x%X, VP +0x%X)", fn, scis, vp);
}

static inline void resolve_gpu_dlss(const Image& im, Result* r)
{
    uint32_t upd = 0, ini = 0, opt = 0, qcrt = 0, ccb = 0, nini = 0, neval = 0;
    if (!hit_one(P_DLSS_UPDATE, &upd, r->why[T_GPU_DLSS]) ||
        !hit_one(P_DLSS_INIT, &ini, r->why[T_GPU_DLSS]) ||
        !hit_one(P_DLSS_OPT_SET, &opt, r->why[T_GPU_DLSS]) ||
        !hit_one(P_DLSS_QUEUE_CRT, &qcrt, r->why[T_GPU_DLSS]) ||
        !hit_one(P_DLSS_CRT_CB, &ccb, r->why[T_GPU_DLSS]) ||
        !hit_one(P_NGX_INIT, &nini, r->why[T_GPU_DLSS]) ||
        !hit_one(P_NGX_EVAL_EXT, &neval, r->why[T_GPU_DLSS]))
        return;
    const uint32_t all[7] = {upd, ini, opt, qcrt, ccb, nini, neval};
    for (uint32_t fn : all)
        if (pdata_primary(im, fn) != fn)
            AOB_FAIL(T_GPU_DLSS, "SKIPPED: DLSS target +0x%X is not a function entry", fn);
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if ((uint64_t)upd + 0x240u > textEnd || (uint64_t)ini + 0x40u > textEnd ||
        (uint64_t)ccb + 0x20u > textEnd || (uint64_t)nini + 0x20u > textEnd ||
        (uint64_t)neval + 0x20u > textEnd)
        AOB_FAIL(T_GPU_DLSS, "SKIPPED: DLSS target extends past .text");
    if (rel32_target(im, upd + 0x017u) != ini)
        AOB_FAIL(T_GPU_DLSS, "SKIPPED: Dlss_update +0x17 does not call Dlss_init");
    if (rel32_target(im, ini + 0x032u) != nini)
        AOB_FAIL(T_GPU_DLSS, "SKIPPED: Dlss_init +0x32 does not call NGX_Init");
    const uint32_t relFeat = rel32_target(im, upd + 0x238u);
    static const uint8_t kProRel[6] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20};
    if (!relFeat || pdata_primary(im, relFeat) != relFeat || (uint64_t)relFeat + 6u > textEnd ||
        memcmp(im.base + relFeat, kProRel, 6) != 0)
        AOB_FAIL(T_GPU_DLSS, "SKIPPED: Dlss_update +0x238 ReleaseFeature target +0x%X invalid", relFeat);
    static const uint8_t kProUpd[8]   = {0x40, 0x57, 0x41, 0x56, 0x48, 0x83, 0xEC, 0x38};
    static const uint8_t kProNini[5]  = {0x48, 0x89, 0x5C, 0x24, 0x10};
    static const uint8_t kProCcb[5]   = {0x48, 0x89, 0x5C, 0x24, 0x10};
    static const uint8_t kProNeval[5] = {0x48, 0x89, 0x5C, 0x24, 0x08};
    if (memcmp(im.base + upd, kProUpd, sizeof(kProUpd)) != 0 ||
        memcmp(im.base + nini, kProNini, sizeof(kProNini)) != 0 ||
        memcmp(im.base + ccb, kProCcb, sizeof(kProCcb)) != 0 ||
        memcmp(im.base + neval, kProNeval, sizeof(kProNeval)) != 0)
        AOB_FAIL(T_GPU_DLSS, "SKIPPED: DLSS hook prologues differ");
    uint32_t rmPtr = 0, rmPtrHits = 0;
    uint32_t rmMinHOff = 0, rmMinHHits = 0;
    for (uint32_t a = upd; a + 8 <= upd + 0x240u; ++a) {
        if (im.base[a] == 0x4C && im.base[a + 1] == 0x8B && im.base[a + 2] == 0x3D) {
            const uint32_t tgt = rip_target(im, a, 3, 7);
            if (tgt && data_ok(im, tgt, 8, true)) { rmPtr = tgt; ++rmPtrHits; }
        }
        if (im.base[a] == 0x66 && im.base[a + 1] == 0x41 && im.base[a + 2] == 0x89 && im.base[a + 3] == 0x97) {
            uint32_t disp = 0;
            memcpy(&disp, im.base + a + 4, 4);
            if (disp >= 0x400u && disp < 0x2000u) { rmMinHOff = disp; ++rmMinHHits; }
        }
    }
    if (rmPtrHits != 1 || rmMinHHits != 1)
        AOB_FAIL(T_GPU_DLSS, "SKIPPED: Dlss_update RenderManager refs invalid (rmHits=%u minHHits=%u)", rmPtrHits, rmMinHHits);
    r->dlssUpdate = upd;
    r->dlssInit = ini;
    r->dlssOptSet = opt;
    r->dlssQueueCrt = qcrt;
    r->dlssCrtCb = ccb;
    r->dlssReleaseFeat = relFeat;
    r->ngxInit = nini;
    r->ngxEvalExt = neval;
    r->dlssRmPtr = rmPtr;
    r->dlssRmMinHOff = rmMinHOff;
    r->rva[T_GPU_DLSS] = upd;
    r->ok[T_GPU_DLSS] = true;
    snprintf(r->why[T_GPU_DLSS], 160, "OK (Upd +0x%X, NgxInit +0x%X, EvalExt +0x%X, Rm +0x%X/+0x%X)",
             upd, nini, neval, rmPtr, rmMinHOff);
}

static inline void resolve_bonespin(const Image& im, Result* r)
{
    uint32_t fn = 0;
    if (!hit_one(P_BONE_SPIN, &fn, r->why[T_BONESPIN])) return;
    if (pdata_primary(im, fn) != fn)
        AOB_FAIL(T_BONESPIN, "SKIPPED: BoneSpinlock 0x%X is not a function entry", fn);
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if ((uint64_t)fn + 0x5Fu > textEnd)
        AOB_FAIL(T_BONESPIN, "SKIPPED: BoneSpinlock extends past .text");
    static const uint8_t kCmpLimit[6] = {0x81, 0xF9, 0xA0, 0x86, 0x01, 0x00};
    if (memcmp(im.base + fn + 0x20u, kCmpLimit, sizeof(kCmpLimit)) != 0 || im.base[fn + 0x47u] != 0xE8)
        AOB_FAIL(T_BONESPIN, "SKIPPED: BoneSpinlock body bytes differ");
    const uint32_t yt = rel32_target(im, fn + 0x47u);
    static const uint8_t kYieldThunk[5] = {0x33, 0xD2, 0x48, 0xFF, 0x25}; // xor edx, edx; jmp qword ptr [rip+disp32]
    if (!yt || !in_text(im, yt) || (uint64_t)yt + 9u > textEnd ||
        memcmp(im.base + yt, kYieldThunk, sizeof(kYieldThunk)) != 0)
        AOB_FAIL(T_BONESPIN, "SKIPPED: BoneSpinlock yield thunk 0x%X invalid", yt);
    r->boneSpin = fn;
    r->boneSpinYield = yt;
    r->rva[T_BONESPIN] = fn;
    r->ok[T_BONESPIN] = true;
    snprintf(r->why[T_BONESPIN], 160, "OK (spin +0x%X, yield +0x%X)", fn, yt);
}

static inline void resolve_perceptual_bypass(const Image& im, Result* r)
{
    uint32_t site = 0;
    if (!hit_one(P_SHADOW_CS_GPOSE, &site, r->evBypassWhy)) return;
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if ((uint64_t)site + 45u > textEnd) {
        snprintf(r->evBypassWhy, sizeof(r->evBypassWhy), "SKIPPED: SHADOW_CS_GPOSE extends past .text");
        return;
    }
    const uint32_t ef1 = rel32_target(im, site + 0x00u);
    const uint32_t cs  = rel32_target(im, site + 0x0Au);
    const uint32_t ef2 = rel32_target(im, site + 0x13u);
    const uint32_t gp  = rel32_target(im, site + 0x1Fu);
    if (!ef1 || ef1 != ef2 || !in_text(im, ef1 + 7u)) {
        snprintf(r->evBypassWhy, sizeof(r->evBypassWhy), "SKIPPED: get_EventFramework calls disagree (0x%X vs 0x%X)", ef1, ef2);
        return;
    }
    if (im.base[ef1] != 0x48 || im.base[ef1 + 1] != 0x8B || im.base[ef1 + 2] != 0x05 || im.base[ef1 + 7] != 0xC3) {
        snprintf(r->evBypassWhy, sizeof(r->evBypassWhy), "SKIPPED: get_EventFramework body differs at 0x%X", ef1);
        return;
    }
    const uint32_t efPtr = rip_target(im, ef1, 3, 7);
    if (!efPtr || !data_ok(im, efPtr, 8, true)) {
        snprintf(r->evBypassWhy, sizeof(r->evBypassWhy), "SKIPPED: EventFramework* global 0x%X invalid", efPtr);
        return;
    }
    if (!cs || pdata_primary(im, cs) != cs || !gp || pdata_primary(im, gp) != gp) {
        snprintf(r->evBypassWhy, sizeof(r->evBypassWhy), "SKIPPED: IsInCutscene/IsInGPose not function entries (0x%X / 0x%X)", cs, gp);
        return;
    }
    static const uint8_t kCmpGpose[5] = {0x3D, 0x29, 0x01, 0x0B, 0x00}; // cmp eax, 0x000B0129
    bool foundGposeId = false;
    const uint32_t gpEnd = ((uint64_t)gp + 0x30u <= textEnd) ? (gp + 0x30u) : (uint32_t)textEnd;
    for (uint32_t a = gp; a + sizeof(kCmpGpose) <= gpEnd; ++a) {
        if (memcmp(im.base + a, kCmpGpose, sizeof(kCmpGpose)) == 0) {
            foundGposeId = true;
            break;
        }
    }
    if (!foundGposeId) {
        snprintf(r->evBypassWhy, sizeof(r->evBypassWhy), "SKIPPED: GPose handler ID 0x000B0129 missing in 0x%X", gp);
        return;
    }
    r->evGetFramework = ef1;
    r->evFrameworkPtr = efPtr;
    r->evIsInCutscene = cs;
    r->evIsInGPose = gp;
    r->evBypassOk = true;
    snprintf(r->evBypassWhy, sizeof(r->evBypassWhy), "OK (ef +0x%X, cs +0x%X, gp +0x%X)", efPtr, cs, gp);
}

static inline void resolve_gpu_v28(const Image& im, Result* r)
{
    if (!r->evBypassOk) AOB_FAIL(T_GPU_V28, "SKIPPED: auto-bypass unresolved (%s)", r->evBypassWhy);
    uint32_t disp = 0;
    if (!hit_one(P_SHADOW_V28_DISP, &disp, r->why[T_GPU_V28])) return;
    if (pdata_primary(im, disp) != disp)
        AOB_FAIL(T_GPU_V28, "SKIPPED: ShadowView28_Dispatch 0x%X is not a function entry", disp);
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if ((uint64_t)disp + 0xC0u > textEnd)
        AOB_FAIL(T_GPU_V28, "SKIPPED: ShadowView28_Dispatch extends past .text");
    const uint32_t smPtr = rip_target(im, disp + 0x20u, 3, 7);
    if (!smPtr || !data_ok(im, smPtr, 8, true))
        AOB_FAIL(T_GPU_V28, "SKIPPED: ShadowManager* global 0x%X invalid or not writable", smPtr);
    const uint32_t slotFn = rel32_target(im, disp + 0xAFu);
    if (!slotFn || pdata_primary(im, slotFn) != slotFn || (uint64_t)slotFn + 0x90u > textEnd)
        AOB_FAIL(T_GPU_V28, "SKIPPED: ShadowView28_RenderSlot 0x%X invalid", slotFn);
    static const uint8_t kSlotPro[15] = {
        0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C,
        0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18
    };
    if (memcmp(im.base + slotFn, kSlotPro, sizeof(kSlotPro)) != 0)
        AOB_FAIL(T_GPU_V28, "SKIPPED: ShadowView28_RenderSlot prologue differs at 0x%X", slotFn);
    if (im.base[slotFn + 0x45u] != 0x48 || im.base[slotFn + 0x46u] != 0x8B || im.base[slotFn + 0x47u] != 0x0D)
        AOB_FAIL(T_GPU_V28, "SKIPPED: RenderTargetManager load missing at RenderSlot+0x45");
    const uint32_t rtMgr = rip_target(im, slotFn + 0x45u, 3, 7);
    if (!rtMgr || !data_ok(im, rtMgr, 8, true))
        AOB_FAIL(T_GPU_V28, "SKIPPED: RenderTargetManager* global 0x%X invalid", rtMgr);
    if (r->ok[T_GPU_DLSS] && rtMgr != r->dlssRmPtr)
        AOB_FAIL(T_GPU_V28, "SKIPPED: RenderTargetManager* (0x%X) != DLSS RenderManager* (0x%X)", rtMgr, r->dlssRmPtr);
    const uint32_t scanEnd = slotFn + 0x90u;
    uint32_t foundCfg = 0, foundCnt = 0;
    uint8_t foundOff = 0;
    for (uint32_t a = slotFn + 0x4Cu; a + 12u <= scanEnd; ++a) {
        if (im.base[a] == 0x48 && im.base[a + 1] == 0x8B && im.base[a + 2] == 0x05) {
            const uint32_t cfgRva = rip_target(im, a, 3, 7);
            if (!cfgRva || !data_ok(im, cfgRva, 8, true)) continue;
            const uint32_t winEnd = (a + 23u < scanEnd) ? (a + 23u) : scanEnd;
            for (uint32_t b = a + 7u; b + 5u <= winEnd; ++b) {
                if (im.base[b] == 0x44 && im.base[b + 1] == 0x0F &&
                    im.base[b + 2] == 0xB6 && im.base[b + 3] == 0x70) {
                    const uint8_t d8 = im.base[b + 4];
                    if (d8 >= 0x40u && d8 <= 0x80u) {
                        foundCfg = cfgRva;
                        foundOff = d8;
                        ++foundCnt;
                        break;
                    }
                }
            }
        }
    }
    if (foundCnt != 1 || !foundCfg || !foundOff)
        AOB_FAIL(T_GPU_V28, "SKIPPED: shadowConfig/perSlotDsvOff decode failed (cnt=%u)", foundCnt);
    r->v28Dispatch = disp;
    r->v28RenderSlot = slotFn;
    r->v28ShadowMgrPtr = smPtr;
    r->v28RtMgrPtr = rtMgr;
    r->v28ShadowCfgPtr = foundCfg;
    r->v28PerSlotDsvOff = foundOff;
    r->rva[T_GPU_V28] = disp;
    r->ok[T_GPU_V28] = true;
    snprintf(r->why[T_GPU_V28], 160, "OK (SlotFn +0x%X, sm +0x%X, rt +0x%X, cfg +0x%X/+0x%X)",
             slotFn, smPtr, rtMgr, foundCfg, foundOff);
}

static inline void resolve_gpu_csm(const Image& im, Result* r)
{
    if (!r->evBypassOk) {
        snprintf(r->csmWhy, sizeof(r->csmWhy), "SKIPPED: auto-bypass unresolved (%s)", r->evBypassWhy);
        return;
    }
    if (!r->ok[T_GPU_EXEC]) {
        snprintf(r->csmWhy, sizeof(r->csmWhy), "SKIPPED: needs gpu_exec (%s)", r->why[T_GPU_EXEC]);
        return;
    }
    uint32_t vf6 = 0;
    if (!hit_one(P_SHADOW_CSM_VF6, &vf6, r->csmWhy)) return;
    if (pdata_primary(im, vf6) != vf6) {
        snprintf(r->csmWhy, sizeof(r->csmWhy), "SKIPPED: ShadowCsmCamera_Vf6 0x%X is not a function entry", vf6);
        return;
    }
    const uint64_t textEnd = (uint64_t)im.textRva + im.textSize;
    if ((uint64_t)vf6 + 0x1E0u > textEnd) {
        snprintf(r->csmWhy, sizeof(r->csmWhy), "SKIPPED: ShadowCsmCamera_Vf6 extends past .text");
        return;
    }
    static const uint8_t kVf6Pro[11] = {
        0x4C, 0x8B, 0xDC, 0x49, 0x89, 0x5B, 0x18, 0x49, 0x89, 0x73, 0x20
    };
    if (memcmp(im.base + vf6, kVf6Pro, sizeof(kVf6Pro)) != 0) {
        snprintf(r->csmWhy, sizeof(r->csmWhy), "SKIPPED: ShadowCsmCamera_Vf6 prologue differs at 0x%X", vf6);
        return;
    }
    if (im.base[vf6 + 0x1CDu] != 0xE8 || im.base[vf6 + 0x1D2u] != 0xEB || im.base[vf6 + 0x1D3u] != 0x91) {
        snprintf(r->csmWhy, sizeof(r->csmWhy), "SKIPPED: ShadowCsmCamera_Vf6 UpdateConstants tail differs at 0x%X", vf6);
        return;
    }
    const uint32_t upd = rel32_target(im, vf6 + 0x1CDu);
    if (!upd || pdata_primary(im, upd) != upd || (uint64_t)upd + 7u > textEnd) {
        snprintf(r->csmWhy, sizeof(r->csmWhy), "SKIPPED: Camera_Base::UpdateConstants 0x%X invalid", upd);
        return;
    }
    // Bench 0x2681A0 / Retail 0x25F7E0: 40 55 57 48 8D AC 24 (push rbp; push rdi; lea rbp, [rsp+...])
    static const uint8_t kUpdPro[7] = {0x40, 0x55, 0x57, 0x48, 0x8D, 0xAC, 0x24};
    if (memcmp(im.base + upd, kUpdPro, sizeof(kUpdPro)) != 0) {
        snprintf(r->csmWhy, sizeof(r->csmWhy), "SKIPPED: Camera_Base::UpdateConstants prologue differs at 0x%X", upd);
        return;
    }
    r->csmVf6Rva = vf6;
    r->csmUpdateConstRva = upd;
    r->csmOk = true;
    snprintf(r->csmWhy, sizeof(r->csmWhy), "OK (vf6 +0x%X, updateConst +0x%X)", vf6, upd);
}

#undef AOB_FAIL

static inline bool resolve(const uint8_t* base, Result* r)
{
    *r = Result();
    for (int t = 0; t < T_COUNT; ++t) snprintf(r->why[t], sizeof(r->why[t]), "not resolved");
    if (!image_open(base, &r->im)) { for (int t = 0; t < T_COUNT; ++t) snprintf(r->why[t], sizeof(r->why[t]), "not a PE32+ image / no .text"); return false; }
    const Image& im = r->im;
    g_patUsed = 0;
    for (int k = 0; k < P_COUNT; ++k)
        if (!compile(*kSigs[k], &g_pats[k])) { for (int t = 0; t < T_COUNT; ++t) snprintf(r->why[t], sizeof(r->why[t]), "signature %s does not parse", kSigs[k]->name); return false; }
    r->compiled = true;
    LARGE_INTEGER f, c0, c1; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c0);
    scan(im, g_pats, P_COUNT);
    QueryPerformanceCounter(&c1);
    r->scanMs = 1000.0 * (double)(c1.QuadPart - c0.QuadPart) / (double)f.QuadPart;
    for (int k = 0; k < P_COUNT; ++k) r->patHits[k] = g_pats[k].nhits;

    resolve_sst2(base, im, r);
    resolve_icm(im, r);
    resolve_posttick(im, r);
    resolve_q40(im, r);
    resolve_q32k(im, r);
    resolve_q32c(im, r);
    resolve_occl(im, r);
    resolve_prep(im, r);
    resolve_pcb(im, r);
    resolve_raysphere(im, r);
    resolve_pose(im, r);
    resolve_cmd_sort(im, r);
    resolve_raytri(im, r);
    resolve_alloc(im, r);
    resolve_pt_skip(im, r);
    resolve_chainwake(im, r);
    resolve_staging(im, r);
    resolve_frustum(im, r);
    resolve_cullopt(im, r);
    resolve_skinning(im, r);
    resolve_gpu_exec(im, r);
    resolve_gpu_query(im, r);
    resolve_gpu_batch(im, r);
    resolve_gpu_dlss(im, r);
    resolve_bonespin(im, r);
    resolve_perceptual_bypass(im, r);
    resolve_gpu_v28(im, r);
    resolve_gpu_csm(im, r);
    return r->resolved() == T_COUNT;
}

} // namespace aob
