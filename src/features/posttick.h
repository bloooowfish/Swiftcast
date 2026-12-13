#pragma once

// ------------------------------------------------------------------------------------------------
// PostTick notifier-list walks (report section 4.11-2) & idle-notifier skipping (0.4.0)
// DeviceDX11.PostTick (0x140227A40, main thread only, one caller) walks the global GPU-resource Notifier list
// (head qword_142A26F98; the game holds CRITICAL_SECTION 0x142A26FB0 around each loop) and calls one vtable slot
// per node:  A 0x1402280E8 and C 0x14022816C (if/else alternatives): vtbl[2];  B 0x140228502: vtbl[1].
// About 93% of PostTick (~5.6% of the main thread) is the node-load miss of this pointer chase.
// Replacement = the SAME walk (same head read, same nodes, same order, same call, next re-read after the call)
// plus prefetch hints for the node D places ahead, taken from the order recorded during the previous walk. Hints
// cannot change results, so a stale order (Link/Unlink between walks) costs at most a wasted prefetch.
// Patch: the 7-byte "mov rbx,[head]" heading each loop -> jmp rel32 to a stub
//     mov rax, walk ; call rax ; xor ebx, ebx ; jmp [rip] -> loop exit
// rsp at the site is the rsp the original loop calls from (16-byte aligned, shadow space owned by the frame); the
// original exits its loop with rbx == 0 and every other register it leaves is dead or call-clobbered.
// IDA (IDA_Findings.md Q1): none of the 13 non-trivial callbacks links, unlinks or frees nodes, or re-enters PostTick;
// they touch node-0x14 .. node+0x9F. The VERIFY build pre-walks the list read-only and checks the visited order.
// ------------------------------------------------------------------------------------------------
// Sites, lengths and the notifier head come from the resolver (PT_LOOP_A/C/B signatures; the head is decoded from each
// loop's "mov rbx,[rip+disp32]" and must be the same list for all three).
struct SiteDef { const char* name; uint32_t rva, contRva; uint8_t len; int8_t pat; };
static uint32_t kNotifierHeadRva;   // resolved
static SiteDef kSiteA = {"PostTick.walkA(vtbl+0x10)", 0, 0, 0, aob::P_PT_A};
static SiteDef kSiteC = {"PostTick.walkC(vtbl+0x10)", 0, 0, 0, aob::P_PT_C};
static SiteDef kSiteB = {"PostTick.walkB(vtbl+0x08)", 0, 0, 0, aob::P_PT_B};

typedef void (*PFN_Notify)(void*);
typedef void (*PFN_Walk)();
static void* volatile* g_ntHead;
static void** g_ntMir;           // node order seen by the previous walk (prefetch hints only)
static size_t g_ntMirN, g_ntMirCap, g_ntDist = 16;
struct NtStats {
    std::atomic<long long> walks{0}, nodes{0}, hits{0}, maxLen{0}, orderMismatch{0}, logged{0};
    std::atomic<long long> skipWalks{0}, skipActiveNodes{0}, skipAudits{0}, skipAuditFails{0};
};
static NtStats g_nt;

// ------------------------------------------------------------------------------------------------
// PostTick idle-notifier skipping (0.4.0, posttick_skip_idle=1)
// Hooks Notifier.Link / Notifier.Unlink to maintain active-node arrays for Loop A/C (vtbl[2]) and
// Loop B (vtbl[1]), classifying the 5 game resource families (and pure 0xC3 nullsubs) by their
// verified vtable slots and flag fields. Unrecognized vtables stay active conservatively.
// Periodically audits against the full linked list; any discrepancy permanently falls back to the
// lossless prefetch walk until re-enabled.
// ------------------------------------------------------------------------------------------------
struct ActiveList {
    uint8_t** items = nullptr;
    uint32_t count = 0, cap = 0;
    uintptr_t* keys = nullptr;
    uint32_t* idx = nullptr;
    uint32_t mCap = 0, mUsed = 0, mTomb = 0;

