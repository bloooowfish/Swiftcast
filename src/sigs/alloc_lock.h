#pragma once
#include "sig_types.h"

namespace aobsig {

static const Sig kAllocPoolRealloc = {"ALLOC_POOL_REALLOC", 1, "48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 49 8B F1 4D 8B F0 48 8B EA"};
static const Sig kAllocPoolFree = {"ALLOC_POOL_FREE", 1, "48 85 D2 0F 84 ? ? ? ? 48 89 74 24 10 57 48 83 EC 20 48 8B F1 48 89 5C 24 30 48 81 C1 58 01 00 00 48 8B FA"};
static const Sig kAllocHeapAlloc = {"ALLOC_HEAP_ALLOC", 1, "48 89 5C 24 18 55 56 57 41 54 41 55 41 56 41 57 48 83 EC 20 49 3B D0 4C 8B EA"};
static const Sig kAllocHeapRealloc = {"ALLOC_HEAP_REALLOC", 1, "48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 48 89 7C 24 20 41 56 48 83 EC 20 48 8B F9 49 8B F1 48 83 C1 60 4D 8B F0"};
static const Sig kAllocHeapFree = {"ALLOC_HEAP_FREE", 1, "48 85 D2 0F 84 ? ? ? ? 48 89 74 24 20 57 48 83 EC 20 48 89 5C 24 30 48 8B F9"};

} // namespace aobsig
