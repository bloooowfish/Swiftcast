#pragma once

// ------------------------------------------------------------------------------------------------
// IntersectImpl leaf decode: memcpy + SSE decode / original memcpy via TLS marker switch
// ------------------------------------------------------------------------------------------------
static RangeDef kRangeDecode = {"IntersectImpl leaf decode", aob::P_PCB_DEC, 0};
[[maybe_unused]] static uint32_t kPcbCallRva, kPcbLoopRva, kPcbJaeRva, kPcbExitRva, kPcbExitContRva, kPcb65535Rva;
static bool g_pcbDecodeOn;
static float g_pcb65535;

// Decode marker for the runtime switch: the TEB TlsSlots entry (index < 64, so gs:[0x1480 + 8 * index]) of a TlsAlloc
// index holds the buffer the last SSE decode on this thread wrote. The loop-head stub reads and clears it every time
// and skips the original loop only when it equals rbx (the buffer of this IntersectImpl). Between the memcpy call and
// the loop head the code is straight-line, so a leaf skips the loop if and only if its own call ran the decode,
// whatever the switch says when the thread gets there.
static DWORD g_pcbTls = TLS_OUT_OF_INDEXES;
static const DWORD kTebTlsSlots = 0x1480;

// Leaf decode patch target (memcpy call at 0x14213920B: rcx = buffer, rdx = node + 0x30, r8 = 12 * numRaw).
KERN_TARGET("sse4.1")
static void* __cdecl pcb_memcpy_decode(void* dst, const void* src, size_t n)
{
    feat_seen(F_PCBDEC);
    memcpy(dst, src, n);
    const uint8_t* node = (const uint8_t*)src - 0x30;
#ifdef SWIFTCAST_SELFTEST
    if (g_pcbTestVisit) g_pcbTestVisit(node, dst);
#endif
    if (kern::pcb_decode_fits(node)) {
        kern::pcb_decode_leaf((float*)dst, node, g_pcb65535);
        if (g_pcbTls < 64) ((volatile uint64_t*)((uint8_t*)NtCurrentTeb() + kTebTlsSlots))[g_pcbTls] = (uint64_t)(uintptr_t)dst;   // = TlsSetValue, inline
    }
    return dst;
}

#ifdef VERIFY_EQUIVALENCE
static FStats g_vDec;

// called from the stub at the scalar loop exit 0x1421392AE (rcx = node = [r13+0x18], rdx = buffer = [rbp+0x110]),
// after the ORIGINAL memcpy and decode loop ran. Compares the SSE decode of the same leaf with what the original wrote.
KERN_TARGET("sse4.1")
static void pcb_decode_check(const uint8_t* node, const float* buf)
{
    feat_seen(F_PCBDEC);
    const long long idx = g_vDec.calls.fetch_add(1, std::memory_order_relaxed);
#ifdef SWIFTCAST_SELFTEST
    if (g_pcbTestVisit) g_pcbTestVisit(node, buf);
#endif
    if (!kern::pcb_decode_fits(node)) { g_vDec.fallbacks.fetch_add(1, std::memory_order_relaxed); return; }   // perf runs the original loop
    if (!fin_verify(g_vDec, idx)) return;
    uint16_t nc, nr; memcpy(&nc, node + 0x28, 2); memcpy(&nr, node + 0x2C, 2);
    alignas(16) float mine[768];
    kern::pcb_decode_leaf(mine, node, g_pcb65535);
#ifdef SWIFTCAST_SELFTEST
    if ((g_finTestCorrupt & 2) && nc) mine[3 * (size_t)nr + 3 * (size_t)(nc - 1) + 2] += 1.0f;
#endif
    g_vDec.verified.fetch_add(1, std::memory_order_relaxed);
    if (memcmp(mine + 3 * (size_t)nr, buf + 3 * (size_t)nr, 12 * (size_t)nc) != 0) {
        if (fin_fail(g_vDec)) {
            size_t k = 3 * (size_t)nr; while (k < 3 * ((size_t)nr + nc) && memcmp(&mine[k], &buf[k], 4) == 0) ++k;
            uint32_t a = 0, b = 0; memcpy(&a, &mine[k], 4); memcpy(&b, &buf[k], 4);
            logf("VERIFY MISMATCH pcb decode: node %p raw %u comp %u, first diff float #%zu: sse %08X original %08X", node, nr, nc, k, a, b);
        }
    } else {
        g_vDec.ok.fetch_add(1, std::memory_order_relaxed);
    }
}
#endif  // VERIFY_EQUIVALENCE