    static uint32_t hash_ptr(uintptr_t p)
    {
        uint64_t x = (uint64_t)p * 0x9E3779B97F4A7C15ull;
        return (uint32_t)(x ^ (x >> 32));
    }
    void rehash(uint32_t newCap)
    {
        HANDLE h = GetProcessHeap();
        uintptr_t* nk = (uintptr_t*)HeapAlloc(h, HEAP_ZERO_MEMORY, (size_t)newCap * sizeof(uintptr_t));
        uint32_t* ni = (uint32_t*)HeapAlloc(h, 0, (size_t)newCap * sizeof(uint32_t));
        if (!nk || !ni) {
            if (nk) HeapFree(h, 0, nk);
            if (ni) HeapFree(h, 0, ni);
            return;
        }
        const uint32_t mask = newCap - 1;
        for (uint32_t i = 0; i < count; ++i) {
            const uintptr_t k = (uintptr_t)items[i];
            uint32_t s = hash_ptr(k) & mask;
            while (nk[s]) s = (s + 1) & mask;
            nk[s] = k; ni[s] = i;
        }
        if (keys) HeapFree(h, 0, keys);
        if (idx) HeapFree(h, 0, idx);
        keys = nk; idx = ni; mCap = newCap; mUsed = count; mTomb = 0;
    }
    bool contains(const uint8_t* p) const
    {
        if (!keys || !mCap) return false;
        const uintptr_t k = (uintptr_t)p;
        const uint32_t mask = mCap - 1;
        uint32_t s = hash_ptr(k) & mask;
        for (;;) {
            const uintptr_t cur = keys[s];
            if (cur == 0) return false;
            if (cur == k) return true;
            s = (s + 1) & mask;
        }
    }
    void insert(uint8_t* p)
    {
        if (!p) return;
        if (!mCap || (uint64_t)(mUsed + mTomb + 1) * 2 >= mCap) {
            uint32_t nc = mCap ? (mUsed * 4 < mCap ? mCap : mCap * 2) : 2048u;
            rehash(nc);
        }
        if (!mCap) return;
        const uintptr_t k = (uintptr_t)p;
        const uint32_t mask = mCap - 1;
        uint32_t s = hash_ptr(k) & mask, firstTomb = UINT32_MAX;
        for (uint32_t probe = 0; probe < mCap; ++probe) {
            const uintptr_t cur = keys[s];
            if (cur == k) return;
            if (cur == 0) {
                uint32_t dst = firstTomb != UINT32_MAX ? firstTomb : s;
                if (firstTomb != UINT32_MAX) --mTomb;
                if (count == cap) {
                    uint32_t nc = cap ? cap * 2 : 1024u;
                    HANDLE h = GetProcessHeap();
                    uint8_t** np = (uint8_t**)(items ? HeapReAlloc(h, 0, items, (size_t)nc * sizeof(uint8_t*))
                                                     : HeapAlloc(h, 0, (size_t)nc * sizeof(uint8_t*)));
                    if (!np) return;
                    items = np; cap = nc;
                }
                items[count] = p;
                keys[dst] = k; idx[dst] = count;
                ++count; ++mUsed;
                return;
            }
            if (cur == 1 && firstTomb == UINT32_MAX) firstTomb = s;
            s = (s + 1) & mask;
        }
        if (firstTomb != UINT32_MAX) {
            --mTomb;
            if (count == cap) {
                uint32_t nc = cap ? cap * 2 : 1024u;
                HANDLE h = GetProcessHeap();
                uint8_t** np = (uint8_t**)(items ? HeapReAlloc(h, 0, items, (size_t)nc * sizeof(uint8_t*))
                                                 : HeapAlloc(h, 0, (size_t)nc * sizeof(uint8_t*)));
                if (!np) return;
                items = np; cap = nc;
            }
            items[count] = p;
            keys[firstTomb] = k; idx[firstTomb] = count;
            ++count; ++mUsed;
        }
    }
    void remove(const uint8_t* p)
    {
        if (!p || !keys || !mCap) return;
        const uintptr_t k = (uintptr_t)p;
        const uint32_t mask = mCap - 1;
        uint32_t s = hash_ptr(k) & mask;
        for (;;) {
            const uintptr_t cur = keys[s];
            if (cur == 0) return;
            if (cur == k) {
                const uint32_t i = idx[s];
                keys[s] = 1; ++mTomb; --mUsed;
                uint8_t* last = items[--count];
                if (i < count) {
                    items[i] = last;
                    const uintptr_t lk = (uintptr_t)last;
                    uint32_t ls = hash_ptr(lk) & mask;
                    while (keys[ls] != lk) ls = (ls + 1) & mask;
                    idx[ls] = i;
                }
                return;
            }
            s = (s + 1) & mask;
        }
    }
    void clear()
    {
        count = 0; mUsed = 0; mTomb = 0;
        if (keys && mCap) memset(keys, 0, (size_t)mCap * sizeof(uintptr_t));
    }
};

