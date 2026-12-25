// staging_pool.h - In-place staging reuse & lock-free SLIST_HEADER buffer pool for Client::Graphics::Kernel::DynamicBuffer.
// Shared by swiftcast.cpp and test/v05_selftest.cpp. Part of source_hash (build.ps1).
#pragma once
#include <windows.h>
#include <stdint.h>
#include <atomic>
#include "alloc_opt.h"

namespace staging {

// Safe, lock-free capacity check matching AllocatorHybrid (+0x90 = AllocatorPool, +0x08 = AllocatorHeap) without acquiring any CS.
// Returns 0 for 0xFFFF direct heap blocks or unrecognized pointers so large blocks fall back to the normal allocator path.
static inline size_t hybrid_safe_getsize(const uint8_t* alloc, const void* ptr)
{
    if (!alloc || !ptr) return 0;
    const uint8_t* pool = alloc + 0x90;
    if (*(const uint8_t* const*)(pool + 272) && *(const uint32_t*)(pool + 304)) {
        CRITICAL_SECTION* cs = (CRITICAL_SECTION*)(pool + 344);
        EnterCriticalSection(cs);
        const uint8_t* chunks = *(const uint8_t* const*)(pool + 272);
        const uint32_t maxChunks = *(const uint32_t*)(pool + 304);
        if (chunks && maxChunks) {
            const uintptr_t pAddr = (uintptr_t)ptr & ~(uintptr_t)0x3FFu;
            const uint32_t v5 = *(const uint32_t*)(pAddr + 0x1C);
            const uint8_t* cBase = (v5 < maxChunks) ? *(const uint8_t* const*)(chunks + 48ull * v5 + 16) : nullptr;
            if (cBase && (uintptr_t)((const uint8_t*)ptr - cBase) < 0x4000u) {
                const size_t blkSz = *(const uint32_t*)(pAddr + 0x10);
                LeaveCriticalSection(cs);
                return blkSz;
            }
        }
        LeaveCriticalSection(cs);
    }
    if (*(const uint16_t*)((const uint8_t*)ptr - 16) == 0xFFFFu)
        return 0;
    const uint64_t endOff = *(const uint64_t*)((const uint8_t*)ptr - 32);
    const uint64_t usedOff = *(const uint64_t*)((const uint8_t*)ptr - 24);
    return endOff > usedOff ? (size_t)(endOff - usedOff) : 0;
}

struct StagingPool {
    static const int kBuckets = 10;
    static const size_t kMinSize = 64;
    static const size_t kMaxSize = 32768;
    static constexpr USHORT kMaxPerBucket[kBuckets] = {1024, 1024, 1024, 1024, 512, 512, 256, 128, 64, 64};
    static const long long kBatchFlush = 4096;

    enum StatIdx { S_REUSED = 0, S_HITS, S_MISSES, S_PUSHES, S_OVERFLOWS, S_REGHITS, S_COUNT };

    static const size_t kRegCap = 32768;
    static const size_t kRegMaxProbe = 32;
    static const uint64_t kRegPtrMask = 0x0000FFFFFFFFFFF0ull;
    static const uint64_t kRegTagMask = 0xFull;
    static const uint64_t kRegTombTag = 0xFull;

    struct alignas(64) Bucket {
        SLIST_HEADER head;
    };

    Bucket buckets[kBuckets];
    alignas(64) std::atomic<long long> reused{0};
    alignas(64) std::atomic<long long> poolHits{0};
    alignas(64) std::atomic<long long> poolMisses{0};
    alignas(64) std::atomic<long long> poolPushes{0};
    alignas(64) std::atomic<long long> poolOverflows{0};
    alignas(64) std::atomic<long long> regHits{0};
    alignas(64) std::atomic<uint32_t> regEpoch{1};
    alignas(64) std::atomic<uint64_t> reg[kRegCap];

    static constexpr size_t kSizes[kBuckets] = {64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768};

    void init()
    {
        for (int i = 0; i < kBuckets; ++i) InitializeSListHead(&buckets[i].head);
        regEpoch.store(1u, std::memory_order_relaxed);
        for (size_t i = 0; i < kRegCap; ++i) reg[i].store(0u, std::memory_order_relaxed);
    }

    static inline size_t reg_hash(const void* ptr)
    {
        uint64_t x = (uint64_t)(uintptr_t)ptr >> 4;
        x ^= x >> 33;
        x *= 0xff51afd7ed558ccdull;
        x ^= x >> 33;
        return (size_t)(x & (kRegCap - 1));
    }