static bool pcb_decode_setup(uint8_t* base, bool sse41 = true)
{
    if (!sse41) { logf("pcb decode: SSE4.1 not available - NOT patched"); return false; }
    if (!g_res.ok[aob::T_PCBDEC]) { logf("pcb decode: %s - NOT patched", g_res.why[aob::T_PCBDEC]); return false; }
    if (!range_ok(base, kRangeDecode) || !range_ok(base, kRangePcbHead)) return false;
    // 65535.0f: the operand of IntersectImpl's own "movss xmm0, [rip+disp32]" right before the per-axis divss (+0x9C)
    uint32_t kb; memcpy(&kb, base + kPcb65535Rva, 4);
    if (kb != kern::kPcb65535Bits) { logf("pcb decode: unexpected 65535 constant %08X - NOT patched", kb); return false; }
    memcpy(&g_pcb65535, &kb, 4);
#ifndef VERIFY_EQUIVALENCE
    // The memcpy call goes through a switch (memcpy + SSE decode / the original memcpy); the loop head always goes to a
    // stub that skips the original loop exactly when this leaf's call ran the decode (TLS marker, see pcb_memcpy_decode).
    uint8_t* const memcpyFn = base + aob::rel32_target(g_res.im, kPcbCallRva);
    if (g_pcbTls == TLS_OUT_OF_INDEXES) {
        const DWORD ix = TlsAlloc();
        if (ix != TLS_OUT_OF_INDEXES && ix >= 64) TlsFree(ix); else g_pcbTls = ix;
    }
    const bool marker = g_pcbTls < 64;
    uint8_t* sw = marker ? make_switch(base, (const void*)&pcb_memcpy_decode) : (uint8_t*)make_relay(base, (const void*)&pcb_memcpy_decode);
    uint8_t* st = stub_alloc(base, 48);
    if (!sw || !st) { logf("pcb decode: no near stub memory - NOT patched"); return false; }
    uint8_t code[48];
    size_t n = 0, jExit = 0, jJae = 0;
    if (marker) {
        const uint32_t ts = kTebTlsSlots + 8 * g_pcbTls;
        const uint8_t a[] = {0x65, 0x48, 0x8b, 0x04, 0x25, 0, 0, 0, 0,                    //  0 mov rax, gs:[slot]        marker
                             0x65, 0x48, 0xc7, 0x04, 0x25, 0, 0, 0, 0, 0, 0, 0, 0,        //  9 mov qword gs:[slot], 0    consumed
                             0x48, 0x3b, 0xc3,                                            // 22 cmp rax, rbx              this leaf's buffer?
                             0x75, 0x07,                                                  // 25 jne +7 -> 34
                             0x33, 0xdb,                                                  // 27 xor ebx, ebx
                             0xe9, 0, 0, 0, 0};                                           // 29 jmp loop exit
        memcpy(code, a, sizeof(a)); memcpy(code + 5, &ts, 4); memcpy(code + 14, &ts, 4);
        n = sizeof(a); jExit = 30;
    } else {   // no TLS slot below 64: the startup-fixed variant (decode always on, numRaw + numCompressed <= 256 skips)
        const uint8_t a[] = {0x0f, 0xb7, 0x42, 0x2c,             //  0 movzx eax, word [rdx+0x2c]   numRaw
                             0x0f, 0xb7, 0x4a, 0x28,             //  4 movzx ecx, word [rdx+0x28]   numCompressed
                             0x01, 0xc8,                         //  8 add eax, ecx
                             0x3d, 0x00, 0x01, 0x00, 0x00,       // 10 cmp eax, 0x100
                             0x77, 0x07,                         // 15 ja +7 -> 24
                             0x33, 0xdb,                         // 17 xor ebx, ebx
                             0xe9, 0, 0, 0, 0};                  // 19 jmp loop exit
        memcpy(code, a, sizeof(a));
        n = sizeof(a); jExit = 20;
    }
    const uint8_t orig[] = {0x33, 0xdb,                          // xor ebx, ebx                 the original's three instructions
                            0x44, 0x8b, 0xcb,                    // mov r9d, ebx
                            0x66, 0x3b, 0x5a, 0x28,              // cmp bx, word [rdx+0x28]
                            0xe9, 0, 0, 0, 0};                   // jmp jae / loop
    memcpy(code + n, orig, sizeof(orig)); jJae = n + 10; n += sizeof(orig);
    memcpy(st, code, n);
    int32_t r1, r2;
    if (!rel32(st + jExit + 4, base + kPcbExitRva, &r1) || !rel32(st + jJae + 4, base + kPcbJaeRva, &r2)) { logf("pcb decode: stub out of range - NOT patched"); return false; }
    memcpy(st + jExit, &r1, 4); memcpy(st + jJae, &r2, 4);
    FlushInstructionCache(GetCurrentProcess(), st, n);
    // Order: 1) call -> memcpy + decode (the still-unpatched loop then rewrites the same values), 2) loop head -> stub.
    // The reverse order could skip the loop for a leaf whose compressed vertices nobody decoded.
    if (!patch_rel32(base + kPcbCallRva, 0xE8, sw, 5)) { logf("pcb decode: call patch failed - NOT patched"); return false; }
    feat_add_patch(F_PCBDEC, base + kPcbCallRva);
    if (!patch_rel32(base + kPcbLoopRva, 0xE9, st, 9)) {
        logf("pcb decode: loop-head patch failed (call re-pointed, loop still runs)");
        if (marker) InterlockedExchangePointer((PVOID volatile*)(sw + 8), memcpyFn);
        return false;
    }
    feat_add_patch(F_PCBDEC, base + kPcbLoopRva);
    g_pcbDecodeOn = true;
    if (marker) feat_add_slot(F_PCBDEC, (void* volatile*)(sw + 8), (void*)&pcb_memcpy_decode, memcpyFn);
    feat_ready(F_PCBDEC, marker);
    logf("pcb decode: memcpy call %p -> %s %p (memcpy + SSE decode%s), loop head %p -> stub %p (%s)", base + kPcbCallRva, marker ? "switch" : "relay", sw,
         marker ? " / original memcpy" : "", base + kPcbLoopRva, st,
         marker ? "loop skipped when this leaf's call decoded it: TLS marker" : "<= 256 vertices: loop skipped; no TLS slot < 64 - fixed at startup");
#else
    uint8_t* st = stub_alloc(base, 64);
    uint8_t* og = stub_alloc(base, 16);
    if (!st || !og) { logf("pcb decode check: no near stub memory - NOT patched"); return false; }
    void* fn = (void*)&pcb_decode_check;
    uint8_t code[48] = {
        0x52,                               //  0 push rdx
        0x48, 0x83, 0xec, 0x28,             //  1 sub rsp, 0x28            (rsp 16-byte aligned at the call)
        0x48, 0x89, 0xd1,                   //  5 mov rcx, rdx             node
        0x48, 0x8b, 0x95, 0x10, 0x01, 0x00, 0x00,   //  8 mov rdx, [rbp+0x110]  buffer (5th argument, spilled at 0x14213919B)
        0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, // 15 mov rax, pcb_decode_check
        0xff, 0xd0,                         // 25 call rax
        0x48, 0x83, 0xc4, 0x28,             // 27 add rsp, 0x28
        0x5a,                               // 31 pop rdx
        0x48, 0x8b, 0x46, 0x18,             // 32 mov rax, [rsi+0x18]      the two displaced instructions
        0xf3, 0x0f, 0x10, 0x00,             // 36 movss xmm0, [rax]
        0xe9, 0, 0, 0, 0};                  // 40 jmp 0x1421392B6
    memcpy(code + 17, &fn, 8);
    int32_t r1, r2;
    if (!rel32(st + 45, base + kPcbExitContRva, &r1) || !rel32(og + 13, base + kPcbExitContRva, &r2)) { logf("pcb decode check: stub out of range - NOT patched"); return false; }
    memcpy(code + 41, &r1, 4);
    memcpy(st, code, 45);
    memcpy(og, code + 32, 13); memcpy(og + 9, &r2, 4);   // OFF: only the displaced instructions
    FlushInstructionCache(GetCurrentProcess(), st, 45);
    FlushInstructionCache(GetCurrentProcess(), og, 13);
    uint8_t* sw = make_switch(base, st);
    if (!sw || !patch_rel32(base + kPcbExitRva, 0xE9, sw, 8)) { logf("pcb decode check: patch failed"); return false; }
    feat_add_patch(F_PCBDEC, base + kPcbExitRva);
    feat_add_slot(F_PCBDEC, (void* volatile*)(sw + 8), st, og);
    g_pcbDecodeOn = true;
    feat_ready(F_PCBDEC, true);
    logf("pcb decode (verify): original memcpy + loop kept; loop exit %p -> switch %p: check stub %p / displaced instructions %p", base + kPcbExitRva, sw, st, og);
#endif
    feat_track(F_PCBDEC);
    return true;
}