typedef void (*PFN_NotifMut)(uint8_t*);
static PFN_NotifMut o_NotifLink, o_NotifUnlink;
static CRITICAL_SECTION* g_notifCs;
static void *g_ptFnTexMap, *g_ptFnBufMap[2], *g_ptFnIbMap, *g_ptFnCbUpload;
static ActiveList g_activeA, g_activeB;   // A = Loop A/C (vtbl[2]), B = Loop B (vtbl[1]); protected by g_notifCs
static bool g_skipSeeded, g_skipFallback, g_inSkipWalk, g_skipUnlinkedInWalk;
static uint32_t g_skipSinceAudit;
static const uint32_t kSkipAuditEvery = 600;
#ifdef SWIFTCAST_SELFTEST
static bool g_ptSkipForceAudit;
#endif
static HookDef kHookNotifLink = {"Notifier.Link", 0, 6, -1, 0, aob::P_NOTIF_LINK, -1};
static HookDef kHookNotifUnlink = {"Notifier.Unlink", 0, 6, -1, 0, aob::P_NOTIF_UNLINK, -1};
static std::atomic<bool> g_ptSkipResetReq{false};

static inline void pt_node_need(const uint8_t* node, bool* needA, bool* needB)
{
    void** vt = *(void***)node;
    const void* f1 = vt[1];
    const void* f2 = vt[2];
    const bool ret1 = !f1 || *(const uint8_t*)f1 == 0xC3;
    const bool ret2 = !f2 || *(const uint8_t*)f2 == 0xC3;
    if (f1 == g_ptFnTexMap) {
        const uint32_t fl = *(const uint32_t*)(node + 60);
        *needB = !ret1 && ((fl & 0x100010u) == 0x100010u);
        *needA = !ret2 && (((fl & 0x100010u) == 0x100010u) || (fl & 0x2000u) != 0);
        return;
    }
    if (f1 == g_ptFnBufMap[0] || f1 == g_ptFnBufMap[1]) {
        const bool a = (*(const uint32_t*)(node + 28) & 0x11u) != 0;
        *needB = !ret1 && a; *needA = !ret2 && a;
        return;
    }
    if (f1 == g_ptFnIbMap) {
        const uint32_t fl = *(const uint32_t*)(node + 32);
        const bool a = (fl & 0x11u) != 0 && (fl & 0x40u) == 0;
        *needB = !ret1 && a; *needA = !ret2 && a;
        return;
    }
    if (f2 == g_ptFnCbUpload) {
        *needB = !ret1;
        *needA = !ret2 && (*(const uint32_t*)(node - 20) & 0x4000u) != 0;
        return;
    }
    *needB = !ret1;
    *needA = !ret2;
}

static void pt_skip_clear_unlocked(bool fallback)
{
    g_skipFallback = fallback;
    g_skipSeeded = false;
    g_skipSinceAudit = 0;
    g_activeA.clear();
    g_activeB.clear();
}

static void pt_skip_seed_locked()
{
    g_activeA.clear();
    g_activeB.clear();
    for (uint8_t* n = (uint8_t*)*g_ntHead; n; n = ((uint8_t**)n)[2]) {
        bool a = false, b = false;
        pt_node_need(n, &a, &b);
        if (a) g_activeA.insert(n);
        if (b) g_activeB.insert(n);
    }
    g_skipSeeded = true;
    g_skipSinceAudit = 0;
}

