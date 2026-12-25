// core/hook_engine.h - feature registry, x64 inline hook / near-relay / switch stub engine, and runtime switching.
#pragma once

// ------------------------------------------------------------------------------------------------
// AOB resolution metadata & feature registry (aob.h).
// ------------------------------------------------------------------------------------------------
static aob::Result g_res;
static inline bool feat_resolved(int f)
{
    return f >= 0 && f < F_COUNT && g_res.ok[kFeat[f].target]
        && (kFeat[f].depTarget == aob::T_COUNT || g_res.ok[kFeat[f].depTarget]);
}
// Known builds, used for the log / UI label only (never to gate anything).
static const uint32_t kBenchTimeDateStamp = 0x6B06A7AFu, kBenchSizeOfImage = 0x3946000u;     // EVERCOLD BENCH 2026-11-25
static const uint32_t kRetailTimeDateStamp = 0x6B05C702u, kRetailSizeOfImage = 0x3822000u;   // retail client 2026-11-24
static const char* exe_kind(uint32_t tds, uint32_t size)
{
    if (tds == kBenchTimeDateStamp && size == kBenchSizeOfImage) return "Bench";
    if (tds == kRetailTimeDateStamp && size == kRetailSizeOfImage) return "Retail";
    return "Unknown";
}

struct FeatState {
    int requested;                 // ini value at startup
    bool installed;                // patched at startup
    bool runtime;                  // can be switched while the game runs (set by the installer)
    std::atomic<uint8_t> on{0};    // current state
    int nslot;                     // relay destinations switched together (staging_pool: 6); 0 = flag feature
    void* volatile* slot[8];       // 8-byte aligned
    void* detour[8];               // ON destination
    void* tramp[8];                // OFF destination (= the original code path)
    int npatch;                    // game bytes we wrote (re-read by feat_intact)
    uint8_t* patchAt[8];
    uint8_t patchBytes[8][16];
    uint8_t patchLen[8];
};
static FeatState g_feat[F_COUNT];

static void feat_add_slot(Feat f, void* volatile* slot, void* detour, void* tramp)
{
    FeatState& s = g_feat[f];
    if (s.nslot < 8) { s.slot[s.nslot] = slot; s.detour[s.nslot] = detour; s.tramp[s.nslot] = tramp; ++s.nslot; }
}
static void feat_add_patch(Feat f, uint8_t* at, uint8_t len = 5)
{
    FeatState& s = g_feat[f];
    if (len < 1) len = 1;
    if (len > 16) len = 16;
    if (s.npatch < 8) { s.patchAt[s.npatch] = at; s.patchLen[s.npatch] = len; memcpy(s.patchBytes[s.npatch], at, len); ++s.npatch; }
}
static void feat_ready(Feat f, bool runtime)
{
    g_feat[f].installed = true; g_feat[f].runtime = runtime;
    g_feat[f].on.store(1);
}
static void feat_installed(Feat f, void* volatile* slot, void* detour, void* tramp)
{
    feat_add_slot(f, slot, detour, tramp);
    feat_ready(f, true);
}
// Our patch bytes are still in the game image (another mod may have rewritten them after us).
static bool feat_intact(int f)
{
    const FeatState& s = g_feat[f];
    for (int i = 0; i < s.npatch; ++i) {
        const uint8_t n = s.patchLen[i] ? s.patchLen[i] : 5;
        if (memcmp(s.patchAt[i], s.patchBytes[i], n) != 0) return false;
    }
    return true;
}

// Per-feature activity tracking (1 cache line per feature; read-then-write avoids cache-line ping-pong on hot paths).
struct alignas(64) FeatSeenSlot { volatile uint8_t seen; uint8_t tracked; };
static FeatSeenSlot g_featSeen[F_COUNT];
static inline void feat_seen(Feat f) { if (!g_featSeen[f].seen) g_featSeen[f].seen = 1; }
static inline void feat_track(Feat f) { g_featSeen[f].tracked = 1; }
static inline int feat_activity(int f)
{
    if (f < 0 || f >= F_COUNT || !g_featSeen[f].tracked) return -1;
    const uint8_t v = g_featSeen[f].seen;
    if (v) g_featSeen[f].seen = 0;
    return v ? 1 : 0;
}