static void pcb_decode_bind(const aob::Result& r)
{
    kRangeDecode.rva = r.ok[aob::T_PCBDEC] ? r.pcbCall : 0u;
    kPcbCallRva = kRangeDecode.rva;
    kPcbLoopRva = r.ok[aob::T_PCBDEC] ? r.pcbLoop : 0u;
    kPcbJaeRva = r.ok[aob::T_PCBDEC] ? r.pcbJae : 0u;
    kPcbExitRva = r.ok[aob::T_PCBDEC] ? r.pcbExit : 0u;
    kPcbExitContRva = r.ok[aob::T_PCBDEC] ? r.pcbExitCont : 0u;
    kPcb65535Rva = r.ok[aob::T_PCBDEC] ? r.pcb65535 : 0u;
}
static bool pcb_decode_install(uint8_t* base, const CpuCaps& cpu) { return pcb_decode_setup(base, cpu.sse41); }
static bool pcb_decode_installed() { return g_pcbDecodeOn; }
#ifdef VERIFY_EQUIVALENCE
static FStats* pcb_decode_fstats() { return &g_vDec; }
#endif
static const FeatureOps kOps_PcbDec = {pcb_decode_bind, pcb_decode_install, nullptr, nullptr, "pcb_decode", "pcbDecode", pcb_decode_installed, nullptr, nullptr, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , pcb_decode_fstats
#endif
};