static bool pt_skip_audit_locked(uint32_t* seenAOut, uint32_t* seenBOut)
{
    uint32_t seenA = 0, seenB = 0;
    bool match = true;
    for (uint8_t* n = (uint8_t*)*g_ntHead; n; n = ((uint8_t**)n)[2]) {
        bool a = false, b = false;
        pt_node_need(n, &a, &b);
        if (a) { ++seenA; if (!g_activeA.contains(n)) match = false; }
        if (b) { ++seenB; if (!g_activeB.contains(n)) match = false; }
    }
    if (seenA != g_activeA.count || seenB != g_activeB.count) match = false;
    *seenAOut = seenA; *seenBOut = seenB;
    return match;
}

static void hk_NotifLink(uint8_t* node)
{
    EnterCriticalSection(g_notifCs);
    o_NotifLink(node);
    if (!g_ptSkipResetReq.load(std::memory_order_acquire) && g_skipSeeded && !g_skipFallback && g_feat[F_PTSKIP].on.load(std::memory_order_acquire)) {
        bool a = false, b = false;
        pt_node_need(node, &a, &b);
        if (a) g_activeA.insert(node);
        if (b) g_activeB.insert(node);
    }
    LeaveCriticalSection(g_notifCs);
}

static void hk_NotifUnlink(uint8_t* node)
{
    EnterCriticalSection(g_notifCs);
    o_NotifUnlink(node);
    if (g_inSkipWalk) g_skipUnlinkedInWalk = true;
    if (g_skipSeeded || g_inSkipWalk) {
        g_activeA.remove(node);
        g_activeB.remove(node);
    }
    LeaveCriticalSection(g_notifCs);
}

static bool pt_skip_setup(uint8_t* base)
{
    if (!g_feat[F_POSTTICK].installed || !g_res.ok[aob::T_PTSKIP] || g_res.im.base != base) {
        logf("pt_skip: %s - NOT hooked", !g_feat[F_POSTTICK].installed ? "needs posttick_prefetch" : g_res.why[aob::T_PTSKIP]);
        return false;
    }
    g_notifCs = (CRITICAL_SECTION*)(base + g_res.notifCs);
    g_ptFnTexMap = base + g_res.fnTexMap;
    g_ptFnBufMap[0] = base + g_res.fnBufMap[0];
    g_ptFnBufMap[1] = base + g_res.fnBufMap[1];
    g_ptFnIbMap = base + g_res.fnIbMap;
    g_ptFnCbUpload = base + g_res.fnCbUpload;
    o_NotifLink = (PFN_NotifMut)install_hook(base, kHookNotifLink, (void*)&hk_NotifLink);
    o_NotifUnlink = o_NotifLink ? (PFN_NotifMut)install_hook(base, kHookNotifUnlink, (void*)&hk_NotifUnlink) : nullptr;
    if (!o_NotifUnlink) {
        if (o_NotifLink) {   // Link hook failed at Unlink: keep trampoline unconditionally via OFF state
            logf("pt_skip: Unlink hook failed - running original Link path");
        }
        return false;
    }
    feat_add_patch(F_PTSKIP, base + kHookNotifLink.rva);
    feat_add_patch(F_PTSKIP, base + kHookNotifUnlink.rva);
    g_ptSkipResetReq.store(false, std::memory_order_relaxed);
    pt_skip_clear_unlocked(false);
    feat_ready(F_PTSKIP, true);
    feat_track(F_PTSKIP);
    logf("pt_skip: Notifier.Link +0x%X / Unlink +0x%X hooked (active-list skip + %u-walk audit)",
         kHookNotifLink.rva, kHookNotifUnlink.rva, kSkipAuditEvery);
    return true;
}