    inline uint16_t cur_epoch() const
    {
        const uint32_t e = regEpoch.load(std::memory_order_acquire) & 0xFFFFu;
        return (uint16_t)(e ? e : 1u);
    }

    inline void bump_epoch()
    {
        const uint32_t next = regEpoch.fetch_add(1u, std::memory_order_acq_rel) + 1u;
        if ((next & 0xFFFFu) == 0u) regEpoch.fetch_add(1u, std::memory_order_acq_rel);
    }

    inline size_t reg_lookup(const void* ptr) const
    {
        if (!ptr || (((uintptr_t)ptr & 15u) != 0) || ((uintptr_t)ptr > kRegPtrMask)) return 0;
        const uint64_t key = (uint64_t)(uintptr_t)ptr;
        const uint16_t ep = cur_epoch();
        const size_t h = reg_hash(ptr);
        for (size_t i = 0; i < kRegMaxProbe; ++i) {
            const uint64_t val = reg[(h + i) & (kRegCap - 1)].load(std::memory_order_acquire);
            if (val == 0u) return 0;
            const uint64_t tag = val & kRegTagMask;
            if (tag == kRegTombTag) continue;
            if ((val & kRegPtrMask) == key && (uint16_t)(val >> 48) == ep && tag >= 1u && tag <= (uint64_t)kBuckets)
                return kSizes[tag - 1u];
        }
        return 0;
    }

    inline void reg_insert(const void* ptr, size_t allocSz)
    {
        if (!ptr || (((uintptr_t)ptr & 15u) != 0) || ((uintptr_t)ptr > kRegPtrMask)) return;
        const int b = bucket_for_alloc(allocSz);
        if (b < 0 || kSizes[b] != allocSz) return;
        const uint64_t key = (uint64_t)(uintptr_t)ptr;
        const uint16_t ep = cur_epoch();
        const uint64_t newVal = ((uint64_t)ep << 48) | key | (uint64_t)(b + 1);
        const size_t h = reg_hash(ptr);
        size_t firstReuse = kRegCap;
        uint64_t firstReuseVal = 0;
        for (size_t i = 0; i < kRegMaxProbe; ++i) {
            const size_t idx = (h + i) & (kRegCap - 1);
            uint64_t val = reg[idx].load(std::memory_order_acquire);
            if (val == 0u) {
                if (firstReuse == kRegCap) { firstReuse = idx; firstReuseVal = val; }
                break;
            }
            const uint64_t tag = val & kRegTagMask;
            if (tag != kRegTombTag && (val & kRegPtrMask) == key) {
                reg[idx].store(newVal, std::memory_order_release);
                return;
            }
            if (firstReuse == kRegCap && (tag == kRegTombTag || (uint16_t)(val >> 48) != ep)) {
                firstReuse = idx;
                firstReuseVal = val;
            }
        }
        if (firstReuse != kRegCap) {
            uint64_t expected = firstReuseVal;
            if (reg[firstReuse].compare_exchange_strong(expected, newVal, std::memory_order_acq_rel, std::memory_order_acquire))
                return;
        }
        for (size_t i = 0; i < kRegMaxProbe; ++i) {
            const size_t idx = (h + i) & (kRegCap - 1);
            uint64_t val = reg[idx].load(std::memory_order_acquire);
            const uint64_t tag = val & kRegTagMask;
            if (val == 0u || tag == kRegTombTag || (uint16_t)(val >> 48) != ep) {
                if (reg[idx].compare_exchange_strong(val, newVal, std::memory_order_acq_rel, std::memory_order_acquire))
                    return;
            }
        }
    }

    inline void reg_erase(const void* ptr)
    {
        if (!ptr || (((uintptr_t)ptr & 15u) != 0) || ((uintptr_t)ptr > kRegPtrMask)) return;
        const uint64_t key = (uint64_t)(uintptr_t)ptr;
        const size_t h = reg_hash(ptr);
        for (size_t i = 0; i < kRegMaxProbe; ++i) {
            const size_t idx = (h + i) & (kRegCap - 1);
            uint64_t val = reg[idx].load(std::memory_order_acquire);
            if (val == 0u) return;
            const uint64_t tag = val & kRegTagMask;
            if (tag == kRegTombTag) continue;
            if ((val & kRegPtrMask) == key) {
                reg[idx].compare_exchange_strong(val, kRegTombTag, std::memory_order_acq_rel, std::memory_order_relaxed);
                return;
            }
        }
    }

