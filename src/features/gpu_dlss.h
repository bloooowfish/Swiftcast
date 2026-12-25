// features/gpu_dlss.h - Native NVIDIA NGX DLSS bridge (OTA/Stock/Custom DLL, Preset, Scale, DRS Lock, optional RCAS).
// Standalone subsystem (like dxgi.h): NOT in SWIFTCAST_FEATURES; zero static imports outside KERNEL32/USER32/GDI32.
#pragma once
#include <math.h>
#include "gpu_dlss_rcas.h"

namespace dlss_bridge {

enum DllSource : int { SRC_OTA = 0, SRC_STOCK = 1, SRC_CUSTOM = 2, SRC_COUNT = 3 };
enum ScaleMode : int {
    MODE_GAME = 0,
    MODE_DLAA = 1,
    MODE_ULTRAQ = 2,
    MODE_QUALITY = 3,
    MODE_BALANCED = 4,
    MODE_PERF = 5,
    MODE_UPERF = 6,
    MODE_CUSTOM = 7,
    MODE_COUNT = 8
};
static const int kPresetVals[7] = {0, 3, 5, 10, 11, 12, 13};
static inline int preset_to_idx(int p)
{
    for (int i = 0; i < 7; ++i) if (kPresetVals[i] == p) return i;
    return 0;
}
static inline const wchar_t* preset_label(int p)
{
    switch (p) {
    case 3:  return L"C";
    case 5:  return L"E";
    case 10: return L"J";
    case 11: return L"K";
    case 12: return L"L";
    case 13: return L"M";
    default: return L"Auto";
    }
}
static inline const char* preset_label_a(int p)
{
    switch (p) {
    case 3:  return "C";
    case 5:  return "E";
    case 10: return "J";
    case 11: return "K";
    case 12: return "L";
    case 13: return "M";
    default: return "Auto";
    }
}
static inline const char* src_name_a(int s)
{
    switch (s) {
    case SRC_OTA:    return "OTA";
    case SRC_STOCK:  return "Stock";
    case SRC_CUSTOM: return "Custom";
    default:         return "Unknown";
    }
}

struct DlssCfgBlock {
    uint32_t outW, outH;
    uint32_t renderW, renderH;
    uint32_t minW, minH;
    uint32_t maxW, maxH;
    uint32_t perfQuality;
    uint32_t preset;
    float    sharpness;
};
static_assert(sizeof(DlssCfgBlock) == 0x2C, "DlssCfgBlock size");

struct DlssObj {
    uint8_t      pad0[0xA0];
    DlssCfgBlock desired;         // +0xA0
    DlssCfgBlock active;          // +0xCC
    uint8_t      evalPayload[0x60]; // +0xF8..+0x157
    void*        ngxParams;       // +0x158
    void*        ngxHandle;       // +0x160
    void*        texIn;           // +0x168
    void*        texPostDst;      // +0x170
    void*        texOut;          // +0x178
    uint8_t      customScaleMode; // +0x180
    uint8_t      flags;           // +0x181 (0x01=init, 0x02=created, 0x10=pending, 0x20=queued)
};
static_assert(offsetof(DlssObj, desired) == 0xA0, "DlssObj desired offset");
static_assert(offsetof(DlssObj, active) == 0xCC, "DlssObj active offset");
static_assert(offsetof(DlssObj, ngxParams) == 0x158, "DlssObj ngxParams offset");
static_assert(offsetof(DlssObj, ngxHandle) == 0x160, "DlssObj ngxHandle offset");
static_assert(offsetof(DlssObj, flags) == 0x181, "DlssObj flags offset");

struct DlssOptOut {
    uint32_t optW, optH;
    uint32_t minW, minH;
    uint32_t maxW, maxH;
    float    sharpness;
};
static_assert(sizeof(DlssOptOut) == 0x1C, "DlssOptOut size");

struct NgxPathListInfo {
    const wchar_t* const* Path;
    uint32_t              Length;
    uint32_t              Pad;
};
struct NgxLoggingInfo {
    void*   LoggingCallback;
    int32_t MinimumLoggingLevel;
    bool    DisableOtherLoggingSinks;
    uint8_t Pad[3];
};
struct NgxFeatureCommonInfo {
    NgxPathListInfo PathListInfo;
    void*           InternalData;
    NgxLoggingInfo  LoggingInfo;
};
static_assert(sizeof(NgxFeatureCommonInfo) == 40, "NgxFeatureCommonInfo size");

struct NgxD3D11DlssEvalParams {
    ID3D11Resource* pInColor;               // +0x00
    ID3D11Resource* pInOutput;              // +0x08
    float           InSharpness;            // +0x10
    uint32_t        pad0;                   // +0x14
    ID3D11Resource* pInDepth;               // +0x18
    ID3D11Resource* pInMotionVectors;       // +0x20
    float           InJitterOffsetX;        // +0x28
    float           InJitterOffsetY;        // +0x2C
    uint32_t        InRenderSubrectW;       // +0x30
    uint32_t        InRenderSubrectH;       // +0x34
    int32_t         InReset;                // +0x38
    float           InMVScaleX;             // +0x3C
    float           InMVScaleY;             // +0x40
};
static_assert(offsetof(NgxD3D11DlssEvalParams, pInOutput) == 0x08, "pInOutput offset");
static_assert(offsetof(NgxD3D11DlssEvalParams, pInMotionVectors) == 0x20, "pInMotionVectors offset");
static_assert(offsetof(NgxD3D11DlssEvalParams, InMVScaleX) == 0x3C, "InMVScaleX offset");
static_assert(offsetof(NgxD3D11DlssEvalParams, InMVScaleY) == 0x40, "InMVScaleY offset");

static inline bool ngx_ok(uint32_t r) { return (r & 0xFFF00000u) != 0xBAD00000u; }

static inline uint32_t align2(uint32_t v)
{
    if (v < 2u) return 2u;
    return (v + 1u) & ~1u;
}

static inline uint32_t clamp_u32(uint32_t v, uint32_t lo, uint32_t hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

// ---------------------------------------------------------------- Pure kernel32 x64 PE check & VS_FIXEDFILEINFO parser
static bool is_valid_x64_pe_file(const wchar_t* path, uint64_t* outFileSize = nullptr)
{
    if (outFileSize) *outFileSize = 0;
    if (!path || !path[0]) return false;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER fsz = {};
    if (!GetFileSizeEx(h, &fsz) || fsz.QuadPart < 0x100) { CloseHandle(h); return false; }
    uint8_t hdr[0x1000];
    DWORD rd = 0;
    const DWORD toRead = fsz.QuadPart < (LONGLONG)sizeof(hdr) ? (DWORD)fsz.QuadPart : (DWORD)sizeof(hdr);
    const BOOL okRead = ReadFile(h, hdr, toRead, &rd, nullptr);
    CloseHandle(h);
    if (!okRead || rd < sizeof(IMAGE_DOS_HEADER)) return false;
    const auto* dos = (const IMAGE_DOS_HEADER*)hdr;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < (LONG)sizeof(IMAGE_DOS_HEADER)) return false;
    if ((uint64_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > rd) return false;
    const auto* nt = (const IMAGE_NT_HEADERS64*)(hdr + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        return false;
    if (outFileSize) *outFileSize = (uint64_t)fsz.QuadPart;
    return true;
}

static inline char ascii_lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static inline wchar_t wch_lower(wchar_t c)
{
    return (c >= L'A' && c <= L'Z') ? (wchar_t)(c + (L'a' - L'A')) : c;
}

static bool contains_ascii_ci(const char* hay, size_t hayLen, const char* needle)
{
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = 0;
    while (needle[nlen]) ++nlen;
    if (hayLen < nlen) return false;
    for (size_t i = 0; i + nlen <= hayLen; ++i) {
        size_t j = 0;
        while (j < nlen && ascii_lower(hay[i + j]) == ascii_lower(needle[j])) ++j;
        if (j == nlen) return true;
    }
    return false;
}

static bool contains_utf16_ci(const wchar_t* hay, size_t hayLen, const wchar_t* needle)
{
    if (!hay || !needle || !needle[0]) return false;
    size_t nlen = 0;
    while (needle[nlen]) ++nlen;
    if (hayLen < nlen) return false;
    for (size_t i = 0; i + nlen <= hayLen; ++i) {
        size_t j = 0;
        while (j < nlen && wch_lower(hay[i + j]) == wch_lower(needle[j])) ++j;
        if (j == nlen) return true;
    }
    return false;
}

static bool pe_read_at(HANDLE h, uint64_t offset, uint64_t fileSize, void* out, DWORD len)
{
    if (!out || offset > fileSize || len > fileSize - offset) return false;
    LARGE_INTEGER pos = {};
    pos.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(h, pos, nullptr, FILE_BEGIN)) return false;
    DWORD rd = 0;
    return ReadFile(h, out, len, &rd, nullptr) && rd == len;
}

static bool pe_rva_to_off(const IMAGE_SECTION_HEADER* secs, uint16_t nsec, uint32_t rva, uint32_t* outOff)
{
    if (!outOff) return false;
    for (uint16_t i = 0; i < nsec; ++i) {
        const uint32_t va = secs[i].VirtualAddress;
        const uint32_t span = secs[i].Misc.VirtualSize > secs[i].SizeOfRawData
                            ? secs[i].Misc.VirtualSize : secs[i].SizeOfRawData;
        if (rva >= va && rva - va < span) {
            const uint32_t delta = rva - va;
            if (delta >= secs[i].SizeOfRawData) return false;
            *outOff = secs[i].PointerToRawData + delta;
            return true;
        }
    }
    return false;
}

// Pure CreateFileW + ReadFile RT_VERSION blob reader (zero LoadLibrary calls; safe under DllMain loader lock).
static bool pe_read_rt_version_blob(const wchar_t* path, uint8_t* outBuf, DWORD cap, DWORD* outLen)
{
    if (outLen) *outLen = 0;
    if (!path || !path[0] || !outBuf || cap == 0) return false;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = false;
    LARGE_INTEGER fszLi = {};
    if (GetFileSizeEx(h, &fszLi) && fszLi.QuadPart >= 0x100) {
        const uint64_t fsz = (uint64_t)fszLi.QuadPart;
        IMAGE_DOS_HEADER dos = {};
        IMAGE_NT_HEADERS64 nt = {};
        if (pe_read_at(h, 0, fsz, &dos, sizeof(dos)) &&
            dos.e_magic == IMAGE_DOS_SIGNATURE &&
            dos.e_lfanew >= (LONG)sizeof(IMAGE_DOS_HEADER) &&
            pe_read_at(h, (uint64_t)dos.e_lfanew, fsz, &nt, sizeof(nt)) &&
            nt.Signature == IMAGE_NT_SIGNATURE &&
            nt.FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
            nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
            nt.OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_RESOURCE) {
            const uint32_t rsrcRva = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE].VirtualAddress;
            const uint32_t rsrcSize = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE].Size;
            const uint16_t nsec = nt.FileHeader.NumberOfSections <= 64 ? nt.FileHeader.NumberOfSections : 64;
            uint32_t rsrcBase = 0;
            IMAGE_SECTION_HEADER secs[64] = {};
            const uint64_t secOff = (uint64_t)dos.e_lfanew + 4u + sizeof(IMAGE_FILE_HEADER) + nt.FileHeader.SizeOfOptionalHeader;
            if (rsrcRva != 0 && rsrcSize >= sizeof(IMAGE_RESOURCE_DIRECTORY) && nsec > 0 &&
                pe_read_at(h, secOff, fsz, secs, (DWORD)(nsec * sizeof(IMAGE_SECTION_HEADER))) &&
                pe_rva_to_off(secs, nsec, rsrcRva, &rsrcBase)) {
                auto read_dir = [&](uint32_t relOff, IMAGE_RESOURCE_DIRECTORY* d) -> bool {
                    return relOff <= rsrcSize && rsrcSize - relOff >= sizeof(IMAGE_RESOURCE_DIRECTORY) &&
                           pe_read_at(h, (uint64_t)rsrcBase + relOff, fsz, d, sizeof(*d));
                };
                auto read_ent = [&](uint32_t dirRel, uint32_t idx, IMAGE_RESOURCE_DIRECTORY_ENTRY* e) -> bool {
                    const uint64_t rel = (uint64_t)dirRel + sizeof(IMAGE_RESOURCE_DIRECTORY) + (uint64_t)idx * sizeof(IMAGE_RESOURCE_DIRECTORY_ENTRY);
                    return rel <= rsrcSize && rsrcSize - rel >= sizeof(IMAGE_RESOURCE_DIRECTORY_ENTRY) &&
                           pe_read_at(h, (uint64_t)rsrcBase + rel, fsz, e, sizeof(*e));
                };
                IMAGE_RESOURCE_DIRECTORY d0 = {};
                if (read_dir(0, &d0)) {
                    uint32_t n0 = (uint32_t)d0.NumberOfNamedEntries + (uint32_t)d0.NumberOfIdEntries;
                    if (n0 > 256u) n0 = 256u;
                    uint32_t off1 = 0;
                    bool have1 = false;
                    for (uint32_t i = 0; i < n0; ++i) {
                        IMAGE_RESOURCE_DIRECTORY_ENTRY e = {};
                        if (!read_ent(0, i, &e)) break;
                        if ((e.Name & 0x80000000u) == 0 && e.Id == 16u && (e.OffsetToData & 0x80000000u) != 0) {
                            off1 = e.OffsetToData & 0x7FFFFFFFu;
                            have1 = true;
                            break;
                        }
                    }
                    IMAGE_RESOURCE_DIRECTORY d1 = {};
                    if (have1 && read_dir(off1, &d1)) {
                        uint32_t n1 = (uint32_t)d1.NumberOfNamedEntries + (uint32_t)d1.NumberOfIdEntries;
                        if (n1 > 256u) n1 = 256u;
                        uint32_t off2 = 0;
                        bool have2 = false;
                        for (uint32_t i = 0; i < n1; ++i) {
                            IMAGE_RESOURCE_DIRECTORY_ENTRY e = {};
                            if (!read_ent(off1, i, &e)) break;
                            if ((e.OffsetToData & 0x80000000u) != 0) {
                                if (!have2) { off2 = e.OffsetToData & 0x7FFFFFFFu; have2 = true; }
                                if ((e.Name & 0x80000000u) == 0 && e.Id == 1u) {
                                    off2 = e.OffsetToData & 0x7FFFFFFFu;
                                    break;
                                }
                            }
                        }
                        IMAGE_RESOURCE_DIRECTORY d2 = {};
                        if (have2 && read_dir(off2, &d2)) {
                            uint32_t n2 = (uint32_t)d2.NumberOfNamedEntries + (uint32_t)d2.NumberOfIdEntries;
                            if (n2 > 256u) n2 = 256u;
                            for (uint32_t i = 0; i < n2; ++i) {
                                IMAGE_RESOURCE_DIRECTORY_ENTRY e = {};
                                if (!read_ent(off2, i, &e)) break;
                                if ((e.OffsetToData & 0x80000000u) == 0) {
                                    const uint32_t deRel = e.OffsetToData;
                                    IMAGE_RESOURCE_DATA_ENTRY de = {};
                                    uint32_t blobOff = 0;
                                    if (deRel <= rsrcSize && rsrcSize - deRel >= sizeof(de) &&
                                        pe_read_at(h, (uint64_t)rsrcBase + deRel, fsz, &de, sizeof(de)) &&
                                        de.Size > 0 && de.OffsetToData != 0 &&
                                        pe_rva_to_off(secs, nsec, de.OffsetToData, &blobOff)) {
                                        const DWORD toRead = de.Size < cap ? de.Size : cap;
                                        if (pe_read_at(h, blobOff, fsz, outBuf, toRead)) {
                                            if (outLen) *outLen = toRead;
                                            ok = true;
                                        }
                                    }
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    CloseHandle(h);
    return ok;
}

static bool read_pe_version(const wchar_t* path, uint16_t ver[4])
{
    ver[0] = ver[1] = ver[2] = ver[3] = 0;
    uint8_t blob[8192];
    DWORD sz = 0;
    if (!pe_read_rt_version_blob(path, blob, sizeof(blob), &sz) || sz < sizeof(VS_FIXEDFILEINFO))
        return false;
    for (DWORD i = 0; i + sizeof(VS_FIXEDFILEINFO) <= sz; i += 2) {
        uint32_t sig = 0;
        memcpy(&sig, blob + i, 4);
        if (sig == 0xFEEF04BDu) {
            VS_FIXEDFILEINFO ffi;
            memcpy(&ffi, blob + i, sizeof(ffi));
            ver[0] = (uint16_t)(ffi.dwFileVersionMS >> 16);
            ver[1] = (uint16_t)(ffi.dwFileVersionMS & 0xFFFFu);
            ver[2] = (uint16_t)(ffi.dwFileVersionLS >> 16);
            ver[3] = (uint16_t)(ffi.dwFileVersionLS & 0xFFFFu);
            return true;
        }
    }
    return false;
}

static int cmp_ver(const uint16_t a[4], const uint16_t b[4])
{
    for (int i = 0; i < 4; ++i) {
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    }
    return 0;
}

// ---------------------------------------------------------------- NVIDIA Driver OTA / DriverStore locator & stager
typedef LONG(WINAPI* PFN_RegOpenKeyExW)(HKEY, LPCWSTR, DWORD, REGSAM, PHKEY);
typedef LONG(WINAPI* PFN_RegQueryValueExW)(HKEY, LPCWSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LONG(WINAPI* PFN_RegCloseKey)(HKEY);

static bool query_ngx_driver_dir(wchar_t* out, size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = 0;
    wchar_t sysDir[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (!n || n > MAX_PATH - 16) return false;
    wcscat_s(sysDir, L"\\advapi32.dll");
    HMODULE adv = LoadLibraryW(sysDir);
    if (!adv) return false;
    auto pOpen = (PFN_RegOpenKeyExW)GetProcAddress(adv, "RegOpenKeyExW");
    auto pQuery = (PFN_RegQueryValueExW)GetProcAddress(adv, "RegQueryValueExW");
    auto pClose = (PFN_RegCloseKey)GetProcAddress(adv, "RegCloseKey");
    bool ok = false;
    if (pOpen && pQuery && pClose) {
        HKEY hk = nullptr;
        if (pOpen(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\nvlddmkm\\NGXCore", 0, KEY_READ, &hk) == ERROR_SUCCESS) {
            DWORD type = 0, bytes = (DWORD)(cap * sizeof(wchar_t));
            if (pQuery(hk, L"NGXPath", nullptr, &type, (LPBYTE)out, &bytes) == ERROR_SUCCESS &&
                (type == REG_SZ || type == REG_EXPAND_SZ) && out[0]) {
                out[cap - 1] = 0;
                ok = true;
            }
            pClose(hk);
        }
    }
    FreeLibrary(adv);
    return ok;
}

static bool find_best_ota_in_root(const wchar_t* modelsDir, wchar_t* outPath, size_t cap, uint16_t outVer[4])
{
    outVer[0] = outVer[1] = outVer[2] = outVer[3] = 0;
    if (outPath && cap > 0) outPath[0] = 0;
    if (!modelsDir || !modelsDir[0]) return false;

    wchar_t pat[MAX_PATH];
    if (_snwprintf_s(pat, _countof(pat), _TRUNCATE, L"%s\\*", modelsDir) <= 0) return false;
    WIN32_FIND_DATAW fd = {};
    HANDLE hf = FindFirstFileW(pat, &fd);
    if (hf == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    wchar_t bestPath[MAX_PATH] = {};
    uint16_t bestVer[4] = {};
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        wchar_t cand[MAX_PATH];
        if (_snwprintf_s(cand, _countof(cand), _TRUNCATE, L"%s\\%s\\files\\160_E658700.bin", modelsDir, fd.cFileName) <= 0) continue;
        if (!path_is_file(cand)) continue;
        uint16_t v[4] = {};
        if (!read_pe_version(cand, v)) continue;
        if (v[0] < 3) continue;
        if (!found || cmp_ver(v, bestVer) > 0) {
            found = true;
            memcpy(bestVer, v, sizeof(bestVer));
            wcscpy_s(bestPath, cand);
        }
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);

    if (found) {
        if (outPath && cap > 0) wcsncpy_s(outPath, cap, bestPath, _TRUNCATE);
        memcpy(outVer, bestVer, sizeof(bestVer));
    }
    return found;
}

static bool find_best_ota(wchar_t* outPath, size_t cap, uint16_t outVer[4])
{
    if (find_best_ota_in_root(L"C:\\ProgramData\\NVIDIA\\NGX\\models\\dlss\\versions", outPath, cap, outVer))
        return true;
    wchar_t drvDir[MAX_PATH] = {};
    if (query_ngx_driver_dir(drvDir, _countof(drvDir))) {
        wchar_t cand[MAX_PATH];
        if (_snwprintf_s(cand, _countof(cand), _TRUNCATE, L"%s\\nvngx_dlss.dll", drvDir) > 0 && path_is_file(cand)) {
            uint16_t v[4] = {};
            if (read_pe_version(cand, v) && v[0] >= 3) {
                if (outPath && cap > 0) wcsncpy_s(outPath, cap, cand, _TRUNCATE);
                memcpy(outVer, v, sizeof(v));
                return true;
            }
        }
    }
    return false;
}

static bool stage_dll(const wchar_t* srcPath, const wchar_t* cacheDir, wchar_t* outDir, size_t outCap)
{
    if (!srcPath || !srcPath[0] || !cacheDir || !cacheDir[0] || !outDir || outCap == 0) return false;
    outDir[0] = 0;
    uint64_t srcSize = 0;
    if (!is_valid_x64_pe_file(srcPath, &srcSize)) return false;
    uint16_t srcVer[4] = {};
    if (!read_pe_version(srcPath, srcVer)) return false;
    if (!ensure_dir_recursive(cacheDir)) return false;

    wchar_t dstPath[MAX_PATH];
    if (_snwprintf_s(dstPath, _countof(dstPath), _TRUNCATE, L"%s\\nvngx_dlss.dll", cacheDir) <= 0) return false;

    bool needCopy = true;
    uint64_t dstSize = 0;
    if (is_valid_x64_pe_file(dstPath, &dstSize) && dstSize == srcSize) {
        uint16_t dstVer[4] = {};
        if (read_pe_version(dstPath, dstVer) && cmp_ver(dstVer, srcVer) == 0)
            needCopy = false;
    }
    if (needCopy) {
        if (!CopyFileW(srcPath, dstPath, FALSE)) {
            // If locked by another running instance with the exact same DLL size and version, reuse it
            uint16_t lockedVer[4] = {};
            if (!is_valid_x64_pe_file(dstPath, &dstSize) || dstSize != srcSize ||
                !read_pe_version(dstPath, lockedVer) || cmp_ver(lockedVer, srcVer) != 0)
                return false;
        } else {
            clear_readonly_attr(dstPath);
        }
    }
    wcsncpy_s(outDir, outCap, cacheDir, _TRUNCATE);
    return true;
}

// ---------------------------------------------------------------- OptiScaler conflict detection (PE-verified)
static bool pe_export_name_is_optiscaler(const wchar_t* path)
{
    if (!path || !path[0]) return false;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool hit = false;
    LARGE_INTEGER fszLi = {};
    if (GetFileSizeEx(h, &fszLi) && fszLi.QuadPart >= 0x100) {
        const uint64_t fsz = (uint64_t)fszLi.QuadPart;
        IMAGE_DOS_HEADER dos = {};
        IMAGE_NT_HEADERS64 nt = {};
        if (pe_read_at(h, 0, fsz, &dos, sizeof(dos)) &&
            dos.e_magic == IMAGE_DOS_SIGNATURE &&
            dos.e_lfanew >= (LONG)sizeof(IMAGE_DOS_HEADER) &&
            pe_read_at(h, (uint64_t)dos.e_lfanew, fsz, &nt, sizeof(nt)) &&
            nt.Signature == IMAGE_NT_SIGNATURE &&
            nt.FileHeader.Machine == IMAGE_FILE_MACHINE_AMD64 &&
            nt.OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
            nt.OptionalHeader.NumberOfRvaAndSizes > IMAGE_DIRECTORY_ENTRY_EXPORT) {
            const uint32_t expRva = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
            const uint16_t nsec = nt.FileHeader.NumberOfSections <= 64 ? nt.FileHeader.NumberOfSections : 64;
            if (expRva != 0 && nsec > 0) {
                IMAGE_SECTION_HEADER secs[64] = {};
                const uint64_t secOff = (uint64_t)dos.e_lfanew + 4u + sizeof(IMAGE_FILE_HEADER) + nt.FileHeader.SizeOfOptionalHeader;
                uint32_t expOff = 0;
                IMAGE_EXPORT_DIRECTORY expDir = {};
                uint32_t nameOff = 0;
                if (pe_read_at(h, secOff, fsz, secs, (DWORD)(nsec * sizeof(IMAGE_SECTION_HEADER))) &&
                    pe_rva_to_off(secs, nsec, expRva, &expOff) &&
                    pe_read_at(h, expOff, fsz, &expDir, sizeof(expDir)) &&
                    expDir.Name != 0 &&
                    pe_rva_to_off(secs, nsec, expDir.Name, &nameOff) &&
                    (uint64_t)nameOff < fsz) {
                    const uint64_t avail = fsz - (uint64_t)nameOff;
                    const DWORD toRead = avail < 64u ? (DWORD)avail : 64u;
                    char dllName[64] = {};
                    if (toRead > 0 && pe_read_at(h, nameOff, fsz, dllName, toRead)) {
                        size_t len = 0;
                        while (len < toRead && dllName[len] != '\0') ++len;
                        hit = contains_ascii_ci(dllName, len, "optiscaler");
                    }
                }
            }
        }
    }
    CloseHandle(h);
    return hit;
}

static bool pe_version_res_is_optiscaler(const wchar_t* path)
{
    uint8_t blob[8192];
    DWORD sz = 0;
    if (!pe_read_rt_version_blob(path, blob, sizeof(blob), &sz) || sz < 20u)
        return false;
    return contains_utf16_ci((const wchar_t*)blob, (size_t)(sz / 2u), L"optiscaler");
}

static bool pe_is_optiscaler_file(const wchar_t* path)
{
    return pe_export_name_is_optiscaler(path) || pe_version_res_is_optiscaler(path);
}

static const wchar_t* const kOptiProxyNames[] = {
    L"winmm.dll", L"dxgi.dll", L"dbghelp.dll", L"nvngx.dll",
    L"d3d12.dll", L"winhttp.dll", L"wininet.dll", L"version.dll",
    L"OptiScaler.dll", L"OptiScaler.asi"
};

static bool is_system_dll_module(HMODULE hm)
{
    if (!hm) return true;
    wchar_t modPath[MAX_PATH] = {}, sysDir[MAX_PATH] = {}, wowDir[MAX_PATH] = {};
    const DWORD ml = GetModuleFileNameW(hm, modPath, MAX_PATH);
    if (ml == 0 || ml >= MAX_PATH) return true;
    const UINT sl = GetSystemDirectoryW(sysDir, MAX_PATH);
    if (sl > 0 && sl < MAX_PATH && _wcsnicmp(modPath, sysDir, sl) == 0) return true;
    const UINT wl = GetSystemWow64DirectoryW(wowDir, MAX_PATH);
    if (wl > 0 && wl < MAX_PATH && _wcsnicmp(modPath, wowDir, wl) == 0) return true;
    return false;
}

static bool detect_optiscaler_in_dir(const wchar_t* gameDir, wchar_t* reason, size_t cap)
{
    if (reason && cap > 0) reason[0] = 0;
    if (!gameDir || !gameDir[0]) return false;
    wchar_t selfPath[MAX_PATH] = {};
    if (g_self) {
        const DWORD sl = GetModuleFileNameW(g_self, selfPath, MAX_PATH);
        if (sl == 0 || sl >= MAX_PATH) selfPath[0] = 0;
    }
    for (const wchar_t* prx : kOptiProxyNames) {
        wchar_t p[MAX_PATH];
        if (_snwprintf_s(p, _countof(p), _TRUNCATE, L"%s\\%s", gameDir, prx) > 0 &&
            path_is_file(p) &&
            !(selfPath[0] && _wcsicmp(p, selfPath) == 0) &&
            pe_is_optiscaler_file(p)) {
            if (reason && cap > 0) _snwprintf_s(reason, cap, _TRUNCATE, L"%s (OptiScaler)", prx);
            return true;
        }
    }
    return false;
}

static bool detect_optiscaler(wchar_t* reason, size_t cap)
{
    if (reason && cap > 0) reason[0] = 0;
    for (const wchar_t* prx : kOptiProxyNames) {
        HMODULE hm = GetModuleHandleW(prx);
        if (hm && hm != (HMODULE)g_self && !is_system_dll_module(hm)) {
            wchar_t modPath[MAX_PATH] = {};
            const DWORD ml = GetModuleFileNameW(hm, modPath, MAX_PATH);
            if (ml > 0 && ml < MAX_PATH && pe_is_optiscaler_file(modPath)) {
                if (reason && cap > 0) _snwprintf_s(reason, cap, _TRUNCATE, L"%s (loaded OptiScaler)", prx);
                return true;
            }
        }
    }
    wchar_t exeDir[MAX_PATH] = {};
    const DWORD n = GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        wchar_t* s = wcsrchr(exeDir, L'\\');
        if (s) *s = 0;
    } else {
        exeDir[0] = 0;
    }
    return detect_optiscaler_in_dir(exeDir, reason, cap);
}

// ---------------------------------------------------------------- Version-safe preset clamp
static int clamp_preset(int wantPreset, const uint16_t ver[4], bool* outClamped = nullptr)
{
    bool valid = false;
    for (int v : kPresetVals) if (v == wantPreset) { valid = true; break; }
    int p = valid ? wantPreset : 0;
    bool clamped = (!valid && wantPreset != 0);
    if (ver && ver[0] > 0) {
        if (ver[0] < 310) {
            if (ver[0] > 3 || (ver[0] == 3 && ver[1] >= 7)) {
                if (p >= 10) { p = 5; clamped = true; }   // 3.7+ supports E, not J/K/L/M
            } else {
                if (p == 5 || p >= 10) { p = 0; clamped = true; } // 3.5.10 stock: Auto or C only
            }
        } else if (ver[0] == 310 && ver[1] < 5) {
            if (p == 13) { p = 11; clamped = true; }      // Preset M requires 310.5+
        }
    }
    if (outClamped) *outClamped = clamped;
    return p;
}

// ---------------------------------------------------------------- Runtime state & telemetry
struct Runtime {
    // Live desired controls (written by UI/config, read by hooks)
    std::atomic<int> overrideOn{0};
    std::atomic<int> dllSource{SRC_OTA};
    std::atomic<int> mode{MODE_GAME};
    std::atomic<int> customScale{75};
    std::atomic<int> preset{11};
    std::atomic<int> drsLock{1};
    std::atomic<int> rcasOn{0};
    std::atomic<int> rcasSharpPct{20};
    std::atomic<int> rcasMotionPct{0};
    SRWLOCK          pathLock = SRWLOCK_INIT;
    wchar_t          customDllPath[MAX_PATH] = {};

    // Startup snapshot (for DLL source restart-required check)
    int     startupOverrideOn = 0;
    int     startupDllSource = SRC_OTA;
    wchar_t startupCustomDll[MAX_PATH] = {};

    // Live status / telemetry
    std::atomic<bool>     resolved{false};
    std::atomic<bool>     installed{false};
    std::atomic<bool>     conflictOptiScaler{false};
    std::atomic<bool>     ngxInited{false};
    std::atomic<bool>     featureCreated{false};
    std::atomic<uint32_t> initResult{0};
    std::atomic<long long> evalFrames{0};
    std::atomic<long long> recreates{0};
    std::atomic<long long> rcasDispatches{0};

    std::atomic<uint32_t> outW{0}, outH{0}, renderW{0}, renderH{0};
    std::atomic<uint32_t> evalInW{0}, evalInH{0};
    std::atomic<int>      activePreset{0};
    std::atomic<int>      requestedPreset{0};
    std::atomic<int>      activePq{5};
    std::atomic<bool>     presetClamped{false};
    std::atomic<bool>     fallbackAutoPreset{false};
    std::atomic<int>      loadedSourceKind{0}; // 0=pending, 1=OTA, 2=Stock, 3=Custom
    uint16_t              loadedVer[4] = {};
    uint16_t              otaVer[4] = {};
    bool                  otaFound = false;
    std::atomic<bool>     otaScanned{false};
    SRWLOCK               otaScanLock = SRWLOCK_INIT;
    wchar_t               loadedDllPath[MAX_PATH] = {};
    wchar_t               conflictReason[96] = {};
    SRWLOCK               statusLock = SRWLOCK_INIT;

    // Optimal settings cache keyed by outW x outH
    uint32_t   cacheOutW = 0, cacheOutH = 0;
    bool       optValid[6] = {};
    DlssOptOut optTbl[6] = {};
};

static Runtime g_dlss;

static void get_custom_dll(wchar_t* out, size_t cap)
{
    if (!out || cap == 0) return;
    AcquireSRWLockShared(&g_dlss.pathLock);
    wcsncpy_s(out, cap, g_dlss.customDllPath, _TRUNCATE);
    ReleaseSRWLockShared(&g_dlss.pathLock);
}

static void set_custom_dll(const wchar_t* path)
{
    AcquireSRWLockExclusive(&g_dlss.pathLock);
    wcsncpy_s(g_dlss.customDllPath, _countof(g_dlss.customDllPath), path ? path : L"", _TRUNCATE);
    ReleaseSRWLockExclusive(&g_dlss.pathLock);
}

static bool needs_dll_restart()
{
    const int curOv = g_dlss.overrideOn.load(std::memory_order_relaxed);
    const int curSrc = g_dlss.dllSource.load(std::memory_order_relaxed);
    const int loaded = g_dlss.loadedSourceKind.load(std::memory_order_relaxed);
    if (loaded == 0) return false; // NGX not initialized yet, no restart needed!
    const int wantKind = (curOv == 0 || curSrc == SRC_STOCK) ? 2 : (curSrc == SRC_CUSTOM ? 3 : 1);
    if (loaded != wantKind) return true;
    if (curOv && curSrc == SRC_CUSTOM) {
        AcquireSRWLockShared(&g_dlss.pathLock);
        const bool diff = _wcsicmp(g_dlss.customDllPath, g_dlss.startupCustomDll) != 0;
        ReleaseSRWLockShared(&g_dlss.pathLock);
        if (diff) return true;
    }
    return false;
}

static void load_from_cfg()
{
    g_dlss.overrideOn.store(g_cfg.dlssOverride ? 1 : 0, std::memory_order_relaxed);
    g_dlss.dllSource.store(g_cfg.dlssDllSource, std::memory_order_relaxed);
    g_dlss.mode.store(g_cfg.dlssMode, std::memory_order_relaxed);
    g_dlss.customScale.store(g_cfg.dlssCustomScale, std::memory_order_relaxed);
    g_dlss.preset.store(g_cfg.dlssPreset, std::memory_order_relaxed);
    g_dlss.drsLock.store(g_cfg.dlssDrsLock ? 1 : 0, std::memory_order_relaxed);
    g_dlss.rcasOn.store(g_cfg.dlssRcas ? 1 : 0, std::memory_order_relaxed);
    g_dlss.rcasSharpPct.store(g_cfg.dlssRcasSharpness, std::memory_order_relaxed);
    g_dlss.rcasMotionPct.store(g_cfg.dlssRcasMotion, std::memory_order_relaxed);
    g_dlss.fallbackAutoPreset.store(false, std::memory_order_release);

    AcquireSRWLockExclusive(&g_dlss.pathLock);
    wcsncpy_s(g_dlss.customDllPath, _countof(g_dlss.customDllPath), g_cfg.dlssCustomDll, _TRUNCATE);
    wcsncpy_s(g_dlss.startupCustomDll, _countof(g_dlss.startupCustomDll), g_cfg.dlssCustomDll, _TRUNCATE);
    ReleaseSRWLockExclusive(&g_dlss.pathLock);

    g_dlss.startupOverrideOn = g_cfg.dlssOverride ? 1 : 0;
    g_dlss.startupDllSource = g_cfg.dlssDllSource;
}

// ---------------------------------------------------------------- Hook pointers
typedef uint8_t  (*PFN_DlssUpdate)(DlssObj*, const uint32_t*, uint8_t);
typedef uint8_t  (*PFN_DlssOptSet)(DlssObj*, const uint32_t*, int, DlssOptOut*);
typedef void     (*PFN_DlssReleaseFeat)(DlssObj*);
typedef uint8_t  (*PFN_DlssCrtCb)(void*);
typedef uint32_t (*PFN_NgxInit)(uint64_t, const wchar_t*, ID3D11Device*, const NgxFeatureCommonInfo*, int);
typedef uint32_t (*PFN_NgxEvalExt)(ID3D11DeviceContext*, void*, void*, const NgxD3D11DlssEvalParams*);

static HookDef kHookDlssUpdate = {"Dlss_update",  0, 8, -1, 0, aob::P_DLSS_UPDATE,  -1};
static HookDef kHookDlssCrtCb  = {"Dlss_crt_cb",  0, 5, -1, 0, aob::P_DLSS_CRT_CB,  -1};
static HookDef kHookNgxInit    = {"NGX_Init",     0, 5, -1, 0, aob::P_NGX_INIT,     -1};
static HookDef kHookNgxEvalExt = {"NGX_EvalExt",  0, 5, -1, 0, aob::P_NGX_EVAL_EXT, -1};

static PFN_DlssUpdate      o_DlssUpdate = nullptr;
static PFN_DlssOptSet      o_DlssOptSet = nullptr;
static PFN_DlssReleaseFeat o_DlssReleaseFeat = nullptr;
static PFN_DlssCrtCb       o_DlssCrtCb = nullptr;
static PFN_NgxInit         o_NgxInit = nullptr;
static PFN_NgxEvalExt      o_NgxEvalExt = nullptr;
static uint8_t**           g_rmPtrGlobal = nullptr;
static uint32_t            g_rmMinHOff = 0;

static void trigger_render_target_resize(uint32_t wantRenderH)
{
    if (!g_rmPtrGlobal || g_rmMinHOff < 0x100u || wantRenderH < 64u || wantRenderH > 8192u) return;
    uint8_t* rm = *g_rmPtrGlobal;
    if (!rm) return;
    *(uint16_t*)(rm + g_rmMinHOff - 4u) = (uint16_t)wantRenderH; // curRenderH (Retail +0x702 / Bench +0x712)
    *(uint8_t*)(rm + g_rmMinHOff + 2u)  = 1u;                    // resizeFlag (Retail +0x708 / Bench +0x718)
}

// ---------------------------------------------------------------- Resolution computation helper (shared by hook & selftest)
static void compute_override_cfg(DlssObj* self, const uint32_t outDims[2], const DlssCfgBlock& stockDesired,
                                 int mode, int customScale, int wantPreset, bool drsLock,
                                 const uint16_t loadedVer[4], DlssCfgBlock* outCfg, bool* outClamped)
{
    const uint32_t ow = outDims[0] ? outDims[0] : stockDesired.outW;
    const uint32_t oh = outDims[1] ? outDims[1] : stockDesired.outH;
    DlssCfgBlock cfg = stockDesired;
    cfg.outW = ow;
    cfg.outH = oh;

    auto ensure_opt_cache = [&]() {
        if (!self || !o_DlssOptSet || (g_dlss.cacheOutW == ow && g_dlss.cacheOutH == oh)) return;
        g_dlss.cacheOutW = ow;
        g_dlss.cacheOutH = oh;
        for (int pq = 0; pq < 6; ++pq) {
            if (pq == 4) { g_dlss.optValid[pq] = false; continue; } // never use deprecated UltraQuality PQ=4
            DlssOptOut oo = {};
            g_dlss.optValid[pq] = (o_DlssOptSet(self, outDims, pq, &oo) != 0 && oo.optW > 0 && oo.optH > 0);
            g_dlss.optTbl[pq] = oo;
        }
    };

    // D-FIX2: match FF14 Upscaler_2DB7D0 exact integer truncation (renderH * outW) / outH (no align2 on W)
    auto upscaler_w = [&](uint32_t h) -> uint32_t {
        if (oh == 0 || h >= oh) return ow;
        return clamp_u32((uint32_t)(((uint64_t)h * (uint64_t)ow) / (uint64_t)oh), 64u, ow);
    };

    auto apply_scaled = [&](float frac, int pq) {
        if (frac < 0.33f) frac = 0.33f;
        if (frac > 1.0f) frac = 1.0f;
        const uint32_t rh = clamp_u32(align2((uint32_t)lroundf((float)oh * frac)), 64u, oh);
        const uint32_t rw = upscaler_w(rh);
        cfg.renderW = rw; cfg.renderH = rh;
        cfg.minW = rw;    cfg.minH = rh;
        cfg.maxW = rw;    cfg.maxH = rh;
        cfg.perfQuality = (uint32_t)pq;
    };

    auto nearest_pq = [](int pct) -> int {
        if (pct >= 90) return 5; // DLAA
        if (pct >= 62) return 2; // Quality
        if (pct >= 55) return 1; // Balanced
        if (pct >= 42) return 0; // Performance
        return 3;                // UltraPerformance
    };

    switch (mode) {
    case MODE_GAME:
        // Keep game's mode, render res, and PQ; only apply DRS lock + preset override below
        break;
    case MODE_DLAA:
        cfg.renderW = ow; cfg.renderH = oh;
        cfg.minW = ow;    cfg.minH = oh;
        cfg.maxW = ow;    cfg.maxH = oh;
        cfg.perfQuality = 5;
        break;
    case MODE_ULTRAQ:
        apply_scaled(1.0f / 1.3f, 2); // ~76.92%, PQ=2 (Quality)
        break;
    case MODE_QUALITY:
    case MODE_BALANCED:
    case MODE_PERF:
    case MODE_UPERF: {
        const int pq = (mode == MODE_QUALITY) ? 2 : (mode == MODE_BALANCED) ? 1 : (mode == MODE_PERF) ? 0 : 3;
        ensure_opt_cache();
        if (g_dlss.optValid[pq]) {
            const DlssOptOut& oo = g_dlss.optTbl[pq];
            cfg.renderW = oo.optW; cfg.renderH = oo.optH;
            cfg.minW = oo.minW;    cfg.minH = oo.minH;
            cfg.maxW = oo.maxW;    cfg.maxH = oo.maxH;
            cfg.perfQuality = (uint32_t)pq;
        } else {
            const float f = (pq == 2) ? (1.0f / 1.5f) : (pq == 1) ? (1.0f / 1.7f) : (pq == 0) ? 0.5f : (1.0f / 3.0f);
            apply_scaled(f, pq);
        }
        break;
    }
    case MODE_CUSTOM: {
        const int pct = customScale < 33 ? 33 : (customScale > 100 ? 100 : customScale);
        apply_scaled((float)pct / 100.0f, nearest_pq(pct));
        break;
    }
    default:
        break;
    }

    if (ow > 0 && oh > 0) {
        cfg.renderW = upscaler_w(cfg.renderH);
    }
    if (drsLock) {
        cfg.minW = cfg.renderW; cfg.minH = cfg.renderH;
        cfg.maxW = cfg.renderW; cfg.maxH = cfg.renderH;
    } else {
        if (ow > 0 && oh > 0) {
            cfg.minW = upscaler_w(cfg.minH);
            cfg.maxW = upscaler_w(cfg.maxH);
        }
        if (cfg.minW > cfg.renderW || cfg.minH > cfg.renderH || cfg.maxW < cfg.renderW || cfg.maxH < cfg.renderH) {
            cfg.minW = cfg.renderW; cfg.minH = cfg.renderH;
            cfg.maxW = cfg.renderW; cfg.maxH = cfg.renderH;
        }
    }

    bool clamped = false;
    cfg.preset = (uint32_t)clamp_preset(wantPreset, loadedVer, &clamped);
    cfg.sharpness = 0.0f; // NGX built-in sharpness deprecated in DLSS 2.5.1+; use optional RCAS
    if (outClamped) *outClamped = clamped;
    *outCfg = cfg;
}

// ---------------------------------------------------------------- Hooks
static void publish_active_telemetry(const DlssObj* self, int reqPreset, bool clamped)
{
    g_dlss.outW.store(self->active.outW, std::memory_order_relaxed);
    g_dlss.outH.store(self->active.outH, std::memory_order_relaxed);
    g_dlss.renderW.store(self->active.renderW, std::memory_order_relaxed);
    g_dlss.renderH.store(self->active.renderH, std::memory_order_relaxed);
    g_dlss.activePreset.store((int)self->active.preset, std::memory_order_relaxed);
    g_dlss.requestedPreset.store(reqPreset, std::memory_order_relaxed);
    g_dlss.activePq.store((int)self->active.perfQuality, std::memory_order_relaxed);
    g_dlss.presetClamped.store(clamped, std::memory_order_relaxed);
    g_dlss.featureCreated.store((self->flags & 0x02u) != 0, std::memory_order_relaxed);
}

static bool resolve_loaded_dlss_module(const wchar_t* stagedDir, int attemptedKind,
                                       wchar_t* outPath, size_t outCap,
                                       uint16_t outVer[4], int* outKind)
{
    if (outPath && outCap > 0) outPath[0] = 0;
    if (outVer) outVer[0] = outVer[1] = outVer[2] = outVer[3] = 0;
    if (outKind) *outKind = 2; // Stock

    wchar_t cleanDir[MAX_PATH] = {};
    wchar_t modPath[MAX_PATH] = {};
    if (stagedDir && stagedDir[0]) {
        wcsncpy_s(cleanDir, _countof(cleanDir), stagedDir, _TRUNCATE);
        strip_trailing_slashes(cleanDir);
        wchar_t stagedDll[MAX_PATH] = {};
        if (_snwprintf_s(stagedDll, _countof(stagedDll), _TRUNCATE, L"%s\\nvngx_dlss.dll", cleanDir) > 0) {
            HMODULE hmStaged = GetModuleHandleW(stagedDll);
            if (!hmStaged) {
                wchar_t fullStaged[MAX_PATH] = {};
                const DWORD fl = GetFullPathNameW(stagedDll, MAX_PATH, fullStaged, nullptr);
                if (fl > 0 && fl < MAX_PATH) hmStaged = GetModuleHandleW(fullStaged);
            }
            if (hmStaged && GetModuleFileNameW(hmStaged, modPath, MAX_PATH) > 0) {
                if (outVer) read_pe_version(modPath, outVer);
                if (outPath && outCap > 0) wcsncpy_s(outPath, outCap, modPath, _TRUNCATE);
                if (outKind) *outKind = attemptedKind;
                return true;
            }
        }
    }

    HMODULE hm = GetModuleHandleW(L"nvngx_dlss.dll");
    if (hm && GetModuleFileNameW(hm, modPath, MAX_PATH) > 0) {
        if (outVer) read_pe_version(modPath, outVer);
        if (outPath && outCap > 0) wcsncpy_s(outPath, outCap, modPath, _TRUNCATE);
        int kind = 2;
        if (cleanDir[0]) {
            const size_t dirLen = wcslen(cleanDir);
            if (_wcsnicmp(modPath, cleanDir, dirLen) == 0 &&
                (modPath[dirLen] == L'\\' || modPath[dirLen] == L'/'))
                kind = attemptedKind;
        }
        if (outKind) *outKind = kind;
        return true;
    }
    return false;
}

static void ensure_ota_scanned()
{
    if (g_dlss.otaScanned.load(std::memory_order_acquire)) return;
    AcquireSRWLockExclusive(&g_dlss.otaScanLock);
    if (!g_dlss.otaScanned.load(std::memory_order_relaxed)) {
        wchar_t otaPath[MAX_PATH] = {};
        uint16_t otaVer[4] = {};
        if (find_best_ota(otaPath, _countof(otaPath), otaVer)) {
            AcquireSRWLockExclusive(&g_dlss.statusLock);
            memcpy(g_dlss.otaVer, otaVer, sizeof(otaVer));
            g_dlss.otaFound = true;
            ReleaseSRWLockExclusive(&g_dlss.statusLock);
            logf("dlss: detected Driver OTA %u.%u.%u.%u", otaVer[0], otaVer[1], otaVer[2], otaVer[3]);
        }
        g_dlss.otaScanned.store(true, std::memory_order_release);
    }
    ReleaseSRWLockExclusive(&g_dlss.otaScanLock);
}

static uint32_t hk_NgxInit(uint64_t appId, const wchar_t* dataPath, ID3D11Device* dev,
                           const NgxFeatureCommonInfo* inInfo, int sdkVer)
{
    ensure_ota_scanned();
    const int ov = g_dlss.overrideOn.load(std::memory_order_relaxed);
    const int src = g_dlss.dllSource.load(std::memory_order_relaxed);
    const NgxFeatureCommonInfo* useInfo = inInfo;
    NgxFeatureCommonInfo fci = {};
    wchar_t srcFile[MAX_PATH] = {};
    wchar_t stagedDir[MAX_PATH] = {};
    const wchar_t* pathPtrs[1] = {stagedDir};
    int attemptedKind = 2; // Stock

    if (ov != 0 && src != SRC_STOCK) {
        wchar_t cacheDir[MAX_PATH] = {};
        if (g_cfg.dataDir[0])
            _snwprintf_s(cacheDir, _countof(cacheDir), _TRUNCATE, L"%s\\dlss_cache", g_cfg.dataDir);
        bool haveSrc = false;
        if (src == SRC_CUSTOM) {
            get_custom_dll(srcFile, _countof(srcFile));
            haveSrc = srcFile[0] && path_is_file(srcFile);
            if (!haveSrc) logf("dlss: custom DLL missing, falling back to stock");
            else attemptedKind = 3;
        } else {
            uint16_t ovVer[4] = {};
            haveSrc = find_best_ota(srcFile, _countof(srcFile), ovVer);
            if (!haveSrc) logf("dlss: no Driver OTA DLSS found, falling back to stock");
            else attemptedKind = 1;
        }
        if (haveSrc && cacheDir[0] && stage_dll(srcFile, cacheDir, stagedDir, _countof(stagedDir))) {
            if (inInfo) fci = *inInfo;
            fci.PathListInfo.Path = pathPtrs;
            fci.PathListInfo.Length = 1;
            useInfo = &fci;
            char srcU8[MAX_PATH * 3], dirU8[MAX_PATH * 3];
            utf8_from_wide(srcFile, srcU8, sizeof(srcU8));
            utf8_from_wide(stagedDir, dirU8, sizeof(dirU8));
            logf("dlss: redirecting NGX snippet (%s) source=%s staged=%s", src_name_a(src), srcU8, dirU8);
        } else if (haveSrc) {
            logf("dlss: failed to stage DLL into cache, falling back to stock");
            attemptedKind = 2;
        }
    }

    const uint32_t res = o_NgxInit(appId, dataPath, dev, useInfo, sdkVer);
    g_dlss.initResult.store(res, std::memory_order_relaxed);
    g_dlss.ngxInited.store(ngx_ok(res), std::memory_order_relaxed);

    wchar_t modPath[MAX_PATH] = {};
    uint16_t ver[4] = {};
    int actualKind = 2;
    resolve_loaded_dlss_module(stagedDir, attemptedKind, modPath, _countof(modPath), ver, &actualKind);
    if (actualKind == 3 && srcFile[0]) {
        AcquireSRWLockExclusive(&g_dlss.pathLock);
        wcsncpy_s(g_dlss.startupCustomDll, _countof(g_dlss.startupCustomDll), srcFile, _TRUNCATE);
        ReleaseSRWLockExclusive(&g_dlss.pathLock);
    }
    AcquireSRWLockExclusive(&g_dlss.statusLock);
    memcpy(g_dlss.loadedVer, ver, sizeof(ver));
    wcscpy_s(g_dlss.loadedDllPath, modPath);
    ReleaseSRWLockExclusive(&g_dlss.statusLock);
    g_dlss.loadedSourceKind.store(actualKind, std::memory_order_release);

    char pU8[MAX_PATH * 3];
    utf8_from_wide(modPath, pU8, sizeof(pU8));
    logf("dlss: NGX_Init res=0x%08X loaded=%s ver=%u.%u.%u.%u (%s)",
         res, pU8, ver[0], ver[1], ver[2], ver[3],
         actualKind == 1 ? "OTA" : actualKind == 3 ? "Custom" : "Stock");
    return res;
}

static void hk_DlssReleaseFeat(DlssObj* self)
{
    gpu_dlss_rcas_release();
    if (o_DlssReleaseFeat) o_DlssReleaseFeat(self);
}

static uint8_t hk_DlssUpdate(DlssObj* self, const uint32_t* outDims, uint8_t arg3)
{
    if (!self || !outDims) return o_DlssUpdate(self, outDims, arg3);
    const uint32_t prevRenderH = self->active.renderH;
    const uint32_t prevMinH = self->active.minH;
    const uint32_t prevMaxH = self->active.maxH;
    if (g_dlss.overrideOn.load(std::memory_order_relaxed) == 0) {
        const uint8_t ok = o_DlssUpdate(self, outDims, arg3);
        if (ok) {
            if (arg3 != 0 &&
                (self->active.renderH != prevRenderH || self->active.minH != prevMinH || self->active.maxH != prevMaxH)) {
                trigger_render_target_resize(self->active.renderH);
            }
            publish_active_telemetry(self, (int)self->active.preset, false);
        }
        return ok;
    }

    // Temporarily mask bit 0x10 so stock UpdateSettings refreshes optimal table and stock desired
    // WITHOUT falsely releasing/recreating against our overridden active block.
    const bool hadPending = (self->flags & 0x10u) != 0;
    self->flags |= 0x10u;
    const uint8_t ok = o_DlssUpdate(self, outDims, arg3);
    if (!hadPending) self->flags &= (uint8_t)~0x10u;
    if (!ok) return 0;

    uint16_t ver[4] = {};
    AcquireSRWLockShared(&g_dlss.statusLock);
    memcpy(ver, g_dlss.loadedVer, sizeof(ver));
    ReleaseSRWLockShared(&g_dlss.statusLock);

    const int mode = g_dlss.mode.load(std::memory_order_relaxed);
    const int customScale = g_dlss.customScale.load(std::memory_order_relaxed);
    const int wantPreset = g_dlss.preset.load(std::memory_order_relaxed);
    const int effPreset = g_dlss.fallbackAutoPreset.load(std::memory_order_acquire) ? 0 : wantPreset;
    const bool drsLock = g_dlss.drsLock.load(std::memory_order_relaxed) != 0;
    bool clamped = false;
    DlssCfgBlock want = {};
    compute_override_cfg(self, outDims, self->desired, mode, customScale, effPreset, drsLock, ver, &want, &clamped);
    if (effPreset != wantPreset) clamped = true;
    self->desired = want;

    bool recreated = false;
    if ((self->flags & 0x30u) == 0 && memcmp(&self->active, &self->desired, 0x2C) != 0) {
        gpu_dlss_rcas_release();
        if (o_DlssReleaseFeat) o_DlssReleaseFeat(self);
        self->flags = (uint8_t)((self->flags & ~0x20u) | 0x10u);
        self->active = self->desired;
        recreated = true;
        g_dlss.recreates.fetch_add(1, std::memory_order_relaxed);
        logf("dlss: recreate %ux%u -> %ux%u (min %ux%u max %ux%u) pq=%u preset=%s%s",
             want.renderW, want.renderH, want.outW, want.outH,
             want.minW, want.minH, want.maxW, want.maxH,
             want.perfQuality, preset_label_a((int)want.preset),
             clamped ? " (clamped)" : "");
    } else if (hadPending) {
        self->active = self->desired;
    }
    if ((recreated || hadPending) && arg3 != 0 &&
        (want.renderH != prevRenderH || want.minH != prevMinH || want.maxH != prevMaxH)) {
        trigger_render_target_resize(want.renderH);
    }
    publish_active_telemetry(self, wantPreset, clamped);
    return 1;
}

static uint8_t hk_DlssCrtCb(void* arg)
{
    // Snapshot arg fields BEFORE calling o_DlssCrtCb: the stock callback frees arg (0x28 B) on both success & failure.
    uint32_t v[5] = {};
    DlssObj* obj = nullptr;
    const bool hasArg = (arg != nullptr);
    if (hasArg) {
        memcpy(v, arg, sizeof(v));
        obj = *(DlssObj* const*)((const uint8_t*)arg + 0x20);
    }
    const uint8_t ok = o_DlssCrtCb(arg);
    if (hasArg) {
        const bool created = obj && ((obj->flags & 0x02u) != 0);
        const int actPreset = obj ? (int)obj->active.preset : 0;
        g_dlss.featureCreated.store(created, std::memory_order_relaxed);
        logf("dlss: CreateFeature %ux%u -> %ux%u pq=%u preset=%s ok=%d",
             v[0], v[1], v[2], v[3], v[4], obj ? preset_label_a(actPreset) : "?", created ? 1 : 0);
        if (!created && obj && g_dlss.overrideOn.load(std::memory_order_relaxed) != 0 &&
            actPreset != 0 && !g_dlss.fallbackAutoPreset.exchange(true, std::memory_order_acq_rel)) {
            obj->active.outW = 0xFFFFFFFFu;
            logf("dlss: CreateFeature failed with preset=%s; falling back to Auto preset",
                 preset_label_a(actPreset));
        }
    }
    return ok;
}

static uint32_t hk_NgxEvalExt(ID3D11DeviceContext* ctx, void* handle, void* params,
                              const NgxD3D11DlssEvalParams* evalParams)
{
    if (evalParams) {
        g_dlss.evalInW.store(evalParams->InRenderSubrectW, std::memory_order_relaxed);
        g_dlss.evalInH.store(evalParams->InRenderSubrectH, std::memory_order_relaxed);
    }
    const uint32_t res = o_NgxEvalExt(ctx, handle, params, evalParams);
    if (ngx_ok(res)) {
        g_dlss.evalFrames.fetch_add(1, std::memory_order_relaxed);
        const bool wantRcas = (g_dlss.overrideOn.load(std::memory_order_relaxed) != 0) &&
                              (g_dlss.rcasOn.load(std::memory_order_relaxed) != 0);
        if (wantRcas && ctx && evalParams && evalParams->pInOutput) {
            const float sh = (float)g_dlss.rcasSharpPct.load(std::memory_order_relaxed) / 100.0f;
            const float mb = (float)g_dlss.rcasMotionPct.load(std::memory_order_relaxed) / 100.0f;
            DXGI_FORMAT rawFmt = DXGI_FORMAT_UNKNOWN, typedFmt = DXGI_FORMAT_UNKNOWN;
            uint32_t rW = 0, rH = 0;
            if (gpu_dlss_rcas_apply(ctx, evalParams->pInOutput, evalParams->pInMotionVectors,
                                    sh, mb, evalParams->InMVScaleX, evalParams->InMVScaleY,
                                    &rawFmt, &typedFmt, &rW, &rH)) {
                g_dlss.rcasDispatches.fetch_add(1, std::memory_order_relaxed);
                if (rawFmt != DXGI_FORMAT_UNKNOWN) {
                    logf("dlss: RCAS target %ux%u fmt=%u (typed=%u)", rW, rH, (unsigned)rawFmt, (unsigned)typedFmt);
                }
            }
        } else if (gpu_dlss_rcas_has_resources()) {
            gpu_dlss_rcas_release();
        }
    }
    return res;
}

} // namespace dlss_bridge

// ---------------------------------------------------------------- Public lifecycle hooks (called by swiftcast.cpp / aob_bind.h)
static void gpu_dlss_bind(const aob::Result& r)
{
    dlss_bridge::g_dlss.resolved.store(r.ok[aob::T_GPU_DLSS], std::memory_order_relaxed);
    if (!r.ok[aob::T_GPU_DLSS]) {
        dlss_bridge::kHookDlssUpdate.rva = 0;
        dlss_bridge::kHookDlssCrtCb.rva = 0;
        dlss_bridge::kHookNgxInit.rva = 0;
        dlss_bridge::kHookNgxEvalExt.rva = 0;
        return;
    }
    dlss_bridge::kHookDlssUpdate.rva = r.dlssUpdate;
    dlss_bridge::kHookDlssCrtCb.rva = r.dlssCrtCb;
    dlss_bridge::kHookNgxInit.rva = r.ngxInit;
    dlss_bridge::kHookNgxEvalExt.rva = r.ngxEvalExt;
}

static void gpu_dlss_install(uint8_t* base)
{
    dlss_bridge::load_from_cfg();
    // Driver OTA scan is deferred to ui::thread_main / hk_NgxInit (never LoadLibrary/disk-enum under DllMain loader lock).
    wchar_t reason[96] = {};
    if (dlss_bridge::detect_optiscaler(reason, _countof(reason))) {
        AcquireSRWLockExclusive(&dlss_bridge::g_dlss.statusLock);
        wcscpy_s(dlss_bridge::g_dlss.conflictReason, reason);
        ReleaseSRWLockExclusive(&dlss_bridge::g_dlss.statusLock);
        dlss_bridge::g_dlss.conflictOptiScaler.store(true, std::memory_order_release);
        char rU8[192];
        utf8_from_wide(reason, rU8, sizeof(rU8));
        logf("dlss: OptiScaler conflict detected (%s) - yielding cleanly", rU8);
        return;
    }
    if (!g_res.ok[aob::T_GPU_DLSS]) {
        logf("dlss: AOB target unresolved - hooks skipped");
        return;
    }
    HookDef* const hooks[4] = {
        &dlss_bridge::kHookDlssUpdate,
        &dlss_bridge::kHookDlssCrtCb,
        &dlss_bridge::kHookNgxInit,
        &dlss_bridge::kHookNgxEvalExt,
    };
    void* const detours[4] = {
        (void*)&dlss_bridge::hk_DlssUpdate,
        (void*)&dlss_bridge::hk_DlssCrtCb,
        (void*)&dlss_bridge::hk_NgxInit,
        (void*)&dlss_bridge::hk_NgxEvalExt,
    };
    for (int i = 0; i < 4; ++i) {
        if (!prologue_ok(base, *hooks[i])) {
            logf("dlss: hook %s prologue check failed - bridge aborted", hooks[i]->name);
            return;
        }
    }
    uint8_t origBytes[4][16] = {};
    for (int i = 0; i < 4; ++i) memcpy(origBytes[i], base + hooks[i]->rva, hooks[i]->steal);

    dlss_bridge::g_rmPtrGlobal = g_res.dlssRmPtr ? (uint8_t**)(base + g_res.dlssRmPtr) : nullptr;
    dlss_bridge::g_rmMinHOff = g_res.dlssRmMinHOff;
    dlss_bridge::o_DlssOptSet = (dlss_bridge::PFN_DlssOptSet)(base + g_res.dlssOptSet);
    dlss_bridge::o_DlssReleaseFeat = (dlss_bridge::PFN_DlssReleaseFeat)(base + g_res.dlssReleaseFeat);

    void* tramps[4] = {};
    int installedCount = 0;
    bool allOk = true;
    for (int i = 0; i < 4; ++i) {
        tramps[i] = install_hook(base, *hooks[i], detours[i]);
        if (!tramps[i]) { allOk = false; break; }
        ++installedCount;
    }
    if (!allOk) {
        for (int j = installedCount - 1; j >= 0; --j)
            patch_code(base + hooks[j]->rva, origBytes[j], hooks[j]->steal);
        dlss_bridge::o_DlssUpdate = nullptr;
        dlss_bridge::o_DlssCrtCb = nullptr;
        dlss_bridge::o_NgxInit = nullptr;
        dlss_bridge::o_NgxEvalExt = nullptr;
        dlss_bridge::o_DlssOptSet = nullptr;
        dlss_bridge::o_DlssReleaseFeat = nullptr;
        dlss_bridge::g_rmPtrGlobal = nullptr;
        dlss_bridge::g_rmMinHOff = 0;
        dlss_bridge::g_dlss.installed.store(false, std::memory_order_release);
        logf("dlss: bridge install rolled back (%d/4 patched before failure)", installedCount);
        return;
    }
    dlss_bridge::o_DlssUpdate = (dlss_bridge::PFN_DlssUpdate)tramps[0];
    dlss_bridge::o_DlssCrtCb  = (dlss_bridge::PFN_DlssCrtCb)tramps[1];
    dlss_bridge::o_NgxInit    = (dlss_bridge::PFN_NgxInit)tramps[2];
    dlss_bridge::o_NgxEvalExt = (dlss_bridge::PFN_NgxEvalExt)tramps[3];
    // Optional safe hook on Dlss_ReleaseFeature so cached RCAS views release before NVIDIA destroys output/MV textures.
    if (g_res.dlssReleaseFeat) {
        static const uint8_t kRelPro[6] = {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20};
        uint8_t* relTgt = base + g_res.dlssReleaseFeat;
        if (memcmp(relTgt, kRelPro, 6) == 0) {
            uint8_t* relTramp = stub_alloc(base, 64);
            if (relTramp) {
                memcpy(relTramp, relTgt, 6);
                write_abs_jmp(relTramp + 6, relTgt + 6);
                size_t ro = 20;
                while (((uintptr_t)(relTramp + ro + 6)) & 7) relTramp[ro++] = 0xCC;
                uint8_t* relRelay = relTramp + ro;
                write_abs_jmp(relRelay, (void*)&dlss_bridge::hk_DlssReleaseFeat);
                int32_t d = 0;
                if (rel32(relTgt + 5, relRelay, &d)) {
                    uint8_t p[6] = {0xE9, 0, 0, 0, 0, 0xCC};
                    memcpy(p + 1, &d, 4);
                    FlushInstructionCache(GetCurrentProcess(), relTramp, ro + 14);
                    if (patch_code(relTgt, p, 6)) {
                        dlss_bridge::o_DlssReleaseFeat = (dlss_bridge::PFN_DlssReleaseFeat)relTramp;
                        logf("dlss: hooked Dlss_ReleaseFeature (+0x%X) for cached RCAS view release", g_res.dlssReleaseFeat);
                    }
                }
            }
        }
    }
    dlss_bridge::g_dlss.installed.store(true, std::memory_order_release);
    logf("dlss: bridge installed (override=%d src=%s mode=%d scale=%d%% preset=%s drsLock=%d rcas=%d sharp=%d motion=%d)",
         g_cfg.dlssOverride, dlss_bridge::src_name_a(g_cfg.dlssDllSource),
         g_cfg.dlssMode, g_cfg.dlssCustomScale, dlss_bridge::preset_label_a(g_cfg.dlssPreset),
         g_cfg.dlssDrsLock, g_cfg.dlssRcas, g_cfg.dlssRcasSharpness, g_cfg.dlssRcasMotion);
}

static void gpu_dlss_shutdown()
{
    gpu_dlss_rcas_shutdown();
}
