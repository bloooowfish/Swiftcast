#pragma once

// ------------------------------------------------------------------------------------------------
// MeshPCB.IntersectWrapper (3 KB buffer zeroed with SSE stores)
// ------------------------------------------------------------------------------------------------
static HookDef kHookWrap = {"MeshPCB.IntersectWrapper", 0, 7, -1, 0, aob::P_PCB_WRAP, F_PCBWRAP};   // sub rsp,0C48h
static RangeDef kRangeWrap = {"MeshPCB wrapper", aob::P_PCB_WRAP, 0};
static RangeDef kRangePcbHead = {"IntersectImpl entry .. leaf memcpy", aob::P_PCB_HEAD, 0};
[[maybe_unused]] static uint32_t kPcbImplRva;

typedef uint64_t (*PFN_PcbImpl)(void*, void*, void*, void*, void*);
typedef uint64_t (*PFN_PcbWrap)(void*, void*, void*, void*);
static PFN_PcbImpl g_pcbImpl;     // 0x1421390F0, called directly by the replacement wrapper
static PFN_PcbWrap o_PcbWrap;     // trampoline (self-test reference only)

#ifndef VERIFY_EQUIVALENCE

static uint64_t hk_PcbWrap(void* a, void* b, void* c, void* d)
{
    feat_seen(F_PCBWRAP);
    alignas(16) uint8_t buf[kern::kPcbBufBytes];
    if (!g_cfg.pcbSkipZero) kern::pcb_zero3k_sse(buf);
    return g_pcbImpl(a, b, c, d, buf);
}

#else  // VERIFY_EQUIVALENCE

static FStats g_vWrap;

// the replacement runs (pure pass-through of rcx/rdx/r8/r9 and rax); its zeroed buffer is checked in situ.
static uint64_t hk_PcbWrap(void* a, void* b, void* c, void* d)
{
    feat_seen(F_PCBWRAP);
    const long long idx = g_vWrap.calls.fetch_add(1, std::memory_order_relaxed);
    alignas(16) uint8_t buf[kern::kPcbBufBytes];
    kern::pcb_zero3k_sse(buf);   // the verify build always zeroes (pcb_skip_zero is a perf-only option)
#ifdef SWIFTCAST_SELFTEST
    if (g_finTestCorrupt & 1) buf[1234] = 1;
#endif
    if (fin_verify(g_vWrap, idx)) {
        __m128i acc = _mm_setzero_si128();
        for (size_t i = 0; i < sizeof(buf); i += 16) acc = _mm_or_si128(acc, _mm_load_si128((const __m128i*)(buf + i)));
        g_vWrap.verified.fetch_add(1, std::memory_order_relaxed);
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(acc, _mm_setzero_si128())) != 0xFFFF) { if (fin_fail(g_vWrap)) logf("VERIFY MISMATCH pcb wrapper: SSE-zeroed buffer not all zero"); }
        else g_vWrap.ok.fetch_add(1, std::memory_order_relaxed);
    }
    return g_pcbImpl(a, b, c, d, buf);
}

#endif  // VERIFY_EQUIVALENCE

static bool pcb_wrap_setup(uint8_t* base)
{
    if (!g_res.ok[aob::T_PCBWRAP]) { logf("pcb wrapper: %s - NOT hooked", g_res.why[aob::T_PCBWRAP]); return false; }
    if (!range_ok(base, kRangeWrap) || !range_ok(base, kRangePcbHead)) return false;
    // IntersectImpl = a callee of the wrapper, checked against the resolved one
    if (!aob::fn_calls(g_res.im, kHookWrap.rva, kPcbImplRva)) { logf("pcb wrapper: call target changed - NOT hooked"); return false; }
    g_pcbImpl = (PFN_PcbImpl)(base + kPcbImplRva);
    o_PcbWrap = (PFN_PcbWrap)install_hook(base, kHookWrap, (void*)&hk_PcbWrap);
    if (o_PcbWrap) {
        feat_track(F_PCBWRAP);
        logf("pcb wrapper: replaced (3 KB buffer %s)", g_cfg.pcbSkipZero
#ifndef VERIFY_EQUIVALENCE
                                                       ? "NOT zeroed (pcb_skip_zero=1)" : "zeroed with SSE stores");
#else
                                                       ? "zeroed with SSE stores (pcb_skip_zero ignored in the verify build)" : "zeroed with SSE stores");
#endif
    }
    return o_PcbWrap != nullptr;
}

static void pcb_wrap_bind(const aob::Result& r)
{
    kHookWrap.rva = r.ok[aob::T_PCBWRAP] ? r.rva[aob::T_PCBWRAP] : 0u;
    kRangeWrap.rva = kHookWrap.rva;
    kRangePcbHead.rva = r.ok[aob::T_PCBWRAP] ? r.pcbImpl : 0u;
    kPcbImplRva = kRangePcbHead.rva;
}
static bool pcb_wrap_install(uint8_t* base, const CpuCaps&) { return pcb_wrap_setup(base); }
static bool pcb_wrap_installed() { return o_PcbWrap != nullptr; }
#ifdef VERIFY_EQUIVALENCE
static FStats* pcb_wrap_fstats() { return &g_vWrap; }
#endif
static void pcb_wrap_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_PCBWRAP]) logf("aob: IntersectImpl +0x%X, leaf decode +0x%X, 65535.0f at +0x%X (bits %08X)", r.pcbImpl, r.pcbCall,
                                   r.pcb65535, r.pcb65535Bits);
}
static const FeatureOps kOps_PcbWrap = {pcb_wrap_bind, pcb_wrap_install, nullptr, nullptr, "pcb_wrapper", "pcbWrap", pcb_wrap_installed, nullptr, pcb_wrap_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , pcb_wrap_fstats
#endif
};
