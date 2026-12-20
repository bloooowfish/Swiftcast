**English** | [한국어](DEVELOPMENT.ko.md)

# Swiftcast Technical Reference

This document explains the root-cause inefficiencies targeted by each of the 21 optimizations in Swiftcast (20 CPU kernels/scheduling improvements + 1 DXGI latency setting), how each replacement is implemented in C++/SIMD/assembly, and how equivalence and safety are preserved against the stock game binary.

## Contents
- [Core Engineering Principles](#core-engineering-principles)
- [1. Collision & Terrain Geometry (6 Features)](#1-collision--terrain-geometry-6-features)
  - [1.1 sst_prefilter](#11-sst_prefilter-intersectsweptspheretriangle)
  - [1.2 icm_batch](#12-icm_batch-rayintersectfunctorintersectcheckmaterial)
  - [1.3 pcb_wrapper](#13-pcb_wrapper-meshpcbintersectwrapper)
  - [1.4 pcb_decode](#14-pcb_decode-meshpcbintersectimpl-leaf-vertex-decode)
  - [1.5 raysphere_nosqrt](#15-raysphere_nosqrt-collidermeshraycast--intersectraysphere)
  - [1.6 raytri_batch](#16-raytri_batch-ray-vs-leaf-triangle-loops-2-variants)
- [2. Character & Animation (4 Features)](#2-character--animation-4-features)
  - [2.1 q40](#21-q40-unpackquaternion40)
  - [2.2 q32_batch](#22-q32_batch-unpackquaternion32-b-spline-caller)
  - [2.3 pose_avx2](#23-pose_avx2-hkapose-copy--calculatebonemodelspace)
  - [2.4 skinning_avx2](#24-skinning_avx2-get4x4columnmajor--skinning-loop)
- [3. Rendering, Culling, Memory & Threading (10 Features)](#3-rendering-culling-memory--threading-10-features)
  - [3.1 posttick_prefetch](#31-posttick_prefetch-devicedx11posttick-notifier-walks)
  - [3.2 posttick_skip_idle](#32-posttick_skip_idle-notifierlink--unlink-active-list)
  - [3.3 occl](#33-occl-cullingmanagersoftwareocclusioninner)
  - [3.4 occl_snapshot](#34-occl_snapshot-prepareocclusion)
  - [3.5 frustum_avx2](#35-frustum_avx2-cullingfrustum-4-kernels)
  - [3.6 cull_opt](#36-cull_opt-cullingmanager-trimclear--bucketscan)
  - [3.7 cmd_sort](#37-cmd_sort-contextgathercommands-16-byte-command-sort)
  - [3.8 alloc_lock](#38-alloc_lock-allocatorpool--allocatorheap-5-methods)
  - [3.9 worker_chain_wake](#39-worker_chain_wake-jobpoolwakeallthreads--innerthreadrun)
  - [3.10 staging_pool](#310-staging_pool-dynbufvbib-map--upload-6-hooks)
- [4. Display & Input Latency (1 Feature)](#4-display--input-latency-1-feature)
  - [4.1 dxgi_max_latency](#41-dxgi_max_latency-and-bench-dxgi_flip)
- [5. System Tray UI & Diagnostics](#5-system-tray-ui--diagnostics)

---

## Core Engineering Principles

### 1. Bit-Exact Floating-Point Equivalence (`-ffp-contract=off` & `%{vex3%}`)
Game inputs can contain `NaN`, `-0.0f`, and denormals. On x86 SSE/AVX, when both operands of an add/multiply are `NaN`, the instruction returns the **first source operand's** `NaN` payload and sign (quieted). To prevent the compiler from commuting operands or LLVM's assembler from swapping sources to emit a 2-byte VEX2 encoding with `ymm8..15`, all builds disable FMA contraction (`/clang:-ffp-contract=off`) and ordered kernels in `src/kernels.h` pin operand precedence with inline assembly.

```cpp
// src/kernels.h — preserve first-operand NaN precedence
static inline __m128 add_o(__m128 a, __m128 b) { __asm__("addps %1, %0" : "+x"(a) : "x"(b)); return a; }
static inline __m128 mul_o(__m128 a, __m128 b) { __asm__("mulps %1, %0" : "+x"(a) : "x"(b)); return a; }

// %{vex3%}: prevents LLVM from reversing commutative VEX operands to shrink VEX3 -> VEX2
KERN_TARGET("avx") static inline __m256 add_o256(__m256 a, __m256 b) {
    __m256 r; __asm__("%{vex3%} vaddps %2, %1, %0" : "=x"(r) : "x"(a), "x"(b)); return r;
}
```

### 2. Zero-Restart Runtime Toggle & Patch Integrity
The `.text` section is patched once at startup using minimal redirects into a near relay (`src/core/hook_engine.h`). Switching a feature at runtime atomically swaps a single 8-byte aligned destination pointer:

```text
[Original Entry] ── jmp rel32 ──▶ [Near Relay: jmp qword ptr [rip+0]]
                                        │
                   ┌── ON  ─────────────┴───────────── OFF ──┐
                   ▼                                         ▼
           [Optimized hk_*]                     [Trampoline / Relocated Original o_*]
```

Status checks re-read every patched byte sequence (`feat_intact()`); external overwrites are surfaced as `OVERWRITTEN`, resolved to the overwriting module name when traceable (`feat_overwriter()`), and locked against unsafe toggling.

### 3. Proxy Variants (`version.dll` vs `dinput8.dll`)
- **Retail client**: `ffxiv_dx11.exe` statically imports both `version.dll` and `dinput8.dll`. Release packaging (`.\scripts\build.ps1 -ReleaseOnly`) ships `version.dll` alone so filenames never collide with other mods.
- **EVERCOLD BENCH**: The benchmark executable statically imports `dinput8.dll` and does **not** import `version.dll`. Full dev builds (`.\scripts\build.ps1`) therefore produce both `dinput8.dll` and `version.dll`.

---

## 1. Collision & Terrain Geometry (6 Features)

### 1.1 `sst_prefilter` (`IntersectSweptSphereTriangle`)
- **Stock Inefficiency**:
  Around 90% of `IntersectSweptSphereTriangle(sphere[4], dir[3], v0[3], v1[3], v2[3], outNormal*, outT*)` calls reject at the initial X/Z slab test and return `0`, yet every call pays the full function prologue, register spills, stack frame setup, and epilogue. (An earlier `v1` 3D prefilter was costlier than the stock early-out and caused an in-game regression; `v2` replicates the stock X/Z slab test directly.)

```cpp
// Before (stock X/Z early-out summary)
prologue_save_regs_and_stack();
for (axis in {X, Z}) {
    [lo, hi] = [min(v0,v1,v2) - r - c, max(v0,v1,v2) - r - c];
    if (d[axis]^2 < eps) { if (0 < lo || 0 > hi) return 0; } // comiss + jbe
    else { t1 = lo/d; t2 = hi/d; update [tmin, tmax]; }
}
if (tmin > tmax) return 0; // ~90% exit here before writing *outNormal or *outT
```

- **Optimization (`src/kernels.h`, `kern::sst_xz_reject`, SSE4.1)**:
  Evaluates X and Z in lanes 0 and 1 (lanes 2 and 3 carry inert `1.0f`) completely branchlessly via `_mm_blendv_ps`.

```cpp
// After (kern::sst_xz_reject core)
const __m128 mn = _mm_min_ps(C, _mm_min_ps(B, A)); // minps(b,a) matches comiss+jbe NaN/±0 semantics
const __m128 mx = _mm_max_ps(C, _mm_max_ps(B, A));
const __m128 lo = _mm_sub_ps(_mm_sub_ps(mn, R), S);
const __m128 hi = _mm_sub_ps(_mm_add_ps(mx, R), S);
const __m128 par = _mm_cmplt_ps(_mm_mul_ps(D, D), k.eps); // eps = 0x358637BE (~1e-6)
const __m128 inv = _mm_div_ps(k.one, _mm_blendv_ps(D, k.one, par)); // parallel lane divisor=1 (no div-by-zero flag)
// ... tn/tf swap & _mm_blendv_ps slab overlap check ...
return ((_mm_movemask_ps(rejX) & 1) | (_mm_movemask_ps(rejZ) & 2)) != 0;
```

- **Equivalence & Safety**: Rejects occur strictly before any write to `*outNormal` or `*outT`, so skipped calls produce zero observable difference. Survivors (~10%) continue through the original trampoline `o_SST`.

---

### 1.2 `icm_batch` (`RayIntersectFunctor.IntersectCheckMaterial`)
- **Stock Inefficiency**:
  Accounts for 99.7% of all SST calls. The loop scans `Tri12` (`u8 i0,i1,i2`, `u64 mat @+4`) entries one by one, checks the material mask (`mask = *(f+0x10)`, `val = *(f+0x18)`), and invokes `SST` individually for every passing triangle.

```cpp
// Before (stock ICM loop)
for (uint32_t i = 0; i < count; ++i) {
    uint64_t x = mask & tris[i].mat;
    if (val ? (x == val) : (x != 0)) {
        if (SST(s, d, v0, v1, v2, n, &t))
            f->vtbl[1](f, v0, v1, v2, d, i, n, t, a7, &result);
    }
}
```

- **Optimization (`src/icm_batch.h`, `kern::icm_batched`, SSE4.1)**:
  Hoists ray/sphere invariants (`xz_batch_setup`), gathers 4 material-passing triangles into SoA X/Z vectors (`aX..cZ`), rejects 4 triangles at once via `xz_reject4`, and invokes original SST directly through its trampoline (`o_SST`, avoiding duplicate X/Z tests) plus `f->vtbl[1]` callbacks in original order.

```cpp
// After (kern::icm_batched)
xz_batch_setup(k, s, d, xb); // hoist parX/Z, invX/Z, R, SX, SZ once per call
icm_batches(tris, count, mask, val, vref, xb, [&](auto P, const uint32_t* idx, int m, int rej) {
    const int live = ~rej & ((1 << m) - 1);
    for (int j = 0; j < m; ++j)
        if ((live >> j) & 1)
            if (sst(s, d, P[j][0], P[j][1], P[j][2], n, &t))
                cb(f, P[j][0], P[j][1], P[j][2], d, idx[j], n, t, a7, &result);
});
```

- **Equivalence & Safety**: Static analysis confirmed none of the 4 callbacks mutate `s`, `d`, vertices, triangles, masks, or `*vref`, and X/Z-rejected triangles never touch `n` or `t`.

---

### 1.3 `pcb_wrapper` (`MeshPCB.IntersectWrapper`)
- **Stock Inefficiency**:
  Zero-initializes a 256 × 12 B = **3,072 B (3 KB)** stack vertex buffer using a 12-byte scalar store loop on every terrain collision query before passing it as the 5th argument to `IntersectImpl`. Profiling showed 91–93% of wrapper time went to this zero loop.

```cpp
// Before: for (int i = 0; i < 256; ++i) store12_zero(buf + i * 12);
// After (src/kernels.h, kern::pcb_zero3k_sse):
const __m128 z = _mm_setzero_ps();
float* f = (float*)p; // 16B aligned, kPcbBufBytes = 3072
for (int i = 0; i < 768; i += 16) {
    _mm_store_ps(f + i, z);      _mm_store_ps(f + i + 4, z);
    _mm_store_ps(f + i + 8, z);  _mm_store_ps(f + i + 12, z);
}
```

- **Equivalence & Safety**: Preserves zero initialization by default as a guard against malformed data (`pcb_skip_zero=1` optionally omits it in perf builds) and passes `rcx..r9` and `rax` untouched.

---

### 1.4 `pcb_decode` (`MeshPCB.IntersectImpl` Leaf Vertex Decode)
- **Stock Inefficiency**:
  Reads leaf nodes (`+0x10 min[3]`, `+0x1C max[3]`, `+0x28 u16 numComp`, `+0x2C u16 numRaw`, `+0x30 raw[numRaw] + u16[3] comp[numComp]`), copies raw vertices with `memcpy`, then dequantizes compressed `uint16[3]` vertices **one at a time** via a scalar `cvtdq2ps -> mulss -> addss` loop.

```cpp
// After (src/kernels.h, kern::pcb_decode_leaf) — 4 vertices = 12 floats (3 x 4 lanes) at once
const __m128 M = load3f((const float*)(node + 0x10));
const __m128 S = _mm_div_ps(_mm_sub_ps(load3f((const float*)(node + 0x1C)), M), _mm_set1_ps(k65535));
// S0=(sx,sy,sz,sx), S1=(sy,sz,sx,sy), S2=(sz,sx,sy,sz), M0/M1/M2 rotated similarly
for (; i + 4 <= ncomp; i += 4) {
    const __m128i a = _mm_loadu_si128((const __m128i*)(src + 3 * i));    // 8 x u16
    const __m128i b = _mm_loadl_epi64((const __m128i*)(src + 3 * i + 8)); // 4 x u16
    // ... _mm_cvtepu16_epi32 -> _mm_cvtepi32_ps -> add_o(_mm_mul_ps(v, S_k), M_k)
}
```

- **Race-Free Runtime Switch (`src/features/pcb_decode.h`)**:
  Because the `memcpy` call site and loop-head patch work as a pair, live toggling uses a TEB TLS slot (`gs:[0x1480 + 8 * slot]` from `TlsAlloc() < 64`) to guarantee each leaf skips the scalar loop if and only if its own `memcpy` call ran SSE decode:

```asm
; memcpy detour (pcb_memcpy_decode) stores gs:[slot] = dst right after SSE decode
; Loop-head 48B stub:
mov rax, qword ptr gs:[slot]        ; read marker
mov qword ptr gs:[slot], 0          ; consume immediately
cmp rax, rbx                        ; did this leaf just run SSE decode into rbx?
jne fallback_original_loop          ; no -> execute original scalar loop
xor ebx, ebx
jmp original_loop_exit              ; yes -> skip scalar loop
```

- **Equivalence & Safety**: Automatically falls back to the original scalar loop when `numRaw + numCompressed > 256` and matches `addss` NaN payload precedence via `add_o`.

---

### 1.5 `raysphere_nosqrt` (`ColliderMesh.Raycast` -> `IntersectRaySphere`)
- **Stock Inefficiency**:
  `ColliderMesh.Raycast` never reads `*outT` (`[rbp-0x70]`), testing only the boolean byte `al`, whereas `IntersectRaySphere` pays for two branches, `xmm6/7` stack spills, a `sqrtf(disc)` call, and an `*outT` store.

```cpp
// Before (IntersectRaySphere)
b = (my*d.y + mx*d.x) + mz*d.z;
c = ((my*my + mx*mx) + mz*mz) - r*r;
if (c > 0.0f && b > 0.0f) return 0;
disc = b*b - c;
if (0.0f > disc) return 0;
*outT = max(-b - sqrtf(disc), 0); // caller ignores *outT
return 1;
```

- **Optimization (`src/kernels_ext.h`, `kern::kRaySphereCode`, 144-byte leaf machine stub)**:
  Call-site `rel32` jumps straight to an executable stub with no frame, no spills, no `sqrtf`, and branchless ordered `cmpltss` masking (`rax` and `xmm0..5` only):

```asm
; After (kRaySphereCode tail)
cmpltss xmm2, xmm4    ; 0 < c   (NaN -> 0)
cmpltss xmm3, xmm5    ; 0 < b   (NaN -> 0)
andps   xmm2, xmm3    ; (0 < c) & (0 < b)
cmpltss xmm1, xmm0    ; disc < 0 (NaN -> 0)
orps    xmm1, xmm2    ; miss mask (-1 or 0)
movd    eax, xmm1
inc     eax           ; miss -> 0, hit -> 1
ret
```

- **Equivalence & Safety**: Verified against the C branch reference `raysphere_hit_br` including all `NaN` fall-throughs.

---

### 1.6 `raytri_batch` (Ray vs Leaf Triangle Loops — 2 Variants)
- **Stock Inefficiency**:
  Two leaf loops (with and without material filter) test each triangle individually via `IntersectRayTriangleWithNormal` (Möller–Trumbore), incurring full call overhead on misses.
- **Optimization (`src/kernels_o4.h`, `kern::raytri_loop`, AVX2/SSE)**:
  Collects up to 8 material-passing triangles, evaluates `rt_live8` (AVX2) for 5–8 triangles or `rt_live4` (SSE) for 1–4 triangles (avoiding 8-wide setup cost on small leaves) using exact parenthesization (`RT_LIVE`), and dispatches only survivors via `_BitScanForward`.

```cpp
// After (kern::raytri_loop)
restart:
const Ray8 ray = broadcast_ray(s, d);
while (i < count) {
    unsigned m = gather_up_to_8_filtered_tris(...);
    unsigned live = (m > 4 ? rt_live8(ray, *vref, tr) : rt_live4(ray, *vref, tr)) & ((1u << m) - 1);
    while (live) {
        unsigned long j; _BitScanForward(&j, live); live &= live - 1;
        if (tri(s, d, v0, v1, v2, n, &t)) {          // original function for hits only
            (*(PFN_RayTriCb**)f)[1](f, v0, v1, v2, d, idx[j], n, t, a7, &result);
            i = idx[j] + 1;
            goto restart;                            // re-read ray/vref in case callback mutated state
        }
    }
}
```

- **Equivalence & Safety**: Uses `_mm_maskload_ps` / `load_sd + load_ss` so packed `float3` vertices never over-read buffer bounds, and `goto restart` preserves full re-entrancy after callbacks.

---

## 2. Character & Animation (4 Features)

### 2.1 `q40` (`unpackQuaternion40`)
- **Stock Inefficiency**:
  Unpacking 40-bit (5-byte) compressed quaternions loaded 8 bytes and emulated `PSHUFB` byte permutation with a **16-iteration scalar byte loop** indexing a lookup table.
- **Optimization (`src/kernels.h`, `kern::q40`, SSSE3)**:
  Reads strictly 5 bytes (`lo` + `p[4]`), performs permutation in one `_mm_shuffle_epi8` instruction, and mirrors exact unpack shifts/masks (`0xFFF`/`0x7FF`), `cvtdq2ps`, `-2047.0f`, `*0x39B51B97`, horizontal sum, `rsqrtps(1-s)*(1-s)`, sign bit `0x40`, and 4-way component insertion (`b4 & 0x30`).

```cpp
// After (kern::q40 excerpt)
uint32_t lo; memcpy(&lo, p, 4); const uint32_t b4 = p[4]; // 5 bytes only (no 8B over-read)
const __m128i raw = _mm_set_epi32(0, 0, (int)b4, (int)lo);
const __m128i tbl = _mm_setr_epi8(0, 1, 0, 0, 1, 2, 0, 0, 3, 4, 0, 0, 0, 0, 0, 0);
const __m128i sh  = _mm_shuffle_epi8(raw, tbl);          // 16 scalar iterations -> 1 instruction
```

- **Equivalence & Safety**: Eliminates potential 3-byte buffer over-read while keeping `movaps` 16-byte alignment and `b4 & 0x30` return value identical.

---

### 2.2 `q32_batch` (`unpackQuaternion32` B-Spline Caller)
- **Stock Inefficiency**:
  The B-spline key caller (degree 1–3 → 2–4 keys) invoked scalar-width `unpackQuaternion32` once per key; each call decoded only one quaternion in XMM registers.
- **Optimization (`src/kernels.h`, `kern::q32_pair` / `q32_batch`, AVX2)**:
  Hooks the caller to decode 2 quaternions simultaneously in the low and high 128-bit lanes of YMM registers (`q32_pair(K, a, b)`), finishing 4 keys in 2 passes. All 21 image constants (`Q32K`: polynomial coefficients, `rcpps`/`rsqrtps` constants, sign LUT) are dynamically extracted by the AOB resolver from `unpackQuaternion32` operands.
- **Equivalence & Safety**: Exhaustively verified over all $2^{32}$ possible 32-bit inputs with 0 bit mismatches under both default MXCSR and `FTZ|DAZ`.

---

### 2.3 `pose_avx2` (`hkaPose` Copy & `calculateBoneModelSpace`)
- **Stock Inefficiency**:
  1) `setPoseLocalSpace` / `setPoseModelSpace` copied `n × 48` byte poses and `uint32_t` flags in short scalar/SSE steps.
  2) `calculateBoneModelSpace` flagged dirty ancestors with `0x08` and then **linearly scanned all bones `0..boneIdx`** even when the ancestor chain only had a handful of dirty bones.

```cpp
// Before vs After (calculateBoneModelSpace)
// Before:
mark_dirty_ancestors_bit8(boneIdx);
for (int i = 0; i <= boneIdx; ++i)   // scans every bone up to boneIdx
    if (flags[i] & 8) update_bone_model_space(i);

// After (src/kernels_ext.h, kern::pose_calc_bone_model_space):
int32_t chain[256]; int depth = 0, cur = boneIdx;
while (flags[cur] & 2u) {            // walk ONLY dirty ancestors
    int16_t par = parents[cur];
    if (par == -1) { dirtyRoot = cur; break; }
    if (par < 0 || par >= cur || depth >= 256) return false; // fall back if unusual skeleton
    chain[depth++] = cur; cur = par;
}
for (int k = depth - 1; k >= 0; --k) update_one_bone_no_fma(chain[k]);
```

- **Equivalence & Safety**: Pose copies use 128-byte (4×YMM) unrolled loops with alignment/overlap guards; `calculateBoneModelSpace` preserves exact non-FMA SSE evaluation order and falls back on `depth >= 256`.

---

### 2.4 `skinning_avx2` (`get4x4ColumnMajor` + Skinning Loop)
- **Stock Inefficiency**:
  For every skinned bone, the loop called `hkQsTransformf::get4x4ColumnMajor` (3 nested helper calls + stack spills), evaluated `worldRows * bone * invBind` using 18 slow `haddps` instructions, and on Retail ran a scalar 3×4-to-4×3 in-place transpose.
- **Optimization (`src/kernels_ext.h`, `kern::qs_to_mat4_sse`, `kern::qs_to_mat4_regs`, `kern::skinning_build_loop`)**:
  Replaces standalone `get4x4ColumnMajor` with a single-block XMM kernel (`kern::qs_to_mat4_sse`, preserving `0.0f * rot` scale masks for `-0.0f`/QNaN exactness), inlines the register-resident helper (`kern::qs_to_mat4_regs`) into `kern::skinning_build_loop`, replaces all 18 `haddps` ops with `_MM_TRANSPOSE4_PS` + broadcast `mulps`/`addps`, and packs Retail's 4×3 output directly in SIMD:

```cpp
// After — Retail 4x3 transposed store (skinning_build_loop)
__m128 c0 = r0, c1 = r1, c2 = r2, c3 = zero;
_MM_TRANSPOSE4_PS(c0, c1, c2, c3);
const __m128 tA = _mm_shuffle_ps(c0, c1, _MM_SHUFFLE(0, 0, 2, 2));
_mm_storeu_ps(dst + 0, _mm_shuffle_ps(c0, tA, _MM_SHUFFLE(2, 0, 1, 0)));
_mm_storeu_ps(dst + 4, _mm_shuffle_ps(c1, c2, _MM_SHUFFLE(1, 0, 2, 1)));
const __m128 tB = _mm_shuffle_ps(c2, c3, _MM_SHUFFLE(0, 0, 2, 2));
_mm_storeu_ps(dst + 8, _mm_shuffle_ps(tB, c3, _MM_SHUFFLE(2, 1, 2, 0)));
```

---

## 3. Rendering, Culling, Memory & Threading (10 Features)

### 3.1 `posttick_prefetch` (`DeviceDX11.PostTick` Notifier Walks)
- **Stock Inefficiency**:
  `DeviceDX11.PostTick` walks a global singly-linked list of thousands to >10,000 heap-scattered GPU resource `Notifier` nodes under a `CRITICAL_SECTION` (`vtbl[2]` in Loop A/C, `vtbl[1]` in Loop B). L3/DRAM pointer-chasing misses consume ~93% of `PostTick` (~5.6% of main thread).

```cpp
// Before: sequential pointer chase stalls on every node->next
for (Node* n = *head; n; n = n->next) n->vtbl[slot](n);

// After (src/features/posttick.h): record order into g_ntMir and prefetch D nodes ahead
for (Node* n = *head; n; ++i) {
    if (i + D < mirN) {
        const char* p = (const char*)g_ntMir[i + D];
        _mm_prefetch(p, _MM_HINT_T0);
        if (lines >= 2) _mm_prefetch(p + 64, _MM_HINT_T0);
    }
    curMir[i] = n;
    n->vtbl[slot](n);
    n = n->next; // still re-read after callback just like original
}
```

- **Equivalence & Safety**: Prefetch hints cannot alter results; traversal order and `next` reads after each callback match the original identically.

---

### 3.2 `posttick_skip_idle` (`Notifier.Link` / `Unlink` Active List)
- **Stock Inefficiency**:
  Most nodes in the PostTick linked list are idle during a given frame or point to trivial `0xC3` (`ret`) no-op stubs, yet every node is dereferenced and virtually called every frame.
- **Optimization (`src/features/posttick.h`, `ActiveList`, `pt_node_need`)**:
  Hooks `Notifier.Link` and `Unlink` to maintain dense pointer arrays (`g_activeA` / `g_activeB`, backed by an open-addressing hash map with O(1) swap-remove).

```cpp
// src/features/posttick.h — inspect verified resource flags; keep unknown vtables active conservatively
if (f1 == g_ptFnTexMap) {
    const uint32_t fl = *(const uint32_t*)(node + 60);
    *needB = !ret1 && ((fl & 0x100010u) == 0x100010u);
    *needA = !ret2 && (((fl & 0x100010u) == 0x100010u) || (fl & 0x2000u) != 0);
} else if (f1 == g_ptFnBufMap[0] || f1 == g_ptFnBufMap[1]) {
    const bool a = (*(const uint32_t*)(node + 28) & 0x11u) != 0;
    *needB = !ret1 && a; *needA = !ret2 && a;
} // ... IB(+32), CB(-20); unrecognized vtables default to !ret1 / !ret2
```

- **Equivalence & Safety**: Audits active arrays against a full linked-list walk every 600 walks (`kSkipAuditEvery`); any missed active node triggers a permanent fallback to the lossless prefetch walk.

---

### 3.3 `occl` (`CullingManager::SoftwareOcclusionInner`)
- **Stock Inefficiency**:
  Projects 8 bounding-box corners sequentially (1 corner per iteration) and checks a C++ thread-safe static guard on `{1,1,0,0}` every call.
- **Optimization (`src/kernels.h`, `kern::occl_avx`, `kern::occl_sse`)**:
  Broadcasts matrix rows (`c0..c3`, `d0..d3`) into both 128-bit halves of YMM registers to transform 2 corners per loop step (4 iterations total), hoists loop-invariant `1.0f * c3`/`d3`, removes the static guard, and preserves exact NaN precedence with `add_o256`/`mul_o256` (`%{vex3%}`).

---

### 3.4 `occl_snapshot` (`PrepareOcclusion`)
- **Stock Inefficiency**:
  `PrepareOcclusion` writes 9 × `float4` (144 B at `mgr+0x25B0..0x263F`) before worker threads run `SoftwareOcclusionInner`. Whenever `(mgr & 63) ∈ {16, 32, 48}`, the trailing `+0x2630` scale shares a 64-byte cache line with worker `lock xadd` counters, triggering severe **false sharing** (up to 5× latency variance across runs).

```text
Before (when mgr & 63 == 16/32/48):
[ ... mgr+0x2600..0x263F (read-only by workers) | lock xadd counter (written by other workers!) ]
  └────────────────────── Shared 64B cache line: invalidated on every lock xadd ────────────────┘

After (src/features/occl.h):
End of PrepareOcclusion -> copy 144 B to alignas(64) double-buffered snapshot -> workers read isolated copy
```

---

### 3.5 `frustum_avx2` (`Culling::Frustum` — 4 Kernels)
- **Stock Inefficiency**:
  `FrustumBatch`, `FrustumSphereSingle`, `FrustumAABBSingle`, and `FrustumCullChunk` tested 8 frustum planes in two 4-plane SSE halves.
- **Optimization (`src/kernels_ext.h`, `kern::frustum_*_avx2`)**:
  Packs all 8 planes into one YMM register (`[hi(4..7) | lo(0..3)]`) in a single pass while keeping exact `((cx*nx + d) + cy*ny) + cz*nz` evaluation order and `_CMP_LT_OS` NaN semantics. `FrustumCullChunk` also reuses Phase-1 sphere centers during Phase-2 AABB checks (falling back to original if `frustumCount > 64`).

---

### 3.6 `cull_opt` (`CullingManager` TrimClear & BucketScan)
- **Stock Inefficiency**:
  `TrimClear` unconditionally `memset`-zeroed the entire `40,960 × 16 B = 640 KB` visibility buffer every frame, and `BucketScan` walked all 1,280 `uint32_t` bitmask words with a 32-unrolled scalar loop.

```cpp
// After (src/kernels_ext.h) — skip empty 256-slot blocks using (cur | prevMask) + AVX2 testz
for (uint32_t i = 0; i < 1280; i += 8) {
    const __m256i vc = _mm256_loadu_si256((const __m256i*)(cur + i));
    const __m256i vp = _mm256_load_si256((const __m256i*)(s.prevMask + i));
    const __m256i vu = _mm256_or_si256(vc, vp);
    _mm256_store_si256((__m256i*)(s.prevMask + i), vc);
    if (_mm256_testz_si256(vu, vu)) continue;         // skip 256 idle slots at once
    // extract set bits with _tzcnt_u32 / (w &= w - 1) -> 16B zero stores / bucket dispatch
}
```

- **Equivalence & Safety**: Full 640 KB clear and shadow resync if `mgr` or `vis` buffer pointers change.

---

### 3.7 `cmd_sort` (`Context.GatherCommands` 16-Byte Command Sort)
- **Stock Inefficiency**:
  `sort(Cmd* dst, Cmd* src, int lo, int hi)` sorted 16-byte render commands (stable unsigned `u32` key) using top-down recursive merge sort (`n < 7` insertion), paying recursion and branch-misprediction penalties on every command buffer.
- **Optimization (`src/kernels_o4.h`, `kern::cmd_sort`, AVX2)**:
  Leverages `GatherCommands`'s contract (`dst` and `src` initially hold the same data for `n >= 7`) in 4 adaptive tiers:

```cpp
// After (kern::cmd_sort)
if (n <= 7)               { cmd_insertion(d, s, n); return; } // 1) SSE insertion sort
if (cmd_sorted(d, n))       return;                           // 2) AVX2 _mm256_max_epu32 pre-sorted fast exit
if (n <= 64)                cmd_merge(d, s, n);               // 3) Bottom-up merge + branchless cmoveq
else                        cmd_radix(d, s, n);               // 4) Zero-copy byte-skipping LSD radix sort
```

- **Equivalence & Safety**: Stable across all 4 tiers, producing byte-for-byte identical output to the stock stable merge sort.

---

### 3.8 `alloc_lock` (`AllocatorPool` & `AllocatorHeap` — 5 Methods)
- **Stock Inefficiency**:
  `AllocatorPool` (`CS` at `a1+344`) and `AllocatorHeap` (`CS` at `a1+96`) held their `CRITICAL_SECTION` locks across `memcpy` and parent allocator calls (`parent->Allocate` / `parent->Free`), inflating multi-thread lock contention.

```cpp
// Before: EnterCS -> [GetSize + parent->Alloc + memcpy + parent->Free] -> LeaveCS
// After (src/alloc_opt.h — pool_realloc / heap_free):
EnterCriticalSection(cs); oldSz = vt_getsize(a1, a2); LeaveCriticalSection(cs);
void* nv = vt_alloc(a1, a3, a4);
if (nv && a2) { memcpy(nv, a2, min(a3, oldSz)); vt_free(a1, a2); }

if (*(const uint16_t*)((const uint8_t*)a2 - 16) == 0xFFFFu) { // direct >maxSlab blocks skip CS
    vt_free(*(void**)(a1 + 8), *(void**)v6); return true;
}
EnterCriticalSection(cs); /* slab bookkeeping & coalesce; defer empty slab ptr */ LeaveCriticalSection(cs);
if (deferred) vt_free(*(void**)(a1 + 8), deferred);          // parent->Free outside CS
```

- **Equivalence & Safety**: Preserves exact block headers (`-64..-16`, `0xFFFF`), slab/chunk structures, and counters so allocations made while ON can be safely freed while OFF and vice versa.

---

### 3.9 `worker_chain_wake` (`JobPool.WakeAllThreads` + `InnerThread.Run`)
- **Stock Inefficiency**:
  Every job submission called `WakeAllThreads`, firing `SetEvent` for every worker thread simultaneously and causing kernel IPI bursts, context-switch spikes, and ring-buffer contention (~3.1% of bench W1 main thread).

```cpp
// Before: main -> WakeAllThreads() -> SetEvent() on every worker
// After (src/features/chain_wake.h):
static void hk_WakeAllThreads(uint8_t* pool) {
    wake_n_threads(pool, 1, true);   // main wakes only 1 idle (+0x38==0) worker via round-robin cursor
}
// Inside chain_worker_loop:
const bool moreWork = (*g_ringHead != *g_ringTail); // or (hasMore != 0)
LeaveCriticalSection(g_ringCs);
if (moreWork) wake_n_threads(pool, 2, false);         // workers chain-wake peers while queue has work
```

- **Equivalence & Safety**: Includes `bumpCand` (`+0x38 == 1`) fallback to guarantee no queued job can stall with sleeping workers.

---

### 3.10 `staging_pool` (`DynBuf`/`VB`/`IB` Map + Upload — 6 Hooks)
- **Stock Inefficiency**:
  Every dynamic/vertex/index buffer `Map` allocated a fresh staging block from the graphics allocator, and `Upload` freed it right after `UpdateSubresource`, creating heavy allocator churn every frame.

```cpp
// After (src/features/staging_pool.h & src/staging_pool.h)
// 1) In-place reuse via lock-free hybrid_safe_getsize capacity check
if (cur) {
    const size_t cap = staging::hybrid_safe_getsize(alloc, cur);
    if (cap >= reqSz && cap > 0) return cur;             // zero alloc / zero free
    if (!g_stagingPool.try_push(alloc, cur)) vt_free(alloc, cur);
}
// 2) Lock-free 10-bucket (64 B..32 KB, alignas(64) SLIST_HEADER) pool fallback to vt_alloc
void* p = g_stagingPool.try_pop(reqSz, &allocSz);
if (!p) p = allocopt::vt_alloc(alloc, allocSz, 16);
```

- **Equivalence & Safety**: Never pools `0xFFFF` direct blocks or non-16-byte-aligned pointers, flushes stats in 4,096-op `thread_local` batches, and calls `drain()` cleanly on disable/detach.

---

## 4. Display & Input Latency (1 Feature)

### 4.1 `dxgi_max_latency` (and Bench `dxgi_flip`)
- **Stock Inefficiency**:
  D3D11 defaults to a 3-frame `MaximumFrameLatency`, allowing 2.3–2.9 frames to queue up in GPU-bound scenes and adding avoidable input-to-display lag.
- **Optimization (`src/features/dxgi.h`)**:
  Sets `IDXGIDevice1::SetMaximumFrameLatency(2)` once inside the `D3D11CreateDevice` IAT hook right after device creation.

```cpp
// src/features/dxgi.h — Retail (dxgi_flip=0) leaves all swap chain vtable slots untouched (0 vtable hooks)
static void apply_max_latency(IUnknown* dev, const char* where) {
    if (g_cfg.maxLatency <= 0 || !dev) return;
    IDXGIDevice1* d1 = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice1), (void**)&d1)) && d1) {
        UINT cur = 0; d1->GetMaximumFrameLatency(&cur);
        d1->SetMaximumFrameLatency((UINT)g_cfg.maxLatency); // default 3 -> recommended 2
        d1->Release();
    }
}
```

- **Equivalence & Safety**: With `dxgi_flip=0` (retail default), `CreateDXGIFactory`, `Present`, `SetFullscreenState`, and `ResizeBuffers` are never hooked (`0` vtable hooks), preventing overlay/mod conflicts. (`dxgi_flip=1` upgrades legacy windowed BLT swap chains to `FLIP_DISCARD` + `ALLOW_TEARING` + RTV rebinding strictly for benchmark latency testing.)

---

## 5. System Tray UI & Diagnostics

The optional tray UI (`ui_tray=1`, `src/ui/ui_*.h`) runs on its own low-priority thread with a CPU-backed Direct2D/DirectWrite `ID2D1DCRenderTarget` blitted via GDI `BitBlt` (zero DXGI swap chains, zero game window or `Present` hooks; `shell32`, `ole32`, `d2d1`, `dwrite`, and `dwmapi` are loaded dynamically at runtime so static PE imports remain strictly `GDI32`, `KERNEL32`, and `USER32`).

- **Fixed-size window & saved position**: All three tabs (`General`, `Details`, `Info`) share a fixed 680 DIP width and uniform height (scaled for per-monitor DPI via `AdjustWindowRectExForDpi` and clamped to the monitor work area). Window coordinates are persisted in `swiftcast.ini` as `ui_x` and `ui_y` and restored only when the saved point lies inside an active monitor work area.
- **Four feature groups (`src/core/feature_list.h`)**: The Details tab arranges the 20 CPU optimizations into two columns of four labeled groups (`kFeat[].uiGroup` / `uiOrder`):
  - Column 0: **Rendering** (`posttick_prefetch`, `posttick_skip_idle`, `cmd_sort`, `staging_pool`, `frustum_avx2`, `cull_opt`, `occl`, `occl_snapshot`) and **Memory & Threads** (`alloc_lock`, `worker_chain_wake`).
  - Column 1: **Character Animation** (`q40`, `q32_batch`, `pose_avx2`, `skinning_avx2`) and **Terrain & Collision** (`sst_prefilter`, `icm_batch`, `raytri_batch`, `raysphere_nosqrt`, `pcb_wrapper`, `pcb_decode`).
- **Per-tile activity dot (`feat_seen` / `feat_activity`)**: Each C/C++ ON-path detour sets a 64-byte cache-line-isolated byte flag via a read-then-write check (`if (!seen) seen = 1`) with zero atomics or locks on hot paths. On its 1-second timer, the UI thread reads and clears the flag, rendering a green dot if the feature ran in the last second, a muted dot if idle, and no dot for untracked assembly-only stubs/leaves.
- **Hover/focus tooltip & overwriter resolution (`feat_overwriter`)**: Hovering or focusing a tile opens a popover card clamped inside the client area showing the feature name, current state/activity, and description. When a patch is `OVERWRITTEN`, `feat_overwriter()` inspects the foreign jump bytes (`E9`, `EB`, `FF 25 [rip]`, `48 B8 + FF E0`, `49 BB + 41 FF E3`) using `VirtualQuery`-validated read-only memory reads, follows up to 2 absolute-jump hops through non-module relays, and resolves the overwriting module basename via `GetModuleHandleExW` for both the tooltip and copied diagnostics.
- **Patch-mismatch banner & clickable header pill**: If a game update causes any AOB signature to miss, a banner card appears on General (and compactly on Details) linking directly to the Releases page. Clicking the header attention/mismatch status pill jumps to Details and focuses the first affected tile.
- **Tray menu, startup status toast & global hotkey**: Right-clicking the tray icon opens a menu with a disabled status summary line, a checked **CPU Optimization** toggle item, **Open**, **Open Logs** (opening Explorer with the current log file selected, falling back to the folder), and a two-step **Hide tray icon** submenu to prevent accidental hiding. Startup launches (first-run onboarding when `g_cfg.firstRun` is set, and a brief status summary on subsequent launches) as well as global hotkey toggles (`ui_hotkey=ctrl+shift+f12` by default; `none` disables; `ui_toast=0` disables all toasts) display an instantaneous, click-through, non-activating Direct2D toast popup (`WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED` updated via `UpdateLayeredWindow`) so notifications never stall or get suppressed by Windows Focus Assist / balloon throttling.
- **Unified config & log location (`src/core/config_log.h`)**: Regardless of where the game is installed, `swiftcast.ini` and `swiftcast_logs` are stored under `%LOCALAPPDATA%\Swiftcast` (with `%APPDATA%`, `%USERPROFILE%\AppData\Local`, and `%TEMP%` as secondary fallbacks) so only `version.dll` lives in the `game` folder and protected directories such as `Program Files (x86)` work without elevation. On first launch when `%LOCALAPPDATA%\Swiftcast\swiftcast.ini` does not exist yet, any legacy `<dllDir>\swiftcast.ini` is migrated once automatically (clearing read-only attributes if set). Advanced profiling/benchmark setups can override the INI path via the `SWIFTCAST_INI` environment variable, and if a custom `log_dir` cannot be created/opened, `open_log()` falls back to `<dataDir>\swiftcast_logs`. All path handling and directory creation use only `KERNEL32` APIs so they remain loader-lock-safe inside `DllMain` and keep static PE imports unchanged.

---

## Disclaimer

Swiftcast is an unofficial, fan-made tool and is not affiliated with, endorsed, sponsored, or approved by SQUARE ENIX CO., LTD. or any of its affiliates.

FINAL FANTASY is a registered trademark of Square Enix Holdings Co., Ltd.<br>
FINAL FANTASY XIV © SQUARE ENIX CO., LTD. All Rights Reserved.<br>
All other trademarks are the property of their respective owners.