static bool feat_mem_readable(const void* addr, size_t len)
{
    if (!addr || len == 0) return false;
    uintptr_t cur = (uintptr_t)addr;
    const uintptr_t end = cur + len;
    if (end < cur) return false;
    while (cur < end) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((const void*)cur, &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT) return false;
        const DWORD prot = mbi.Protect;
        if ((prot & (PAGE_GUARD | PAGE_NOACCESS)) != 0) return false;
        const DWORD base = prot & 0xFFu;
        const bool readable = base == PAGE_READONLY || base == PAGE_READWRITE || base == PAGE_WRITECOPY ||
                              base == PAGE_EXECUTE_READ || base == PAGE_EXECUTE_READWRITE || base == PAGE_EXECUTE_WRITECOPY;
        if (!readable) return false;
        const uintptr_t regEnd = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (regEnd <= cur) return false;
        cur = regEnd;
    }
    return true;
}

static bool feat_decode_jmp(const uint8_t* at, bool allowRel, const uint8_t** outTarget)
{
    if (!feat_mem_readable(at, 2)) return false;
    if (allowRel && at[0] == 0xEB) {
        const int8_t d = (int8_t)at[1];
        *outTarget = (const uint8_t*)((intptr_t)(at + 2) + d);
        return true;
    }
    if (allowRel && at[0] == 0xE9) {
        if (!feat_mem_readable(at, 5)) return false;
        int32_t d; memcpy(&d, at + 1, 4);
        *outTarget = (const uint8_t*)((intptr_t)(at + 5) + d);
        return true;
    }
    if (at[0] == 0xFF && at[1] == 0x25) {
        if (!feat_mem_readable(at, 6)) return false;
        int32_t d; memcpy(&d, at + 2, 4);
        const uint8_t* slot = (const uint8_t*)((intptr_t)(at + 6) + d);
        if (!feat_mem_readable(slot, 8)) return false;
        uintptr_t dst = 0; memcpy(&dst, slot, 8);
        *outTarget = (const uint8_t*)dst;
        return true;
    }
    if (at[0] == 0x48 && at[1] == 0xB8) {
        if (!feat_mem_readable(at, 12)) return false;
        if (at[10] == 0xFF && at[11] == 0xE0) {
            uintptr_t dst = 0; memcpy(&dst, at + 2, 8);
            *outTarget = (const uint8_t*)dst;
            return true;
        }
        return false;
    }
    if (at[0] == 0x49 && at[1] == 0xBB) {
        if (!feat_mem_readable(at, 13)) return false;
        if (at[10] == 0x41 && at[11] == 0xFF && at[12] == 0xE3) {
            uintptr_t dst = 0; memcpy(&dst, at + 2, 8);
            *outTarget = (const uint8_t*)dst;
            return true;
        }
        return false;
    }
    return false;
}

// Identify the module that overwrote the first mismatching patch site of feature f (read-only, VirtualQuery-checked).
static bool feat_overwriter(int f, wchar_t* out, size_t cap)
{
    if (out && cap > 0) out[0] = 0;
    if (f < 0 || f >= F_COUNT || !out || cap == 0) return false;
    const FeatState& s = g_feat[f];
    const uint8_t* p = nullptr;
    for (int i = 0; i < s.npatch; ++i) {
        const uint8_t n = s.patchLen[i] ? s.patchLen[i] : 5;
        if (!feat_mem_readable(s.patchAt[i], n)) continue;
        if (memcmp(s.patchAt[i], s.patchBytes[i], n) != 0) { p = s.patchAt[i]; break; }
    }
    if (!p) return false;
    const uint8_t* target = nullptr;
    if (!feat_decode_jmp(p, true, &target)) return false;
    for (int hop = 0; ; ++hop) {
        if (!target) return false;
        HMODULE mod = nullptr;
        if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCWSTR)target, &mod) && mod) {
            wchar_t path[MAX_PATH] = {};
            const DWORD len = GetModuleFileNameW(mod, path, MAX_PATH);
            if (len == 0 || len >= MAX_PATH) return false;
            const wchar_t* base = wcsrchr(path, L'\\');
            base = base ? base + 1 : path;
            wcsncpy_s(out, cap, base, _TRUNCATE);
            return out[0] != 0;
        }
        if (hop >= 2) return false;
        const uint8_t* next = nullptr;
        if (!feat_decode_jmp(target, false, &next)) return false;
        target = next;
    }
}