static void nt_grow(void*** v, size_t* cap, size_t need)
{
    if (need > ((size_t)1 << 22)) return;
    size_t nc = *cap ? *cap : 1024;
    while (nc < need) nc *= 2;
    void** p = (void**)(*v ? HeapReAlloc(GetProcessHeap(), 0, *v, nc * sizeof(void*)) : HeapAlloc(GetProcessHeap(), 0, nc * sizeof(void*)));
    if (p) { *v = p; *cap = nc; }
}

template <int Lines> static inline void nt_pf(const void* p)
{
    const char* c = (const char*)p;
    _mm_prefetch(c, _MM_HINT_T0);
    if (Lines > 1) _mm_prefetch(c + 64, _MM_HINT_T0);
    if (Lines > 2) _mm_prefetch(c + 128, _MM_HINT_T0);
}

#ifdef VERIFY_EQUIVALENCE
static void** g_ntExp;
static size_t g_ntExpCap;
static void nt_order_mismatch(size_t i, const void* got, const void* want)
{
    g_nt.orderMismatch.fetch_add(1);
    g_verifyFail.store(true);
    if (g_nt.logged.fetch_add(1) < 5) logf("VERIFY MISMATCH posttick: walk position %zu visited %p, read-only pre-walk had %p", i, got, want);
}
static FStats g_vPtSkip;
#endif