    inline size_t fast_getsize(const uint8_t* alloc, const void* ptr)
    {
        if (const size_t rc = reg_lookup(ptr)) {
            add_stat(S_REGHITS);
            return rc;
        }
        return hybrid_safe_getsize(alloc, ptr);
    }

    inline void* alloc_block(void* alloc, size_t sz)
    {
        size_t allocSz = sz;
        void* p = try_pop(sz, &allocSz);
        if (!p) {
            p = allocopt::vt_alloc(alloc, allocSz, 16);
            if (p && allocSz <= kMaxSize) reg_insert(p, allocSz);
        }
        return p;
    }

    inline void free_block(void* alloc, void* ptr)
    {
        if (!ptr) return;
        reg_erase(ptr);
        if (alloc) allocopt::vt_free(alloc, ptr);
    }

    inline void flush_stat_array(const long long* c)
    {
        if (c[S_REUSED])    reused.fetch_add(c[S_REUSED], std::memory_order_relaxed);
        if (c[S_HITS])      poolHits.fetch_add(c[S_HITS], std::memory_order_relaxed);
        if (c[S_MISSES])    poolMisses.fetch_add(c[S_MISSES], std::memory_order_relaxed);
        if (c[S_PUSHES])    poolPushes.fetch_add(c[S_PUSHES], std::memory_order_relaxed);
        if (c[S_OVERFLOWS]) poolOverflows.fetch_add(c[S_OVERFLOWS], std::memory_order_relaxed);
        if (c[S_REGHITS])   regHits.fetch_add(c[S_REGHITS], std::memory_order_relaxed);
    }

    inline void add_stat(StatIdx idx)
    {
#if defined(SWIFTCAST_SELFTEST) || defined(VERIFY_EQUIVALENCE)
        long long one[S_COUNT] = {};
        one[idx] = 1;
        flush_stat_array(one);
#else
        struct TlStats { long long c[S_COUNT]; long long pending; };
        thread_local TlStats tl = {};
        ++tl.c[idx];
        if (++tl.pending >= kBatchFlush) {
            flush_stat_array(tl.c);
            for (int i = 0; i < S_COUNT; ++i) tl.c[i] = 0;
            tl.pending = 0;
        }
#endif
    }

    inline void record_reused() { add_stat(S_REUSED); }

    static inline int bucket_for_alloc(size_t sz)
    {
        if (sz > kMaxSize) return -1;
        for (int i = 0; i < kBuckets; ++i)
            if (kSizes[i] >= sz) return i;
        return -1;
    }

    static inline int bucket_for_free(size_t cap)
    {
        if (cap < kMinSize || cap > 65536u) return -1;
        for (int i = kBuckets - 1; i >= 0; --i)
            if (kSizes[i] <= cap) return i;
        return -1;
    }

    void* try_pop(size_t sz, size_t* allocSzOut)
    {
        const int b = bucket_for_alloc(sz);
        if (b < 0) {
            if (allocSzOut) *allocSzOut = sz;
            return nullptr;
        }
        if (allocSzOut) *allocSzOut = kSizes[b];
        void* p = InterlockedPopEntrySList(&buckets[b].head);
        if (p) {
            add_stat(S_HITS);
            return p;
        }
        add_stat(S_MISSES);
        return nullptr;
    }

    bool try_push(const uint8_t* alloc, void* ptr)
    {
        if (!ptr || (((uintptr_t)ptr & 15) != 0)) return false;
        const size_t cap = fast_getsize(alloc, ptr);
        const int b = bucket_for_free(cap);
        if (b < 0) return false;
        if (QueryDepthSList(&buckets[b].head) >= kMaxPerBucket[b]) {
            add_stat(S_OVERFLOWS);
            return false;
        }
        reg_insert(ptr, kSizes[b]);
        InterlockedPushEntrySList(&buckets[b].head, (PSLIST_ENTRY)ptr);
        add_stat(S_PUSHES);
        return true;
    }

    void drain(void* alloc)
    {
        bump_epoch();
        if (!alloc) return;
        for (int i = 0; i < kBuckets; ++i) {
            PSLIST_ENTRY e = InterlockedFlushSList(&buckets[i].head);
            while (e) {
                PSLIST_ENTRY next = e->Next;
                allocopt::vt_free(alloc, e);
                e = next;
            }
        }
    }
};

} // namespace staging
