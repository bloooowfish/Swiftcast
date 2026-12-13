// alloc_opt.h - Lock-scope reduction for Client::Graphics::AllocatorPool and Client::Graphics::AllocatorHeap.
// Shared by swiftcast.cpp and test/v04_selftest.cpp. Part of source_hash (build.ps1).
//
// Invariants (all verified against IDA on Bench and Retail):
//   * 100% identical block headers, slab/chunk data structures, bitmasks, and statistics compared to the originals;
//     blocks allocated while ON can be freed while OFF and vice versa.
//   * pool_realloc  (0x14034ECA0): queries GetSize under CS(a1+344), then Allocate + memcpy + Free outside the outer lock.
//   * pool_free     (0x14034ED60): performs pool bookkeeping under CS(a1+344), then invokes parent->Free outside CS for both
//                                  non-pool (>128 B) blocks and emptied 16 KB pool chunks.
//   * heap_alloc    (0x14034FCC0): requests larger than max(initSlab, growSlab) - 1024 with valid alignment allocate
//                                  directly from parent outside CS(a1+96) using the exact 0xFFFF direct-block header.
//   * heap_realloc  (0x14034FEA0): reads *(ptr-32) size header, Allocate + memcpy + Free outside CS(a1+96).
//   * heap_free     (0x14034FF50): 0xFFFF direct allocations free directly through parent outside CS(a1+96); slab frees
//                                  do slab bookkeeping under CS(a1+96) and free emptied slabs through parent outside CS.
#pragma once
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include <intrin.h>