template <int Slot, int Lines>
static void nt_walk()
{
    feat_seen(F_POSTTICK);
    const bool wantSkip = g_feat[F_PTSKIP].installed && g_feat[F_PTSKIP].on.load(std::memory_order_seq_cst) != 0;
    if (g_ptSkipResetReq.exchange(false, std::memory_order_acq_rel)) pt_skip_clear_unlocked(false);
    if (wantSkip && !g_skipFallback) {
        if (!g_skipSeeded) pt_skip_seed_locked();
        bool force = false;
#ifdef SWIFTCAST_SELFTEST
        if (g_ptSkipForceAudit) { force = true; g_ptSkipForceAudit = false; }
#endif
#ifdef VERIFY_EQUIVALENCE
        const long long vIdx = g_vPtSkip.calls.fetch_add(1, std::memory_order_relaxed);
        const bool doVerify = (g_cfg.verifyMaxCalls <= 0 || vIdx < g_cfg.verifyMaxCalls);
#else
        const bool doVerify = false;
#endif
        if (doVerify || force || ++g_skipSinceAudit >= kSkipAuditEvery) {
            g_skipSinceAudit = 0;
            nt_add(g_nt.skipAudits, 1);
            uint32_t sA = 0, sB = 0;
            bool eq = pt_skip_audit_locked(&sA, &sB);
#if defined(VERIFY_EQUIVALENCE) && defined(SWIFTCAST_SELFTEST)
            if (g_finTestCorrupt & 256) eq = false;
#endif
#ifdef VERIFY_EQUIVALENCE
            if (doVerify) {
                g_vPtSkip.verified.fetch_add(1, std::memory_order_relaxed);
                if (!eq) {
                    g_vPtSkip.mismatches.fetch_add(1);
                    g_verifyFail.store(true);
                    if (g_vPtSkip.logged.fetch_add(1) < g_cfg.verifyLogMax)
                        logf("VERIFY MISMATCH posttick_skip_idle: list (%u/%u) != tracked (%u/%u)", sA, sB, g_activeA.count, g_activeB.count);
                } else {
                    g_vPtSkip.ok.fetch_add(1, std::memory_order_relaxed);
                }
            }
#endif
            if (!eq) {
                nt_add(g_nt.skipAuditFails, 1);
                logf("pt_skip: audit mismatch (list %u/%u vs active %u/%u) - falling back to lossless prefetch",
                     sA, sB, g_activeA.count, g_activeB.count);
                g_skipFallback = true;
                g_skipSeeded = false;
                g_activeA.clear();
                g_activeB.clear();
                g_feat[F_PTSKIP].on.store(0, std::memory_order_seq_cst);
                goto lossless_walk;
            }
        }
#ifndef VERIFY_EQUIVALENCE
        {
            const ActiveList& L = (Slot == 1) ? g_activeB : g_activeA;
            const uint32_t cnt = L.count;
            if (cnt > g_ntMirCap) nt_grow(&g_ntMir, &g_ntMirCap, cnt);
            if (cnt > g_ntMirCap) goto lossless_walk;
            feat_seen(F_PTSKIP);
            if (cnt) memcpy(g_ntMir, L.items, (size_t)cnt * sizeof(void*));
            g_ntMirN = 0;
            void** snap = g_ntMir;
            g_inSkipWalk = true;
            g_skipUnlinkedInWalk = false;
            for (uint32_t j = 0; j < 8 && j < cnt; ++j) nt_pf<Lines>(snap[j]);
            for (uint32_t j = 0; j < cnt; ++j) {
                if (j + 8 < cnt) nt_pf<Lines>(snap[j + 8]);
                uint8_t* nd = (uint8_t*)snap[j];
                if (g_skipUnlinkedInWalk && !L.contains(nd)) continue;
                ((PFN_Notify)(*(void***)nd)[Slot])(nd);
            }
            g_inSkipWalk = false;
            nt_add(g_nt.skipWalks, 1);
            nt_add(g_nt.skipActiveNodes, (long long)cnt);
            nt_add(g_nt.walks, 1);
            return;
        }
#else
        feat_seen(F_PTSKIP);
#endif
    }
lossless_walk:
#ifdef VERIFY_EQUIVALENCE
    // Read-only pre-walk: the order the original loop visits when no callback changes the list.
    size_t ne = 0;
    bool expOk = true;
    for (void* n = *g_ntHead; n; n = ((void**)n)[2]) {
        if (ne == g_ntExpCap) nt_grow(&g_ntExp, &g_ntExpCap, ne + 1);
        if (ne == g_ntExpCap) { expOk = false; break; }
        g_ntExp[ne++] = n;
    }
#endif
    void** mir = g_ntMir;
    const size_t m = g_ntMirN, cap = g_ntMirCap, D = g_ntDist;
    for (size_t j = 0; j < D && j < m; ++j) nt_pf<Lines>(mir[j]);
    size_t i = 0;
    long long hits = 0;
    for (void* n = *g_ntHead; n; n = ((void**)n)[2], ++i) {      // next is read after the call, as in the original
        if (i + D < m) nt_pf<Lines>(mir[i + D]);
        if (i < cap) { hits += (i < m && mir[i] == n); mir[i] = n; }
#ifdef VERIFY_EQUIVALENCE
        if (expOk && (i >= ne || g_ntExp[i] != n)) nt_order_mismatch(i, n, i < ne ? g_ntExp[i] : nullptr);
#endif
        ((PFN_Notify)(*(void***)n)[Slot])(n);
    }
#ifdef VERIFY_EQUIVALENCE
    if (expOk && i != ne) nt_order_mismatch(i, nullptr, i < ne ? g_ntExp[i] : nullptr);
#endif
    g_ntMirN = i < cap ? i : cap;
    if (i > cap) nt_grow(&g_ntMir, &g_ntMirCap, i);
    nt_add(g_nt.walks, 1);
    nt_add(g_nt.nodes, (long long)i);
    nt_add(g_nt.hits, hits);
    if ((long long)i > g_nt.maxLen.load(std::memory_order_relaxed)) g_nt.maxLen.store((long long)i, std::memory_order_relaxed);
}

static PFN_Walk nt_pick(int slot, int lines)
{
    if (slot == 1) return lines <= 1 ? &nt_walk<1, 1> : lines == 2 ? &nt_walk<1, 2> : &nt_walk<1, 3>;
    return lines <= 1 ? &nt_walk<2, 1> : lines == 2 ? &nt_walk<2, 2> : &nt_walk<2, 3>;
}

// The verified bytes are the whole loop, from the head load to the last jnz; the loop exit is the next byte.
static bool site_ok(uint8_t* base, const SiteDef& s)
{
    return s.rva && s.contRva == s.rva + s.len && g_res.im.base == base && aob::match_at(g_res.im, s.rva, aob::g_pats[s.pat]) &&
           aob::rip_target(g_res.im, s.rva, 3, 7) == kNotifierHeadRva;
}