// ------------------------------------------------------------------------------------------------
// Inline hook engine (x64): target -> jmp rel32 -> near relay (jmp [rip]) -> detour.
// Trampoline = relocated stolen bytes + jmp [rip] back to target+steal.
// The relay's 8-byte destination is 8-byte aligned so that a single atomic store switches the hook between the
// detour and the trampoline (runtime OFF = the original code, no unpatching, no thread suspension).
// ------------------------------------------------------------------------------------------------
struct HookDef {
    const char* name;
    uint32_t rva;           // filled by resolve_image() (0 = unresolved: install_hook refuses)
    uint8_t steal;          // whole instructions, >= 5
    int8_t ripDispOff;      // offset of a RIP-relative disp32 inside the stolen bytes, -1 if none
    uint8_t ripInsnEnd;     // end offset of that instruction
    int8_t pat;             // aob::PatId of the signature that starts at rva (re-checked right before patching)
    int8_t feat;            // runtime toggle (Feat), -1 = none
};

struct RangeDef { const char* name; int8_t pat; uint32_t rva; };   // rva filled by resolve_image()

static uint8_t* g_stub = nullptr;
static size_t g_stubUsed = 0;
static const size_t kStubSize = 0x4000;

static uint8_t* alloc_near(uint8_t* addr)
{
    SYSTEM_INFO si; GetSystemInfo(&si);
    const uintptr_t gran = si.dwAllocationGranularity;
    const uintptr_t a = (uintptr_t)addr;
    const uintptr_t lowest = a > 0x70000000ull ? a - 0x70000000ull : gran;
    if (a >= 2 * gran) {
        for (uintptr_t p = (a & ~(gran - 1)) - gran; p > lowest; p -= gran) {
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery((void*)p, &mbi, sizeof(mbi))) break;
            if (mbi.State != MEM_FREE) {
                p = ((uintptr_t)mbi.AllocationBase & ~(gran - 1));
                if (p <= lowest + gran) break;
                continue;
            }
            void* r = VirtualAlloc((void*)p, kStubSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
            if (r) return (uint8_t*)r;
        }
    }
    const uintptr_t maxUser = (uintptr_t)si.lpMaximumApplicationAddress;
    const uintptr_t highest = (maxUser > a && maxUser - a > 0x70000000ull) ? (a + 0x70000000ull) : (maxUser & ~(gran - 1));
    for (uintptr_t p = ((a + gran - 1) & ~(gran - 1)); p < highest; ) {
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery((void*)p, &mbi, sizeof(mbi))) break;
        if (mbi.State != MEM_FREE) {
            const uintptr_t end = ((uintptr_t)mbi.BaseAddress + mbi.RegionSize + gran - 1) & ~(gran - 1);
            if (end <= p) break;
            p = end;
            continue;
        }
        void* r = VirtualAlloc((void*)p, kStubSize, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (r) return (uint8_t*)r;
        p += gran;
    }
    return nullptr;
}

static void write_abs_jmp(uint8_t* at, const void* dest)
{
    at[0] = 0xFF; at[1] = 0x25; at[2] = at[3] = at[4] = at[5] = 0;   // jmp qword ptr [rip+0]
    memcpy(at + 6, &dest, 8);
}