namespace allocopt {

typedef void* (*PFN_VtAlloc)(void* a1, size_t size, size_t align);
typedef void (*PFN_VtFree)(void* a1, void* ptr);
typedef size_t (*PFN_VtGetSize)(void* a1, const void* ptr);

static inline void* vt_alloc(void* a1, size_t size, size_t align)
{
    void** vt = *(void***)a1;
    return ((PFN_VtAlloc)vt[2])(a1, size, align);   // +0x10
}
static inline void vt_free(void* a1, void* ptr)
{
    void** vt = *(void***)a1;
    ((PFN_VtFree)vt[4])(a1, ptr);                    // +0x20
}
static inline size_t vt_getsize(void* a1, const void* ptr)
{
    void** vt = *(void***)a1;
    return ((PFN_VtGetSize)vt[9])(a1, ptr);          // +0x48
}

// ---- AllocatorPool (CS at a1 + 344, parent at *(a1 + 264)) ----

static inline void* pool_realloc(uint8_t* a1, void* a2, size_t a3, size_t a4)
{
    if (a3 == 0) {
        vt_free(a1, a2);
        return nullptr;
    }
    size_t oldSz = 0;
    if (a2) {
        CRITICAL_SECTION* cs = (CRITICAL_SECTION*)(a1 + 344);
        EnterCriticalSection(cs);
        oldSz = vt_getsize(a1, a2);
        LeaveCriticalSection(cs);
    }
    void* nv = vt_alloc(a1, a3, a4);
    if (nv && a2) {
        memcpy(nv, a2, a3 < oldSz ? a3 : oldSz);
        vt_free(a1, a2);
    }
    return nv;
}

static inline void* pool_free_impl(uint8_t* a1, void* a2, bool* wasPoolOut = nullptr, bool* chunkFreedOut = nullptr)
{
    if (!a2) return nullptr;
    CRITICAL_SECTION* cs = (CRITICAL_SECTION*)(a1 + 344);
    void* deferred = nullptr;
    bool wasPool = false, chunkFreed = false;
    EnterCriticalSection(cs);
    const uintptr_t pAddr = (uintptr_t)a2 & ~(uintptr_t)0x3FFu;
    uint64_t* v4 = (uint64_t*)pAddr;
    const uint32_t v5 = *(const uint32_t*)(pAddr + 0x1C);
    const uint8_t* chunks = *(const uint8_t* const*)(a1 + 272);
    const uint8_t* cBase;
    if (*(const uint32_t*)(a1 + 304) > v5 &&
        (cBase = *(const uint8_t* const*)(chunks + 48ull * v5 + 16)) != nullptr &&
        (uintptr_t)((const uint8_t*)a2 - cBase) < 0x4000u)
    {
        wasPool = true;
        *(uint64_t*)a2 = *(uint64_t*)(pAddr + 0x20);
        int v7 = *(int*)(pAddr + 0x14);
        *(uint64_t*)(pAddr + 0x20) = (uint64_t)a2;
        if (v7 == 0) {
            const uint32_t binOff = (((*(const uint32_t*)(pAddr + 0x10) - 1u) >> 2) & 0x3FFFFFFEu) + 1u;
            uint64_t* head = *(uint64_t**)(a1 + 8ull * binOff + 8);
            v4[0] = (uint64_t)head;
            v4[1] = head[1];
            head[1] = pAddr;
            *(uint64_t*)v4[1] = pAddr;
            v7 = *(int*)(pAddr + 0x14);
        }
        *(int*)(pAddr + 0x14) = v7 + 1;
        *(uint64_t*)(a1 + 320) -= *(const uint32_t*)(pAddr + 0x10);
        if (*(int*)(pAddr + 0x14) == *(int*)(pAddr + 0x18)) {
            *(uint64_t*)(v4[0] + 8) = v4[1];
            *(uint64_t*)v4[1] = v4[0];
            const uint32_t v9 = *(const uint32_t*)(pAddr + 0x1C);
            v4[1] = pAddr;
            v4[0] = pAddr;
            uint8_t* v10 = *(uint8_t**)(a1 + 272) + 48ull * v9;
            uint64_t* ch = (uint64_t*)v10;
            v4[1] = ch[3];
            int v11 = *(int*)(v10 + 40);
            ch[3] = pAddr;
            if (v11 == 0) {
                uint64_t* head = *(uint64_t**)(a1 + 280);
                const uint64_t v13 = head[0];
                ch[1] = (uint64_t)head;
                ch[0] = v13;
                *(uint64_t*)(v13 + 8) = (uint64_t)v10;
                *(uint64_t*)ch[1] = (uint64_t)v10;
                v11 = *(int*)(v10 + 40);
            }
            const int v14 = v11 + 1;
            *(int*)(v10 + 40) = v14;
            if (v14 == 16) {
                *(uint64_t*)(ch[0] + 8) = ch[1];
                *(uint64_t*)ch[1] = ch[0];
                deferred = (void*)ch[2];
                ch[0] = (uint64_t)v10;
                ch[1] = (uint64_t)v10;
                ch[2] = 0;
                const uint64_t v16 = *(uint64_t*)(a1 + 296);
                *(uint64_t*)(a1 + 312) -= 0x4000ull;
                ch[1] = v16;
                *(uint64_t*)(a1 + 296) = (uint64_t)v10;
                chunkFreed = deferred != nullptr;
            }
        }
    } else {
        deferred = a2;
    }
    LeaveCriticalSection(cs);
    if (wasPoolOut) *wasPoolOut = wasPool;
    if (chunkFreedOut) *chunkFreedOut = chunkFreed;
    if (deferred) vt_free(*(void**)(a1 + 264), deferred);
    return deferred;
}

// ---- AllocatorHeap (CS at a1 + 96, parent at *(a1 + 8)) ----

static inline int heap_bin(uint64_t sz)
{
    unsigned long msb = 0;
    if (!_BitScanReverse64(&msb, sz)) return 0;
    const int d = (int)msb - 7;
    if (d <= 0) return 0;
    return d < 23 ? d : 23;
}

static inline void heap_list_remove(uint8_t* slabDesc, uint64_t* node)
{
    if (node != (uint64_t*)node[0]) {
        *(uint64_t*)(node[0] + 8) = node[1];
        *(uint64_t*)node[1] = node[0];
        node[0] = (uint64_t)node;
        node[1] = (uint64_t)node;
        const int bin = heap_bin(node[5]);
        uint64_t* head = (uint64_t*)(*(uint64_t*)slabDesc + 16ull * bin);
        if (head[1] == (uint64_t)head) *(uint32_t*)(slabDesc + 32) &= ~(1u << bin);
    }
}

static inline bool heap_list_insert(uint8_t* slabDesc, uint64_t* node)
{
    if (node[5] >= 0x80) {
        const int bin = heap_bin(node[5]);
        uint64_t* head = (uint64_t*)(*(uint64_t*)slabDesc + 16ull * bin);
        node[0] = (uint64_t)head;
        node[1] = head[1];
        *(uint64_t*)head[1] = (uint64_t)node;
        head[1] = (uint64_t)node;
        *(uint32_t*)(slabDesc + 32) |= 1u << bin;
        return true;
    }
    node[0] = (uint64_t)node;
    node[1] = (uint64_t)node;
    return false;
}

static inline void* heap_try_direct_alloc(uint8_t* a1, size_t size, size_t align, bool* tookDirect = nullptr)
{
    if (tookDirect) *tookDirect = false;
    if (align < 8 || (align & (align - 1)) != 0) return nullptr;
    size_t v3 = size < align ? align : size;
    if (v3 > ~(size_t)7) return nullptr;
    const size_t v6 = (v3 + 7) & ~(size_t)7;
    const size_t s0 = *(const size_t*)(a1 + 80), s1 = *(const size_t*)(a1 + 88);
    const size_t maxSlab = s0 > s1 ? s0 : s1;
    if (maxSlab == 0 || (maxSlab > 1024 && v6 <= maxSlab - 1024)) return nullptr;
    if (v6 > ~(size_t)0 - align - 64) return nullptr;
    void* parent = *(void**)(a1 + 8);
    if (!parent) return nullptr;
    const uintptr_t raw = (uintptr_t)vt_alloc(parent, v6 + align + 64, 1);
    if (!raw) return nullptr;
    const uintptr_t p = (uintptr_t)(-(intptr_t)align) & (raw + align + 63);
    if (!p) {
        vt_free(parent, (void*)raw);
        return nullptr;
    }
    *(uint64_t*)(p - 64) = raw;
    *(uint64_t*)(p - 32) = v6;
    *(uint64_t*)(p - 24) = 0;
    *(uint16_t*)(p - 16) = 0xFFFFu;
    _InterlockedIncrement((volatile long*)(a1 + 72));
    if (tookDirect) *tookDirect = true;
    return (void*)p;
}

static inline void* heap_realloc(uint8_t* a1, void* a2, size_t a3, size_t a4)
{
    if (a3 == 0) {
        vt_free(a1, a2);
        return nullptr;
    }
    void* nv = vt_alloc(a1, a3, a4);
    if (nv && a2) {
        const size_t oldSz = *(const size_t*)((const uint8_t*)a2 - 32);
        memcpy(nv, a2, a3 < oldSz ? a3 : oldSz);
        vt_free(a1, a2);
    }
    return nv;
}

static inline bool heap_free_impl(uint8_t* a1, void* a2, bool* directOut = nullptr, bool* slabFreedOut = nullptr)
{
    if (directOut) *directOut = false;
    if (slabFreedOut) *slabFreedOut = false;
    if (!a2) return false;
    uint8_t* v6 = (uint8_t*)a2 - 64;
    if (*(const uint16_t*)((const uint8_t*)a2 - 16) == 0xFFFFu) {
        if (directOut) *directOut = true;
        vt_free(*(void**)(a1 + 8), *(void**)v6);
        return true;
    }
    CRITICAL_SECTION* cs = (CRITICAL_SECTION*)(a1 + 96);
    void* deferred = nullptr;
    bool slabFreed = false;
    EnterCriticalSection(cs);
    const uint32_t v5 = *(const uint16_t*)((const uint8_t*)a2 - 16);
    const uint8_t* slabs = *(const uint8_t* const*)(a1 + 16);
    uint64_t base;
    if (*(const uint32_t*)(a1 + 40) > v5 && slabs &&
        (base = *(const uint64_t*)(slabs + 40ull * v5)) != 0 &&
        (uint64_t)((uintptr_t)a2 - base) < *(const uint64_t*)(slabs + 40ull * v5 + 16))
    {
        *(uint64_t*)(a1 + 56) += *(uint64_t*)(v6 + 40) - *(uint64_t*)(v6 + 32);
        uint64_t* v10 = *(uint64_t**)(v6 + 16);
        uint8_t* v11 = (uint8_t*)slabs + 40ull * *(const uint16_t*)(v6 + 48);
        heap_list_remove(v11, (uint64_t*)v6);
        heap_list_remove(v11, v10);
        *(uint64_t*)(v11 + 24) += *(uint64_t*)(v6 + 40) - *(uint64_t*)(v6 + 32);
        v10[4] += *(uint64_t*)(v6 + 32) + 64ull;
        v10[5] += *(uint64_t*)(v6 + 32) + 64ull;
        v10[3] = *(uint64_t*)(v6 + 24);
        *(uint64_t*)(*(uint64_t*)(v6 + 24) + 16ull) = (uint64_t)v10;
        if (heap_list_insert(v11, v10) && v10[4] == v10[5] && (uint64_t*)v10[2] == v10) {
            heap_list_remove(v11, v10);
            uint64_t* sd = (uint64_t*)v11;
            *(uint64_t*)(a1 + 48) -= sd[2];
            deferred = (void*)sd[0];
            sd[1] = *(uint64_t*)(a1 + 24);
            sd[2] = 0;
            sd[3] = 0;
            sd[0] = 0;
            *(uint64_t*)(a1 + 24) = (uint64_t)v11;
            slabFreed = deferred != nullptr;
        }
        uint16_t* order = *(uint16_t**)(a1 + 32);
        uint8_t* slabArr = *(uint8_t**)(a1 + 16);
        const uint32_t v14 = *(const uint16_t*)(v11 + 36);
        const uint64_t v15 = *(const uint64_t*)(v11 + 16);
        const uint32_t v16 = *(const uint32_t*)(a1 + 40) - v14;
        uint8_t* v17 = (uint8_t*)order + 4ull * v14;
        int v18 = 0;
        uint16_t v19 = 0;
        const uint64_t v20 = (uint64_t)(v11 - slabArr) / 40ull;
        if (v15 != 0) v19 = (uint16_t)(10000ull * *(const uint64_t*)(v11 + 24) / v15);
        if ((uint16_t)v20 == 0) v19 = 0x7FFFu;
        const int v21 = (int)v16 - 1;
        if (v21 > 0) {
            do {
                if (*(uint16_t*)(v17 + 4ll * v18 + 6) <= v19) break;
                uint32_t v22;
                memcpy(&v22, v17 + 4ll * v18 + 4, 4);
                const uint16_t v23 = (uint16_t)(v18 + v14);
                memcpy(v17 + 4ll * v18, &v22, 4);
                ++v18;
                *(uint16_t*)(slabArr + 40ull * (uint16_t)v22 + 36) = v23;
            } while (v18 < v21);
        }
        if (*(uint16_t*)(v17 + 4ll * v18) != (uint16_t)v20) *(uint16_t*)(v11 + 36) = (uint16_t)(v18 + v14);
        *(uint16_t*)(v17 + 4ll * v18) = (uint16_t)v20;
        *(uint16_t*)(v17 + 4ll * v18 + 2) = v19;
    } else {
        deferred = *(void**)v6;
        if (directOut) *directOut = true;
    }
    LeaveCriticalSection(cs);
    if (slabFreedOut) *slabFreedOut = slabFreed;
    if (deferred) vt_free(*(void**)(a1 + 8), deferred);
    return true;
}

} // namespace allocopt