// Mid-function patch: the loop's 7-byte head load "mov rbx,[rip+head]" -> jmp switch. The switch holds either
//   walk stub:  mov rax, walk ; call rax ; xor ebx, ebx ; jmp [rip] -> cont (the loop exit; the self-test passes a landing pad)
//   original:   mov rbx, [rip+head] (relocated) ; jmp [rip] -> site + 7 (the rest of the original loop)
// The patch covers exactly one instruction, so no branch of the function can land inside it.
static bool install_site(uint8_t* base, const SiteDef& s, PFN_Walk fn, const void* cont)
{
    uint8_t* at = base + s.rva;
    if (!site_ok(base, s)) { logf("site %s: bytes mismatch at %p - NOT patched", s.name, at); return false; }
    uint8_t* st = stub_alloc(base, 32);
    uint8_t* og = stub_alloc(base, 32);
    if (!st || !og) { logf("site %s: no near stub memory - NOT patched", s.name); return false; }
    st[0] = 0x48; st[1] = 0xB8; memcpy(st + 2, &fn, 8);          // mov rax, imm64
    st[10] = 0xFF; st[11] = 0xD0;                                // call rax
    st[12] = 0x31; st[13] = 0xDB;                                // xor ebx, ebx  (the original loop exits with rbx == 0)
    write_abs_jmp(st + 14, cont);                                // jmp [rip+0] -> loop exit
    og[0] = 0x48; og[1] = 0x8B; og[2] = 0x1D;                    // mov rbx, [rip+disp32] -> the notifier head
    int32_t d;
    if (!rel32(og + 7, base + kNotifierHeadRva, &d)) { logf("site %s: head out of range - NOT patched", s.name); return false; }
    memcpy(og + 3, &d, 4);
    write_abs_jmp(og + 7, at + 7);
    FlushInstructionCache(GetCurrentProcess(), st, 28);
    FlushInstructionCache(GetCurrentProcess(), og, 21);
    uint8_t* sw = make_switch(base, st);
    if (!sw || !patch_rel32(at, 0xE9, sw, 7)) { logf("site %s: patch failed - NOT patched", s.name); return false; }
    feat_add_slot(F_POSTTICK, (void* volatile*)(sw + 8), st, og);
    feat_add_patch(F_POSTTICK, at);
    logf("site %s: patched at %p (switch %p: walk stub %p / original head %p, resumes at %p)", s.name, at, sw, st, og, cont);
    return true;
}

// All three loops or none. 'landing' != nullptr only in the self-test.
static int posttick_setup(uint8_t* base, const void* landing)
{
    if (!g_res.ok[aob::T_POSTTICK] || !site_ok(base, kSiteA) || !site_ok(base, kSiteC) || !site_ok(base, kSiteB)) {
        logf("posttick: loops not resolved or changed since resolution (%s) - NOT patched", g_res.why[aob::T_POSTTICK]);
        return 0;
    }
    g_ntHead = (void* volatile*)(base + kNotifierHeadRva);
    g_ntDist = (size_t)(g_cfg.ptDist < 1 ? 1 : g_cfg.ptDist > 64 ? 64 : g_cfg.ptDist);
    const int lines = g_cfg.ptLines < 1 ? 1 : g_cfg.ptLines > 3 ? 3 : g_cfg.ptLines;
    nt_grow(&g_ntMir, &g_ntMirCap, 4096);
    int n = 0;
    n += install_site(base, kSiteA, nt_pick(2, lines), landing ? landing : base + kSiteA.contRva);
    n += install_site(base, kSiteC, nt_pick(2, lines), landing ? landing : base + kSiteC.contRva);
    n += install_site(base, kSiteB, nt_pick(1, lines), landing ? landing : base + kSiteB.contRva);
    logf("posttick: %d/3 loops patched, prefetch distance %zu, %d line(s) per node", n, g_ntDist, lines);
    if (n == 3) { feat_ready(F_POSTTICK, true); feat_track(F_POSTTICK); }
    else {   // all three or none: a partly patched set is switched to the original head loads
        FeatState& f = g_feat[F_POSTTICK];
        for (int i = 0; i < f.nslot; ++i) InterlockedExchangePointer((PVOID volatile*)f.slot[i], f.tramp[i]);
        if (n) logf("posttick: only %d/3 loops patched - all switched to the original code", n);
    }
    return n;
}