// 16-byte aligned block in the near stub page (rel32 reach of the image).
static uint8_t* stub_alloc(uint8_t* base, size_t n)
{
    if (!g_stub) g_stub = alloc_near(base);
    const size_t at = (g_stubUsed + 15) & ~(size_t)15;
    const size_t next = (at + n + 15) & ~(size_t)15;
    if (!g_stub || next > kStubSize) return nullptr;
    g_stubUsed = next;
    return g_stub + at;
}
static bool rel32(const uint8_t* insnEnd, const void* target, int32_t* out)
{
    const intptr_t d = (intptr_t)target - (intptr_t)insnEnd;
    if (d < INT32_MIN || d > INT32_MAX) return false;
    *out = (int32_t)d;
    return true;
}
static bool patch_code(uint8_t* at, const void* bytes, size_t n)
{
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(at, bytes, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return true;
}
// jmp/call rel32 at 'at' (+ int3 padding up to 'len').
static bool patch_rel32(uint8_t* at, uint8_t opcode, const void* target, size_t len)
{
    uint8_t b[16]; int32_t r;
    if (len < 5 || len > sizeof(b) || !rel32(at + 5, target, &r)) return false;
    b[0] = opcode; memcpy(b + 1, &r, 4);
    for (size_t i = 5; i < len; ++i) b[i] = 0xCC;
    return patch_code(at, b, len);
}
static void* make_relay(uint8_t* base, const void* dest)
{
    uint8_t* p = stub_alloc(base, 16);
    if (!p) return nullptr;
    write_abs_jmp(p, dest);
    FlushInstructionCache(GetCurrentProcess(), p, 14);
    return p;
}
// Runtime switch: "jmp [rip+2] ; int3 ; int3 ; dq dest" in a 16-byte aligned block, so the destination qword at +8 is
// 8-byte aligned and one atomic store moves every later jump through it.
static uint8_t* make_switch(uint8_t* base, const void* dest)
{
    uint8_t* p = stub_alloc(base, 16);
    if (!p) return nullptr;
    p[0] = 0xFF; p[1] = 0x25; const int32_t d = 2; memcpy(p + 2, &d, 4);
    p[6] = p[7] = 0xCC;
    memcpy(p + 8, &dest, 8);
    FlushInstructionCache(GetCurrentProcess(), p, 16);
    return p;
}
// destination of a "jmp qword [rip+disp32]" (relay or switch)
[[maybe_unused]] static void* jmp_dest(const uint8_t* j)
{
    int32_t d; memcpy(&d, j + 2, 4);
    void* v; memcpy(&v, j + 6 + d, 8);
    return v;
}

// The resolved signature still matches at the target (nobody patched it between resolution and installation).
static bool prologue_ok(uint8_t* base, const HookDef& h)
{
    return h.rva && g_res.im.base == base && aob::match_at(g_res.im, h.rva, aob::g_pats[h.pat]);
}
static bool range_ok(uint8_t* base, const RangeDef& r)
{
    if (r.rva && g_res.im.base == base && aob::match_at(g_res.im, r.rva, aob::g_pats[r.pat])) return true;
    logf("%s: %s at %p does not match signature %s - NOT patched", r.name, r.rva ? "code" : "unresolved target", base + r.rva, aob::kSigs[r.pat]->name);
    return false;
}

static void* install_hook(uint8_t* base, const HookDef& h, void* detour)
{
    uint8_t* target = base + h.rva;
    if (!h.rva) { logf("hook %s: target not resolved - NOT hooked", h.name); return nullptr; }
    if (h.steal < 5 || h.steal > 16) { logf("hook %s: invalid steal length %u - NOT hooked", h.name, (unsigned)h.steal); return nullptr; }
    if (!prologue_ok(base, h)) {
        logf("hook %s: signature %s no longer matches at %p - NOT hooked", h.name, aob::kSigs[h.pat]->name, target);
        return nullptr;
    }
    if (!g_stub) g_stub = alloc_near(base);
    const size_t trampOff = (g_stubUsed + 15) & ~(size_t)15;
    if (!g_stub || trampOff + 64 > kStubSize) { logf("hook %s: no near stub memory - NOT hooked", h.name); return nullptr; }
    uint8_t* tramp = g_stub + trampOff;
    memcpy(tramp, target, h.steal);
    if (h.ripDispOff >= 0) {
        int32_t disp; memcpy(&disp, target + h.ripDispOff, 4);
        const intptr_t abs = (intptr_t)(target + h.ripInsnEnd) + disp;
        const intptr_t nd = abs - (intptr_t)(tramp + h.ripInsnEnd);
        if (nd < INT32_MIN || nd > INT32_MAX) { logf("hook %s: rip displacement out of range - NOT hooked", h.name); return nullptr; }
        const int32_t nd32 = (int32_t)nd; memcpy(tramp + h.ripDispOff, &nd32, 4);
    }
    write_abs_jmp(tramp + h.steal, target + h.steal);
    size_t ro = h.steal + 14;                              // relay: its destination qword at ro + 6 must be 8-byte aligned
    while (((uintptr_t)(tramp + ro + 6)) & 7) tramp[ro++] = 0xCC;
    uint8_t* relay = tramp + ro;
    write_abs_jmp(relay, detour);

    const intptr_t rel = (intptr_t)relay - (intptr_t)(target + 5);
    if (rel < INT32_MIN || rel > INT32_MAX) { logf("hook %s: relay out of range - NOT hooked", h.name); return nullptr; }
    uint8_t patch[16];
    patch[0] = 0xE9; const int32_t rel32Val = (int32_t)rel; memcpy(patch + 1, &rel32Val, 4);
    for (int i = 5; i < h.steal; ++i) patch[i] = 0xCC;
    DWORD old;
    if (!VirtualProtect(target, h.steal, PAGE_EXECUTE_READWRITE, &old)) { logf("hook %s: VirtualProtect failed", h.name); return nullptr; }
    g_stubUsed = trampOff + ((ro + 14 + 15) & ~(size_t)15);
    FlushInstructionCache(GetCurrentProcess(), tramp, ro + 14);
    memcpy(target, patch, h.steal);
    VirtualProtect(target, h.steal, old, &old);
    FlushInstructionCache(GetCurrentProcess(), target, h.steal);
    logf("hook %s: installed at %p (+0x%X) (trampoline %p, relay %p)", h.name, target, h.rva, tramp, relay);
    if (h.feat >= 0) { feat_installed((Feat)h.feat, (void* volatile*)(relay + 6), detour, tramp); feat_add_patch((Feat)h.feat, target, h.steal); }
    return tramp;
}

// Descriptor implemented by each module under features/*.h and registered in kFeatureOps (core/aob_bind.h).
struct FeatureOps {
    void (*bind)(const aob::Result& r);
    bool (*setup)(uint8_t* base, const CpuCaps& cpu);
    int  (*requested)();            // optional; nullptr -> g_cfg.feat[f]
    void (*on_toggle)(bool on);     // optional post-toggle hook
    const char* jsonKey;            // final_hooks / VERIFY FStats JSON key (nullptr if custom)
    const char* logName;            // VERIFY log_fstats label (nullptr if custom)
    bool (*is_installed)();         // installed flag for JSON/log (nullptr -> g_feat[f].installed)
    int  (*write_extra_final_json)(char* dst, size_t cap); // optional perf final_hooks extra fields
    void (*log_res)(const aob::Result& r);                 // optional derived-RVA log line
    bool (*custom_toggle)(bool on); // optional: handles full runtime switch and log line
    const char* offLogNote;         // optional OFF log note (nullptr -> "the game's original code runs")
#ifdef VERIFY_EQUIVALENCE
    FStats* (*fstats)();            // FStats reported to fin_mismatches / write_result_json / log_stats
#endif
};
static const FeatureOps* feature_ops(int f);

static SRWLOCK g_featLock = SRWLOCK_INIT;

// Runtime switch of an installed feature. Returns 1 = applied now, 0 = needs a restart (not installed at startup or
// a fixed patch), -1 = unknown feature.
static int feature_set(int f, bool on)
{
    if (f < 0 || f >= F_COUNT) return -1;
    AcquireSRWLockExclusive(&g_featLock);
    FeatState& s = g_feat[f];
    if (!s.installed || !s.runtime) { ReleaseSRWLockExclusive(&g_featLock); return 0; }
    const FeatureOps* op = feature_ops(f);
    if (op && op->custom_toggle && op->custom_toggle(on)) { ReleaseSRWLockExclusive(&g_featLock); return 1; }
    for (int i = 0; i < s.nslot; ++i) InterlockedExchangePointer((PVOID volatile*)s.slot[i], on ? s.detour[i] : s.tramp[i]);
    s.on.store(on ? 1 : 0, std::memory_order_seq_cst);
    if (op && op->on_toggle) op->on_toggle(on);
    ReleaseSRWLockExclusive(&g_featLock);
    const char* offNote = (op && op->offLogNote) ? op->offLogNote : "the game's original code runs";
    logf("runtime: %s %s%s%s", kFeat[f].key, on ? "ON" : "OFF (", on ? "" : offNote, on ? "" : ")");
    return 1;
}

static int feature_index(const char* key)
{
    if (!key) return -1;
    for (int f = 0; f < F_COUNT; ++f) if (_stricmp(key, kFeat[f].key) == 0) return f;
    return -1;
}

static uint8_t* g_imageBase;

// Main-thread-only counters, read racily by the stats thread: plain load + store, no lock prefix.
static inline void nt_add(std::atomic<long long>& a, long long v) { a.store(a.load(std::memory_order_relaxed) + v, std::memory_order_relaxed); }

#ifdef SWIFTCAST_SELFTEST
static void (*g_pcbTestVisit)(const uint8_t* node, const void* buf);   // leaf visit recorder
static unsigned g_finTestCorrupt;   // negative tests of the VERIFY paths: 1 wrap, 2 decode, 4 q32, 8 raysphere, 16 pose,
                                    // 32 cmd_sort, 64 raytri, 128 alloc_lock, 256 pt_skip, 512 chainwake, 1024 staging, 2048 frustum,
                                    // 4096 cull_opt, 8192 skinning, 16384 sst, 32768 q40, 65536 occl, 131072 cull_trim,
                                    // 262144 gpu_query, 524288 gpu_batch, 1048576 gpu_copy, 2097152 gpu_shadow, 4194304 bone_spin
#endif