static void posttick_bind(const aob::Result& r)
{
    SiteDef* sites[3] = {&kSiteA, &kSiteC, &kSiteB};
    kNotifierHeadRva = r.ok[aob::T_POSTTICK] ? r.ptHead : 0u;
    for (int i = 0; i < 3; ++i) {
        sites[i]->rva = r.ok[aob::T_POSTTICK] ? r.ptLoop[i] : 0u;
        sites[i]->len = (uint8_t)(r.ok[aob::T_POSTTICK] ? r.ptLen[i] : 0);
        sites[i]->contRva = sites[i]->rva ? sites[i]->rva + sites[i]->len : 0;
    }
}
static bool posttick_install(uint8_t* base, const CpuCaps&) { return posttick_setup(base, nullptr) == 3; }
static void posttick_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_POSTTICK]) logf("aob: posttick loops A/C/B +0x%X/+0x%X/+0x%X in fn +0x%X, notifier head +0x%X", r.ptLoop[0], r.ptLoop[1],
                                    r.ptLoop[2], r.ptFunc, r.ptHead);
}
static void posttick_on_toggle(bool)
{
    g_ptSkipResetReq.store(true, std::memory_order_release);
}
static const FeatureOps kOps_Posttick = {posttick_bind, posttick_install, nullptr, posttick_on_toggle, nullptr, nullptr, nullptr, nullptr, posttick_log_res, nullptr, nullptr
#ifdef VERIFY_EQUIVALENCE
    , nullptr
#endif
};

static void pt_skip_bind(const aob::Result& r)
{
    kHookNotifLink.rva = r.ok[aob::T_PTSKIP] ? r.notifLink : 0u;
    kHookNotifUnlink.rva = r.ok[aob::T_PTSKIP] ? r.notifUnlink : 0u;
}
static bool pt_skip_install(uint8_t* base, const CpuCaps&) { return pt_skip_setup(base); }
static int pt_skip_requested() { return g_cfg.posttick && g_cfg.ptSkipIdle; }
static bool pt_skip_installed() { return o_NotifUnlink != nullptr; }
static void ptskip_log_res(const aob::Result& r)
{
    if (r.ok[aob::T_PTSKIP]) logf("aob: pt_skip Link +0x%X Unlink +0x%X CS +0x%X callbacks Tex +0x%X Buf +0x%X/+0x%X IB +0x%X CB +0x%X",
                                  r.notifLink, r.notifUnlink, r.notifCs, r.fnTexMap, r.fnBufMap[0], r.fnBufMap[1], r.fnIbMap, r.fnCbUpload);
}
static bool ptskip_custom_toggle(bool on)
{
    // Never touch g_notifCs here: DllMain / UI may call feature_set before game CRT/cs init,
    // and nt_walk consumes g_ptSkipResetReq while holding g_notifCs.
    g_ptSkipResetReq.store(true, std::memory_order_release);
    g_feat[F_PTSKIP].on.store(on ? 1 : 0, std::memory_order_seq_cst);
    logf("runtime: %s %s", kFeat[F_PTSKIP].key, on ? "ON (active-node skip + periodic audit)" : "OFF (lossless prefetch walk)");
    return true;
}
#ifdef VERIFY_EQUIVALENCE
static FStats* pt_skip_fstats() { return &g_vPtSkip; }
#endif
static const FeatureOps kOps_PtSkip = {pt_skip_bind, pt_skip_install, pt_skip_requested, nullptr, "pt_skip", "ptSkip", pt_skip_installed, nullptr, ptskip_log_res, ptskip_custom_toggle, nullptr
#ifdef VERIFY_EQUIVALENCE
    , pt_skip_fstats
#endif
};
