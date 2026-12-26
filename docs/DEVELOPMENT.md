**English** | [한국어](DEVELOPMENT.ko.md)

# Swiftcast Technical Reference

This document provides a code-level engineering reference for Swiftcast's architecture, all 25 lossless optimizations (21 CPU kernels/scheduling/synchronization improvements + 4 D3D11 GPU pipeline optimizations), the standalone opt-in Extra Boost suite (4 non-menu options) with 4-way auto-bypass, the standalone native NVIDIA NGX DLSS bridge and HUD-less RCAS pass, DXGI frame latency limiting, and the 5-tab Direct2D system tray UI — including **stock inefficiencies, implementation details, engineering pitfalls and fixes, equivalence verification, and empirical benchmark results**.

## Contents
- [0. Core Architecture & Engineering Principles](#0-core-architecture--engineering-principles)
  - [0.1 Proxy DLL Variants & Static PE Import Isolation](#01-proxy-dll-variants--static-pe-import-isolation)
  - [0.2 Structurally Verified AOB Resolver (27 Targets)](#02-structurally-verified-aob-resolver-27-targets)
  - [0.3 Zero-Restart Atomic Runtime Toggle & Patch Integrity](#03-zero-restart-atomic-runtime-toggle--patch-integrity)
  - [0.4 Bit-Exact Floating-Point Equivalence & Lossless GPU Constraints](#04-bit-exact-floating-point-equivalence--lossless-gpu-constraints)
  - [0.5 Dual-Execution Verification & Offline Test Suite](#05-dual-execution-verification--offline-test-suite)
- [1. Collision & Terrain Geometry (6 Features)](#1-collision--terrain-geometry-6-features)
  - [1.1 sst_prefilter](#11-sst_prefilter-intersectsweptspheretriangle)
  - [1.2 icm_batch](#12-icm_batch-rayintersectfunctorintersectcheckmaterial)
  - [1.3 pcb_wrapper](#13-pcb_wrapper-meshpcbintersectwrapper)
  - [1.4 pcb_decode](#14-pcb_decode-meshpcbintersectimpl-leaf-vertex-decode)
  - [1.5 raysphere_nosqrt](#15-raysphere_nosqrt-collidermeshraycast---intersectraysphere)
  - [1.6 raytri_batch](#16-raytri_batch-ray-vs-leaf-triangle-loops--2-variants)
- [2. Character & Animation (5 Features)](#2-character--animation-5-features)
  - [2.1 q40](#21-q40-unpackquaternion40)
  - [2.2 q32_batch](#22-q32_batch-unpackquaternion32-b-spline-caller)
  - [2.3 pose_avx2](#23-pose_avx2-hkapose-copy--calculatebonemodelspace)
  - [2.4 skinning_avx2](#24-skinning_avx2-get4x4columnmajor--skinning-loop)
  - [2.5 bone_spinlock](#25-bone_spinlock-bonesimulatortask-ttas--_mm_pause-spinlock)
- [3. Rendering, Culling, Memory & Threading (10 Features)](#3-rendering-culling-memory--threading-10-features)
  - [3.1 posttick_prefetch](#31-posttick_prefetch-devicedx11posttick-notifier-walks)
  - [3.2 posttick_skip_idle](#32-posttick_skip_idle-notifierlink--unlink-active-list)
  - [3.3 occl](#33-occl-cullingmanagersoftwareocclusioninner)
  - [3.4 occl_snapshot](#34-occl_snapshot-prepareocclusion)
  - [3.5 frustum_avx2](#35-frustum_avx2-cullingfrustum--4-kernels)
  - [3.6 cull_opt](#36-cull_opt-cullingmanager-trimclear--bucketscan)
  - [3.7 cmd_sort](#37-cmd_sort-contextgathercommands-16-byte-command-sort)
  - [3.8 alloc_lock](#38-alloc_lock-allocatorpool--allocatorheap--5-methods)
  - [3.9 worker_chain_wake](#39-worker_chain_wake-jobpoolwakeallthreads--innerthreadrun)
  - [3.10 staging_pool](#310-staging_pool-dynbufvbib-map--upload--6-hooks)
- [4. GPU Pipeline & Opt-In Perceptual Optimizations](#4-gpu-pipeline--opt-in-perceptual-optimizations)
  - [4.0 FFXIV DX11 Command Submission Architecture](#40-ffxiv-dx11-command-submission-architecture)
  - [4.1 gpu_copy_dedup](#41-gpu_copy_dedup-redundant-full-copy-elision)
  - [4.2 gpu_shadow_cache](#42-gpu_shadow_cache-local-light-dynamic-shadow-cache)
  - [4.3 gpu_query_dnf](#43-gpu_query_dnf-non-flushing-gpu-query-poll)
  - [4.4 gpu_cmd_batch](#44-gpu_cmd_batch-bitmask-driven-srvuav-batched-unbinds--viewportscissor-filtering)
  - [4.5 Opt-In Extra Boost Suite (4 Non-Menu Options) & 4-Way Auto-Bypass](#45-opt-in-extra-boost-suite-4-non-menu-options--4-way-auto-bypass)
- [5. Native NVIDIA NGX DLSS Bridge & HUD-Less RCAS](#5-native-nvidia-ngx-dlss-bridge--hud-less-rcas)
  - [5.1 Stock Pipeline Layout & OptiScaler Auto-Yield](#51-stock-pipeline-layout--optiscaler-auto-yield)
  - [5.2 Driver OTA Discovery, Cache Staging & Preloaded-Module Bug Fix](#52-driver-ota-discovery-cache-staging--preloaded-module-bug-fix)
  - [5.3 Spurious-Free hk_DlssUpdate & Version-Safe Preset Clamping](#53-spurious-free-hk_dlssupdate--version-safe-preset-clamping)
  - [5.4 RenderManager Live Resize Trigger for DynamicRezoType=0](#54-rendermanager-live-resize-trigger-for-dynamicrezotype0)
  - [5.5 HUD-Less Post-DLSS FidelityFX RCAS Compute Pass](#55-hud-less-post-dlss-fidelityfx-rcas-compute-pass)
- [6. Display & Input Latency](#6-display--input-latency)
  - [6.1 dxgi_max_latency (and Bench dxgi_flip)](#61-dxgi_max_latency-and-bench-dxgi_flip)
- [7. 5-Tab Direct2D System Tray UI & Storage Layout](#7-5-tab-direct2d-system-tray-ui--storage-layout)
- [8. Empirical Benchmark & Profiling Summary](#8-empirical-benchmark--profiling-summary)

---

## 0. Core Architecture & Engineering Principles

### 0.1 Proxy DLL Variants & Static PE Import Isolation
- **Retail vs EVERCOLD BENCH**: Retail `ffxiv_dx11.exe` statically imports both `version.dll` and `dinput8.dll`. Release builds (`.\scripts\build.ps1 -ReleaseOnly`) ship only `version.dll` so filenames never collide with XivAlexander (`dinput8.dll`), ReShade (`dxgi.dll`), or OptiScaler (`winmm.dll`). EVERCOLD BENCH imports only `dinput8.dll`, so full dev builds (`.\scripts\build.ps1`) compile all four variants (`perf`/`verify` × `dinput8`/`version`).
- **Lazy Forwarding**: `src/core/proxy_forward.h` lazily loads `%SystemRoot%\System32\<dll>` outside the `DllMain` loader lock and forwards every system export. When loaded by any process other than `ffxiv_dx11.exe` (such as the launcher), it behaves as a pure pass-through proxy.
- **Strict Static PE Import Boundary (`GDI32.dll`, `KERNEL32.dll`, `USER32.dll`)**:
  - CI (`.github/workflows/ci.yml`) and release workflows (`.github/workflows/release-please.yml`) parse the PE import directory of every compiled DLL and assert it equals `['GDI32.dll', 'KERNEL32.dll', 'USER32.dll']`.
  - System DLLs used by the tray UI and helpers (`shell32.dll`, `ole32.dll`, `d2d1.dll`, `dwrite.dll`, `dwmapi.dll`, `comdlg32.dll`, `advapi32.dll`) are dynamically loaded with full `GetSystemDirectoryW` paths via `LoadLibraryW` + `GetProcAddress`.
  - GPU optimizations (`gpu_exec.h`, `gpu_query.h`, `gpu_batch.h`), the DLSS bridge (`gpu_dlss.h`), and RCAS (`gpu_dlss_rcas.h`) call COM vtables directly on game-owned `ID3D11Device*` / `ID3D11DeviceContext*` / `ID3D11Resource*` pointers with zero static `d3d11.lib`, `dxgi.lib`, or `nvngx` imports. Both `gpu_csm_depth_blit_shaders.h` and `gpu_dlss_rcas_cs.h` embed offline-precompiled DXBC bytecode so `d3dcompiler_47.dll` is never loaded or imported at runtime.

### 0.2 Structurally Verified AOB Resolver (27 Targets)
No hardcoded build addresses exist anywhere in `src/`. `src/aob.h` and `src/sigs/*.h` resolve all 27 targets (`SWIFTCAST_TARGETS`: 25 lossless feature/helper targets plus `T_BONESPIN` and `T_GPU_V28`, `T_COUNT = 27`) using **structural validation beyond raw byte matching**:

1. **Function & Section Bounds**: Verifies `.pdata` primary function entries (`pdata_primary()`) and checks referenced globals lie inside valid `.data`/`.rdata` ranges with expected write permissions (`data_ok()`).
2. **Call-Graph Edge Verification**:
   - `T_GPU_EXEC`: confirms `RenderThread_Frame +0x10C` calls `ExecuteCommands`.
   - `T_GPU_QUERY`: cross-checks `QueryRingPoll`'s `Device*` global equals `ExecuteCommands`'s `Device*` global.
   - `T_GPU_DLSS`: validates `Dlss.UpdateSettings +0x17 -> Dlss.Init +0x32 -> NGX_Init` and the `+0x238 ReleaseFeature` entry point.
   - `T_GPU_V28`: validates `evBypassOk` (Cutscene + GPose predicate calls in `ShadowManager.UpdateShadows`), `ShadowView28_RenderSlot`, and `ShadowConfig` per-slot DSV offset (`+0x62` Retail / `+0x66` Bench). If `evBypassOk` fails, `T_GPU_V28` fails-safe to `SKIPPED`. Separately, `resolve_gpu_csm()` validates `csmOk` (`P_SHADOW_CSM_VF6` plus the `+0x1CD -> Camera_Base::UpdateConstants` 7-byte `40 55 57 48 8D AC 24` prologue check) while keeping `T_COUNT = 27`.
   - `T_BONESPIN`: locates the spinlock acquire entry and its stock yield thunk call target.
   - `T_ICM` vs `T_RAYTRI`: disambiguates twin loops by verifying whether they call `SST2` or `IntersectRayTriangleWithNormal`.
   - `T_CMDSORT`: confirms both `GatherCommands` sort call sites target the same function.
3. **Dynamic Operand Extraction**:
   - `Q32K`: extracts all 21 image constants (polynomial coefficients, `rcpps`/`rsqrtps` constants, sign LUT) directly from instruction operands and verifies duplicate references agree.
   - `PCB_DEC`: locates `65535.0f` and the `jae` loop exit dynamically inside `IntersectImpl`.
   - `T_STAGING`: cross-verifies `allocMgr`, `frameIdx`, `stagingOff`, `d3dBufOff`, and `mappedPtrOff` across 6 functions.
   - `T_GPU_DLSS`: scans `Dlss.UpdateSettings` (`+0..+0x240`) for the unique `4C 8B 3D <disp32>` (`RenderManager*` global: Retail `0x290D490` / Bench `0x2A25550`) and `66 41 89 97 <disp32>` (`minH` offset: Retail `+0x706` / Bench `+0x716`).
4. **Fault Isolation**: A failed target skips only its own feature (`SKIPPED`), surfaces the mismatch reason (`why[]`) in the UI banner and copied diagnostics, and leaves all other optimizations active.

### 0.3 Zero-Restart Atomic Runtime Toggle & Patch Integrity
The `.text` section is patched once at startup using minimal redirects into a near relay (`src/core/hook_engine.h`). Live toggling atomically swaps an 8-byte aligned destination pointer via `InterlockedExchangePointer`:

```text
[Original Entry] ── jmp rel32 ──▶ [Near Relay: jmp qword ptr [rip+0]]
                                        │
                   ┌── ON  ─────────────┴───────────── OFF ──┐
                   ▼                                         ▼
           [Optimized hk_*]                     [Trampoline / Relocated Original o_*]
```

- **Multi-Slot Atomic Groups**: `gpu_cmd_batch` groups 4 relay slots (`CommandSetRenderTarget`, `CommandSetViewport`, plus `ExecuteCommands` `case 8` and `case 9` UAV unbind switches) under one feature (`F_GPU_BATCH`). `occl_snapshot` groups 4 runtime-switchable `lock xadd` bypass relays alongside `PrepareOcclusion`. `gpu_perceptual` installs passive-standby `make_switch` relays pointing directly to `tramp` while OFF so enabling `Extra Boost` requires no restart.
- **Shared Relay Coordination**: `gpu_copy_dedup` and `gpu_shadow_cache` share `RenderThread_Frame` and `ExecuteCommands`. `ExecuteCommands` reverts immediately when both are off, while `RenderThread_Frame` stays attached for one cleanup frame whenever `g_gpuExecNeedRelease` or `g_gpuExecNeedReset` is pending so pooled shadow textures are always released before detaching to `o_GpuRtFrame`.
- **Integrity & Overwriter Attribution (`feat_intact`, `feat_overwriter`)**: Re-reads patched bytes on status refresh. When overwritten by another mod (`OVERWRITTEN`), `feat_overwriter()` performs `VirtualQuery`-validated read-only reads of foreign jump encodings (`E9`, `EB`, `FF 25 [rip]`, `48 B8 + FF E0`, `49 BB + 41 FF E3`), follows up to 2 non-module relay hops, and resolves the overwriting DLL basename via `GetModuleHandleExW`.

### 0.4 Bit-Exact Floating-Point Equivalence & Lossless GPU Constraints
- **CPU Floating-Point (`-ffp-contract=off` & `%{vex3%}`)**: Game inputs may contain `NaN`, `-0.0f`, and denormals. On x86 SSE/AVX, when both operands are `NaN`, instructions return the **first source operand's** `NaN` payload and sign (quieted). Builds disable FMA contraction (`/clang:-ffp-contract=off`) and ordered kernels pin operand order via inline assembly in `src/kernels.h`:

```cpp
// src/kernels.h - preserve first-operand NaN precedence
static inline __m128 add_o(__m128 a, __m128 b) { __asm__("addps %1, %0" : "+x"(a) : "x"(b)); return a; }
static inline __m128 mul_o(__m128 a, __m128 b) { __asm__("mulps %1, %0" : "+x"(a) : "x"(b)); return a; }

// %{vex3%}: prevents LLVM from reversing commutative VEX operands to shrink VEX3 -> VEX2
KERN_TARGET("avx") static inline __m256 add_o256(__m256 a, __m256 b) {
    __m256 r; __asm__("%{vex3%} vaddps %2, %1, %0" : "=x"(r) : "x"(a), "x"(b)); return r;
}
```

- **Why Vanilla GPU Headroom Is Tighter**: Under strict bit-exact output, shader math changes, pass pruning, and resolution scaling are forbidden. Valid vanilla lossless GPU targets therefore narrow to **(1) redundant full-resource copies**, **(2) unchanged intra-frame shadow sub-passes**, **(3) implicit flushes on incomplete async query polls**, and **(4) redundant D3D11 API unbind/state calls**. Pass throttling and built-in shader selection are strictly isolated in the opt-in perceptual subsystem (Section 4.5, default `0`, disabled in `VERIFY_EQUIVALENCE`).

### 0.5 Dual-Execution Verification & Offline Test Suite
`out\verify\{version,dinput8}.dll` (`VERIFY_EQUIVALENCE`) executes both optimized and stock paths live:
- **CPU**: Tracks `bitExact`, `withinTol`, and `mismatches` via `KStats` / `FStats`, including post-acquire verification for `bone_spinlock`.
- **GPU**:
  - `gpu_copy_dedup` / `gpu_shadow_cache`: performs `D3D11_USAGE_STAGING` readback and row-wise `memcmp` via `gpu_verify_tex_equal()` while still executing the original pass so the game sees stock output.
  - `gpu_query_dnf`: cross-checks every `DONOTFLUSH` `S_OK` result against a synchronous `GetData(flags=0)` call.
  - `gpu_cmd_batch`: compares unbind bitmasks against reference scans, checks `RSGet*` viewport/scissor dirty-filter state equality, and verifies `CSGetUnorderedAccessViews` returns `nullptr` for every cleared slot.
  - Fault-injection flags (`g_finTestCorrupt`) ensure each verifier reliably catches deliberate mismatches.
- **Offline Suite**: `scripts/build.ps1` compiles all 4 DLLs and 21 test executables (including `perceptual_selftest.exe`); `scripts/run_offline_tests.ps1` runs **43 verification executions** across Bench/Retail read-only mappings, live D3D11/NGX, perceptual stubs/auto-bypass, proxy forwarding, and tray UI.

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

### 1.3 `pcb_wrapper` (`MeshPCB.IntersectWrapper`)
- **Stock Inefficiency**:
  Zero-initializes a 256 × 12 B = **3,072 B (3 KB)** stack vertex buffer using a 12-byte scalar store loop on every terrain collision query before passing it as the 5th argument to `IntersectImpl`. Profiling showed 91-93% of wrapper time went to this zero loop.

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

- **Equivalence & Safety**: Preserves zero initialization by default as a guard against malformed data (`pcb_skip_zero=1` optionally omits it) and passes `rcx..r9` and `rax` untouched.

### 1.4 `pcb_decode` (`MeshPCB.IntersectImpl` Leaf Vertex Decode)
- **Stock Inefficiency**:
  Reads leaf nodes (`+0x10 min[3]`, `+0x1C max[3]`, `+0x28 u16 numComp`, `+0x2C u16 numRaw`, `+0x30 raw[numRaw] + u16[3] comp[numComp]`), copies raw vertices with `memcpy`, then dequantizes compressed `uint16[3]` vertices **one at a time** via a scalar `cvtdq2ps -> mulss -> addss` loop.

```cpp
// After (src/kernels.h, kern::pcb_decode_leaf) - 4 vertices = 12 floats (3 x 4 lanes) at once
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

### 1.6 `raytri_batch` (Ray vs Leaf Triangle Loops — 2 Variants)
- **Stock Inefficiency**:
  Two leaf loops (with and without material filter) test each triangle individually via `IntersectRayTriangleWithNormal` (Möller–Trumbore), incurring full call overhead on misses.
- **Optimization (`src/kernels_o4.h`, `kern::raytri_loop`, AVX2/SSE)**:
  Collects up to 8 material-passing triangles, evaluates `rt_live8` (AVX2) for 5-8 triangles or `rt_live4` (SSE) for 1-4 triangles (avoiding 8-wide setup cost on small leaves) using exact parenthesization (`RT_LIVE`), and dispatches only survivors via `_BitScanForward`.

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

## 2. Character & Animation (5 Features)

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

### 2.2 `q32_batch` (`unpackQuaternion32` B-Spline Caller)
- **Stock Inefficiency**:
  The B-spline key caller (degree 1-3 -> 2-4 keys) invoked scalar-width `unpackQuaternion32` once per key; each call decoded only one quaternion in XMM registers.
- **Optimization (`src/kernels.h`, `kern::q32_pair` / `q32_batch`, AVX2)**:
  Hooks the caller to decode 2 quaternions simultaneously in the low and high 128-bit lanes of YMM registers (`q32_pair(K, a, b)`), finishing 4 keys in 2 passes. All 21 image constants (`Q32K`: polynomial coefficients, `rcpps`/`rsqrtps` constants, sign LUT) are dynamically extracted by the AOB resolver from `unpackQuaternion32` operands.
- **Equivalence & Safety**: Exhaustively verified over all $2^{32}$ possible 32-bit inputs with 0 bit mismatches under both default MXCSR and `FTZ|DAZ`.

### 2.3 `pose_avx2` (`hkaPose` Copy & `calculateBoneModelSpace`)
- **Stock Inefficiency**:
  1) `setPoseLocalSpace` / `setPoseModelSpace` copied `n × 48` byte poses and `uint32_t` flags in short scalar/SSE steps.
  2) `calculateBoneModelSpace` flagged dirty ancestors with `0x08` and then **linearly scanned all bones `0..boneIdx`** even when the ancestor chain only had a handful of dirty bones.

```cpp
// Before: mark_dirty_ancestors_bit8(boneIdx); for (i = 0..boneIdx) if (flags[i] & 8) update(i);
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

### 2.4 `skinning_avx2` (`get4x4ColumnMajor` + Skinning Loop)
- **Stock Inefficiency**:
  For every skinned bone, the loop called `hkQsTransformf::get4x4ColumnMajor` (3 nested helper calls + stack spills), evaluated `worldRows * bone * invBind` using 18 slow `haddps` instructions, and on Retail ran a scalar 3×4-to-4×3 in-place transpose.
- **Optimization (`src/kernels_ext.h`, `kern::qs_to_mat4_sse`, `kern::qs_to_mat4_2x_avx2`, `kern::skinning_build_loop`)**:
  Replaces standalone `get4x4ColumnMajor` with a single-block XMM kernel (`kern::qs_to_mat4_sse`, preserving `0.0f * rot` scale masks for `-0.0f`/QNaN exactness). Inside `kern::skinning_build_loop`, a 2-bone 256-bit AVX2 fast path (`kern::qs_to_mat4_2x_avx2` + inlined YMM `worldRows`/`invBind` multiplies) processes two clean bones in parallel with hoisted YMM world broadcasts, cached `(poseIdx, pose, flags, ms)` lookups, and software prefetch ahead, falling back cleanly to the 1-bone path for dirty bones or odd tails. All 18 `haddps` ops are replaced with `_MM_TRANSPOSE4_PS` + broadcast `mulps`/`addps`, and Retail's 4×3 output (`transpose4x3=1`) is packed directly in SIMD:

```cpp
// After - Retail 4x3 transposed store (skinning_build_loop)
__m128 c0 = r0, c1 = r1, c2 = r2, c3 = zero;
_MM_TRANSPOSE4_PS(c0, c1, c2, c3);
const __m128 tA = _mm_shuffle_ps(c0, c1, _MM_SHUFFLE(0, 0, 2, 2));
_mm_storeu_ps(dst + 0, _mm_shuffle_ps(c0, tA, _MM_SHUFFLE(2, 0, 1, 0)));
_mm_storeu_ps(dst + 4, _mm_shuffle_ps(c1, c2, _MM_SHUFFLE(1, 0, 2, 1)));
const __m128 tB = _mm_shuffle_ps(c2, c3, _MM_SHUFFLE(0, 0, 2, 2));
_mm_storeu_ps(dst + 8, _mm_shuffle_ps(tB, c3, _MM_SHUFFLE(2, 1, 2, 0)));
```

### 2.5 `bone_spinlock` (`BoneSimulatorTask` TTAS + `_mm_pause` Spinlock)
- **Stock Inefficiency**:
  The bone simulation worker spinlock looped up to `100,000` times issuing `lock cmpxchg` unconditionally on every iteration, generating heavy cache-line invalidation traffic across CPU cores under animation contention.
- **Optimization (`src/features/bone_spin.h`, `hk_BoneSpinAcquire`)**:
  Tries a single fast acquire (`_InterlockedCompareExchange(lock, 1, 0)`), then enters a read-only test-and-test-and-set (TTAS) loop with `_mm_pause()` for `256` iterations before falling back to the AOB-resolved stock yield thunk (`o_BoneYieldThunk(0)`).
- **Equivalence & Safety**: Preserves exact mutual-exclusion acquire semantics (`*lock == 1` verified post-acquire in `VERIFY_EQUIVALENCE`) with zero behavioral change.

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

### 3.2 `posttick_skip_idle` (`Notifier.Link` / `Unlink` Active List)
- **Stock Inefficiency**:
  Most nodes in the PostTick linked list are idle during a given frame or point to trivial `0xC3` (`ret`) no-op stubs, yet every node is dereferenced and virtually called every frame.
- **Optimization (`src/features/posttick.h`, `ActiveList`, `pt_node_need`)**:
  Hooks `Notifier.Link` and `Unlink` to maintain dense pointer arrays (`g_activeA` / `g_activeB`, backed by an open-addressing hash map with O(1) swap-remove).

```cpp
// src/features/posttick.h - inspect verified resource flags; keep unknown vtables active conservatively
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

### 3.3 `occl` (`CullingManager::SoftwareOcclusionInner`)
- **Stock Inefficiency**:
  Projects 8 bounding-box corners sequentially (1 corner per iteration) and checks a C++ thread-safe static guard on `{1,1,0,0}` every call.
- **Optimization (`src/kernels.h`, `kern::occl_avx`, `kern::occl_sse`)**:
  Broadcasts matrix rows (`c0..c3`, `d0..d3`) into both 128-bit halves of YMM registers to transform 2 corners per loop step (4 iterations total), hoists loop-invariant `1.0f * c3`/`d3`, removes the static guard, and preserves exact NaN precedence with `add_o256`/`mul_o256` (`%{vex3%}`).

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
- Also installs 4 runtime-switchable bypass relays (`g_occlXaddPatched`) that skip the dead write-only `lock xadd` telemetry counters at `mgr+0x2648`/`+0x264C` while enabled.

### 3.5 `frustum_avx2` (`Culling::Frustum` — 4 Kernels)
- **Stock Inefficiency**:
  `FrustumBatch`, `FrustumSphereSingle`, `FrustumAABBSingle`, and `FrustumCullChunk` tested 8 frustum planes in two 4-plane SSE halves.
- **Optimization (`src/kernels_ext.h`, `kern::frustum_*_avx2`)**:
  Packs all 8 planes into one YMM register (`[hi(4..7) | lo(0..3)]`) in a single pass while keeping exact `((cx*nx + d) + cy*ny) + cz*nz` evaluation order and `_CMP_LT_OS` NaN semantics. `FrustumCullChunk` fuses Phase-1 sphere and Phase-2 AABB checks into a single 8-plane loop while reusing sphere centers (falling back to original if `frustumCount > 64`).

### 3.6 `cull_opt` (`CullingManager` TrimClear & BucketScan)
- **Stock Inefficiency**:
  `TrimClear` unconditionally `memset`-zeroed the entire `40,960 × 16 B = 640 KB` visibility buffer every frame, and `BucketScan` walked all 1,280 `uint32_t` bitmask words with a 32-unrolled scalar loop.

```cpp
// After (src/kernels_ext.h) - skip empty 256-slot blocks using (cur | prevMask) + AVX2 testz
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

### 3.8 `alloc_lock` (`AllocatorPool` & `AllocatorHeap` — 5 Methods)
- **Stock Inefficiency**:
  `AllocatorPool` (`CS` at `a1+344`) and `AllocatorHeap` (`CS` at `a1+96`) held their `CRITICAL_SECTION` locks across `memcpy` and parent allocator calls (`parent->Allocate` / `parent->Free`), inflating multi-thread lock contention.

```cpp
// Before: EnterCS -> [GetSize + parent->Alloc + memcpy + parent->Free] -> LeaveCS
// After (src/alloc_opt.h - pool_realloc / heap_free):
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

- **Equivalence & Safety**: Includes `bumpCand` (`+0x38 == 1`) fallback to guarantee no queued job can stall with sleeping workers. Epoch-guarded all-awake tracking (`g_chainSleepEpoch` / `g_chainAllAwakeEpoch`, `skipScans`) skips redundant thread scans when every worker is already awake, and workers spin briefly (`kChainSpinIters = 128` `_mm_pause()` iterations, `spinReclaims`) before sleeping to reclaim back-to-back queued jobs without kernel waits.

### 3.10 `staging_pool` (`DynBuf`/`VB`/`IB` Map + Upload — 6 Hooks)
- **Stock Inefficiency**:
  Every dynamic/vertex/index buffer `Map` allocated a fresh staging block from the graphics allocator, and `Upload` freed it right after `UpdateSubresource`, creating heavy allocator churn every frame.

```cpp
// After (src/features/staging_pool.h & src/staging_pool.h)
// 1) In-place reuse via lock-free capacity registry (reg[]) -> hybrid_safe_getsize fallback
if (cur) {
    const size_t cap = g_stagingPool.fast_getsize((const uint8_t*)alloc, cur);
    if (cap >= reqSz && cap > 0) return cur;             // zero alloc / zero free / zero CS
    if (!g_stagingPool.try_push(alloc, cur)) vt_free(alloc, cur);
}
// 2) Lock-free 10-bucket (64 B..32 KB, alignas(64) SLIST_HEADER) pool fallback to vt_alloc
void* p = g_stagingPool.try_pop(reqSz, &allocSz);
if (!p) p = allocopt::vt_alloc(alloc, allocSz, 16);
```

- **Equivalence & Safety**: A `32,768`-slot lock-free epoch-tagged capacity registry (`StagingPool::reg[]`, `regHits`) avoids acquiring `AllocatorPool`'s `CRITICAL_SECTION` on `99.7%+` of in-place reuses, with O(1) `bump_epoch()` invalidation on `drain()`. Never pools `0xFFFF` direct blocks or non-16-byte-aligned pointers, flushes stats in 4,096-op `thread_local` batches, and calls `drain()` cleanly on disable/detach.

---

## 4. GPU Pipeline & Opt-In Perceptual Optimizations

### 4.0 FFXIV DX11 Command Submission Architecture
The render thread submits the main view (`viewId = 30`) via `RenderThread_Frame` -> `ImmediateContextDX11.ExecuteCommands(immCtx, viewId, cmdCounter, entries, count)`.

| Structure / Offset | Meaning |
| :--- | :--- |
| `GpuCmdEntry` (`16 B`) | `{ uint32_t key; uint32_t pad; const void* cmd; }` (`entries` stride) |
| `immCtx + 6072` (`0x17B8`) | Underlying `ID3D11DeviceContext*` |
| `immCtx + 40 / +80 / +6065` | Currently bound RTV[0..4], DSV, and PushRT `stackDepth` |
| `dev + 0x900` | Triple-buffered `frameIdx` (`0..2`) |
| `dev + 0xD8 + 8 * flat` | Sub-view command array (`flat = subViewId + 87 * frameIdx`, `subViewId < 87`) |
| `dev + 0x648 + 4 * flat` | Sub-view command count (`subCount`) |
| `texWrap + 104` | Underlying `ID3D11Resource*` |
| `texWrap + 72 / +76 / +88 / +92` | `width`, `height`, format ID, flags (`0x200000` exclusion) |

Relevant command opcodes: `0x0 CommandSetRenderTarget`, `0x1 CommandSetViewport`, `0x4 CommandClear`, `0x5..0x7 Draw*`, `0x8..0x9 Dispatch*`, `0xB CopySubresourceRegion`, `0xC Stretch/Resolve`, `0xE ExternalCallback` (DLSS/ImGui), `0x13 ExecuteSubView` (`32..63` = local-light shadow maps), and `0x14/0x15 PushRT/PopRT`.

### 4.1 `gpu_copy_dedup` (Redundant Full Copy Elision)
- **Stock Inefficiency**: Main view (`viewId == 30`) repeatedly emits full-texture `CopySubresourceRegion` (`op 0xB`) calls for identical `(dstRes, dstSub, srcRes, srcSub)` pairs with no intervening modification.
- **Implementation (`src/features/gpu_exec.h`)**:
  - `gpu_is_fast_full_copy()` accepts only full-subresource copies (`+20/+24/+48/+72 == 0`), matching formats, `dst != src`, and `(dstFlags & 0x200000) == 0`.
  - A 64-entry table (`g_copyTab`) tracks active copies and invalidates affected resources (or all entries) across `op 4`, `op 5..7`, `op 8..9`, `op 0xB/0xC`, `op 0xE`, and mutating `op 0x13` sub-views.
  - On duplicate hits, preceding commands flush via `flush_before(i)` and the redundant `op 0xB` is skipped.
- **Pitfall & Fix (`c46ed6d`)**:
  Early builds flushed `g_copyTab` on every non-shadow `op 0x13`, letting empty or state-only sub-views wipe valid copy history. `gpu_scan_subview_effects()` now inspects sub-view opcodes (`bit 0` = texture mutation, `bit 1` = RTV/DSV state change), preserving copy history across read-only/empty sub-views (`100,199 / 531,894` = **`18.8%`** full copies elided in EVERCOLD BENCH).

### 4.2 `gpu_shadow_cache` (Local-Light Dynamic Shadow Cache)
- **Stock Inefficiency**: Within a single frame, local-light shadow sub-views (`VIEW_32..63`) repeatedly run identical `op 4 (depth=1.0f clear) -> [op 1 SetViewport] -> op 0x13` sequences against the same DSV, viewport, and command buffer.
- **Iteration & Two-Tier Redesign (`2dd8719` -> `be1b2eb`)**:
  Early eager `CopyResource` caching regressed on tiny 1-2 draw shadow passes where allocation and copy costs exceeded the draw cost. The final design uses two tiers:

```cpp
// src/features/gpu_exec.h
static constexpr uint32_t kGpuShadowSlots = 32;        // VIEW_32..63
static constexpr uint32_t kGpuShadowPoolCap = 8;       // pooled D3D11Texture2D backups
static constexpr uint32_t kGpuShadowLazyMinDraws = 16; // gate backup copies by draw cost
```

1. **Zero-Copy Resident DSV (`g_shResidentSlot`, `g_shActiveDsv`)**: Skips `op 4 + op 0x13` with zero texture copies whenever the previous shadow pass is still resident on the bound DSV.
2. **Draw-Cost Gate + Lazy Copy-on-Overwrite + Zero-Restore SRV Swap**: Allocates from `g_shPool[8]` and copies only when a resident heavy shadow map (`draws >= 16`) is about to be overwritten. When a pooled backup is later sampled in `C5.0` while another slot resides on the shared DSV, `gpu_shadow_cache` swaps the pooled texture's SRV directly into `texWrap` (invalidating matching VS/PS/CS SRV caches) instead of issuing `CopyResource` back to the DSV — eliminating `100%` of DSV restore copies in live Retail (`51,976` hits, `18,702` swaps, `restores=0`). Tiny `0`-draw sub-views bypass caching entirely (`g_gpuShadowSkippedTiny`).
- **Observed Behavior**: In EVERCOLD BENCH, skips `2,404,274` empty/tiny passes and serves `3,094` (`3,459` Full) shadow hits with only **`2`** pooled texture allocations.

### 4.3 `gpu_query_dnf` (Non-Flushing GPU Query Poll)
- **Stock Inefficiency**: `QueryRingPoll` walks the `0x2000`-slot async query ring (3 cursors at `ring + 0x10014` / `+0x10018`) calling `ctx->GetData(asyncObj, dst, sz, 0)` on `*(dev + 0xE0AB0)`, causing implicit WDDM command-buffer flushes whenever an occlusion/timestamp query is incomplete.
- **Implementation & Anti-Starvation Guard (`src/features/gpu_query.h`)**:
  - Uses `D3D11_ASYNC_GETDATA_DONOTFLUSH` to defer incomplete queries without flushing (`qType == 5` defers immediately; `qType == 4` handles 16-byte disjoint structs).
  - If the same ring slot stalls for `kGpuQueryMaxDeferStreak = 3` consecutive polls, a single `flags = 0` flush prevents starvation.
- **Observed Behavior**: EVERCOLD BENCH GPU-Only recorded `ready=1,333,808`, `deferred=40,246`, **`flushes=0`** (CPU+GPU Full: `deferred=60,376`, **`flushes=0`**).

### 4.4 `gpu_cmd_batch` (Bitmask-Driven SRV/UAV Batched Unbinds & Viewport/Scissor Filtering)
- **Stock Inefficiency**:
  1) `CommandSetRenderTarget` scanned 72 SRV cache entries (`8 VS @+808`, `32 PS @+1008`, `32 CS @+5104`) × up to 6 targets (`432` checks) and cleared colliding SRVs one slot at a time.
  2) `ExecuteCommands` `case 8` (`Dispatch`) and `case 9` (`DispatchIndirect`) cleared up to 8 CS UAVs (`+0x16E8`) with individual `CSSetUnorderedAccessViews(slot, 1, ...)` calls.
  3) `CommandSetViewport` and `CommandSetRenderTarget` unconditionally re-submitted unchanged viewports and scissor rectangles.
- **Implementation (`src/features/gpu_batch.h`)**:
  - Walks only set bits in engine active masks (`+992`, `+1768`, `+6056`, `+0x17AC`) via `_BitScanForward`.
  - Coalesces contiguous slots into `(first, run)` calls using `kNullSrvs[32]` and `kNullUavs[8]` (`kInitCounts = {~0u...}`), wired through a 4-slot atomic relay (`SetRT`, `SetVP`, and relocated `case 8`/`case 9` switches).
  - Applies zero-stale-state dirty filtering via user-mode `RSGetViewports` / `RSGetScissorRects` (`gpu_apply_viewport_filtered`, `gpu_apply_scissor_filtered`, tracked as `vpSaved` and `scissorSaved`) and preserves exact `immCtx+0x17B0` state on null-RTV/DSV binds.

```cpp
// src/features/gpu_batch.h - coalesce contiguous unbind runs
while (pending) {
    unsigned long first = 0;
    _BitScanForward(&first, pending);
    uint32_t run = 1;
    while ((first + run) < 8u && (pending & (1u << (first + run))) != 0) ++run;
    const uint32_t runMask = ((1u << run) - 1u) << first;
    pending &= ~runMask;
    d3dCtx->CSSetUnorderedAccessViews((UINT)first, (UINT)run, kNullUavs, kInitCounts);
    ++calls;
}
```

- **Observed Behavior**: Saves `1,025,810 / 3,259,670` (**`31.5%`**, CPU+GPU Full `1,096,197`) CS UAV unbind calls plus `640,815` batched SRV unbinds per benchmark run, and millions of redundant viewport/scissor calls per live Retail session.

### 4.5 Opt-In Extra Boost Suite (4 Non-Menu Options) & 4-Way Auto-Bypass
Standalone subsystem (`src/features/gpu_perceptual.h`, coordinated with `gpu_exec.h` and `skinning.h`, outside `SWIFTCAST_FEATURES`) designed for GPU- and crowd-heavy scenes without lowering any in-game graphics menu option and **without hiding housing furniture or indirect lights** (respecting Square Enix's Patch `7.51` display-culling rollback and indirect-lighting behavior). Every option defaults strictly **OFF** (`gpu_v28_shadow_throttle=0`, `gpu_v28_moving_interval=2`, `gpu_csm_far_throttle=0`, `gpu_refract_coalesce=0`, `cpu_crowd_anim_throttle=0`, `gpu_perceptual_auto_bypass=1`), installs passive-standby relays when OFF, and stays forced OFF in `VERIFY_EQUIVALENCE`. (An earlier prototype that switched `GTAO: High` to `GTAO: Standard` was removed in `v1.3.1` because it duplicated an in-game graphics option.)

1. **Smart Local Light Shadows (`gpu_v28_shadow_throttle`)**:
   - Hooks `ShadowView28_RenderSlot` (`VIEW_64..83`) while leaving `ShadowView28_Dispatch` returning `1` so shadowed lighting shaders remain selected without popping.
   - Guards on dedicated per-slot DSV allocation (`per_slot_dsv != 0` at `shadowCfg + 0x62` Retail / `+0x66` Bench).
   - Skips unchanged static local-light shadow redraws with a `~32`-frame staggered heartbeat, spaces refreshes at `2`/`3`/`4`-frame intervals while `dirty_objs > 0` (`ShadowManager + 0x4B8`) followed by a crisp settle render when `dirty_objs -> 0`, and includes a same-frame repeat guard for `C5.0`.
   - Invalidates immediately on any light pointer, DSV resource, flags/type, position/rotation/scale, range, or `resScale` delta. Converts the engine's `0/1` double-buffer `mapFrameIdx` into a lock-free monotonic 32-bit frame counter (`frameClock`).
2. **Distant Sun Shadow Pacing (`gpu_csm_far_throttle`)**:
   - Hooks `CSM` camera virtual method `vf6` (`kShadowCsmVf6`, validated `csmOk` alongside `Camera_Base::UpdateConstants` 7-byte prologue `40 55 57 48 8D AC 24` without changing `T_COUNT == 27`).
   - Leaves near cascades `CSM0` and `CSM1` 100% `1/1`. Alternates `CSM2` (even refresh / odd freeze) and `CSM3` (odd refresh / even freeze), freezing `[cam+0x10..0x9B]` and calling `UpdateConstants` on reused frames via a main-to-render double-buffer plan (`csmBufPlan[1 - (dev[+0x900] & 1)][slot]`).
   - Caches full-atlas depth snapshots (`CopyResource`) in 2 persistent textures and restores only the reused cascade strip via a precompiled `SV_Depth` shader (`gpu_csm_snapshot_slot` / `gpu_csm_restore_tile`), saving and restoring all touched D3D11 pipeline state objects.
3. **Refraction Copy Coalescing (`gpu_refract_coalesce`)**:
   - Scoped across the `CB.*` translucent/refraction pass (`CB.0..CB.C`, `(key & 0xFF000000u) == 0xCB000000u`) using an 8-entry table (`g_refractTab`).
   - Executes the 1st full copy, coalesces subsequent identical `(dst, dstSub, src, srcSub)` copies across `CB.0 -> CB.4 -> CB.8 -> CB.C` even after draws to `src`, preserves 100% of draws, invalidates on clears/writes to `dst` (not `src`), and leaves copies outside `0xCB` untouched.
4. **Distant Crowd Animation Pacing (`cpu_crowd_anim_throttle`)**:
   - Lives inside `src/features/skinning.h` (`namespace crowd_anim`, `#ifndef VERIFY_EQUIVALENCE`) factoring `dst = worldRows * (BoneModel * InvBind)` via `crowd_build_local` + `crowd_apply_world` (exact for both `transpose4x3 == 0` and `1` using 16-byte-safe loads/stores across the 48-byte stride).
   - Uses a lazy `HeapAlloc` 16-shard x 32-slot cache (static `SRWLOCK_INIT`, zero allocation while OFF; freed in `crowd_anim_shutdown()` on detach). Reuses same-frame multi-view bone math across all distances (3-bone `flags0` + `ms0` fingerprint validating bone indices against `hkaSkeleton + 0x30`, `*(pose0) + 0x30`, while keeping `hkaPose + 0x38` `syncWord38` separate as the sync flag word) and alternate-frame `1/2` bone math only when view-space distance `>= 22m`, always updating `worldRows` and running `calcBoneFn` outside locks. Safely bypasses multi-pose (`boneIdx >> 12 != 0`) and `count > 256`.
- **4-Way Automatic `1/1` Quality Bypass (`eval_bypass_mask` + `note_camera`)**:
  - Evaluated once per frame and cached lock-free in `bypassCache`, automatically restoring full stock quality and invalidating cached histories (`v28ResetGen`, `csmResetGen`, `crowdResetGen`) across all 4 options during:
    1. **Cutscenes** (`ShadowManager+0x1ED` + `EventFramework::IsInCutscene`),
    2. **Group Pose (`/gpose`)** (`UIModule::IsInGPose`),
    3. **High-Res / Supersampled Captures** (`Device+0x7A` resize request, resolution transitions, or `SwapChain > ClientRect + 16 px` with a `180`-frame settle cooldown),
    4. **Camera Cuts** (`dot < 0.85` or `|dc3w| > 3.0` on `CullingManager+0x25B0` with a `4`-frame cooldown; fires whenever any of the 4 options is ON).

---

## 5. Native NVIDIA NGX DLSS Bridge & HUD-Less RCAS

### 5.1 Stock Pipeline Layout & OptiScaler Auto-Yield
Stock FFXIV ships `nvngx_dlss.dll 3.5.10.0`, locked to Preset C with no DLAA, UltraQuality, custom scale, Transformer presets (J/K/L/M), or sharpening controls. `src/features/gpu_dlss.h` implements a standalone native NGX bridge (`dlss_override=0` by default, outside `SWIFTCAST_FEATURES`).

| Structure / Offset | Field | Purpose |
| :--- | :--- | :--- |
| `DlssObj + 0xA0` (`0x2C B`) | `desired` (`DlssCfgBlock`) | `outW/H`, `renderW/H`, `minW/H`, `maxW/H`, `perfQuality`, `preset`, `sharpness` |
| `DlssObj + 0xCC` (`0x2C B`) | `active` (`DlssCfgBlock`) | Currently active NGX feature config |
| `DlssObj + 0x158 / +0x160` | `ngxParams` / `ngxHandle` | NGX parameter and handle pointers |
| `DlssObj + 0x181` | `flags` | `0x01=init`, `0x02=created`, `0x10=pending`, `0x20=queued` |
| `NgxD3D11DlssEvalParams + 0x00 / +0x08` | `pInColor` / `pInOutput` | Input/output D3D11 textures (RCAS runs on `pInOutput`) |
| `+0x18 / +0x20` | `pInDepth` / `pInMotionVectors` | Depth / motion vector textures |
| `+0x30 / +0x34` | `InRenderSubrectW / H` | Actual evaluated input resolution |
| `+0x3C / +0x40` | `InMVScaleX / Y` | Motion vector scaling factors |

Hooks 4 functions (`NGX_Init`, `Dlss.UpdateSettings`, `Dlss.CreateFeatureCallback`, `NGX_EvalExt`) and calls 2 helpers (`Dlss.QueryOptimalSettings`, `Dlss.ReleaseFeature`).
- **OptiScaler Auto-Yield (`detect_optiscaler`)**: Scans candidate proxy DLLs (`winmm.dll`, `dxgi.dll`, `dbghelp.dll`, `nvngx.dll`, `d3d12.dll`, `winhttp.dll`, `wininet.dll`, `version.dll`, `OptiScaler.dll`, `OptiScaler.asi`, skipping Swiftcast's own module) across loaded non-System32/SysWOW64 modules and the game directory, **verifying the PE Export DLL name and `RT_VERSION` resource via pure file I/O (zero `LoadLibrary` calls under loader lock)** rather than trusting filenames or a leftover `OptiScaler.ini`. This prevents false positives with ReShade (`dxgi.dll` exporting `ReShade64.dll`) and yields cleanly only when OptiScaler is actually present.

### 5.2 Driver OTA Discovery, Cache Staging & Preloaded-Module Bug Fix
1. **Pure `KERNEL32` Discovery & Deferred Staging**: Driver OTA discovery (`ensure_ota_scanned()` / `find_best_ota()`) runs **outside** the `DllMain` loader lock (on UI thread startup or first `hk_NgxInit`). It scans `C:\ProgramData\NVIDIA\NGX\models\dlss\versions\*\files\160_E658700.bin` (with dynamic `advapi32.dll` fallback reading `HKLM\SYSTEM\CurrentControlSet\Services\nvlddmkm\NGXCore\NGXPath`), parses PE32+ `RT_VERSION` (`0xFEEF04BD`) purely via `CreateFileW` + `ReadFile` (no `LoadLibraryExW`), stages the newest DLL to `%LOCALAPPDATA%\Swiftcast\dlss_cache\nvngx_dlss.dll`, and redirects `NgxFeatureCommonInfo::PathListInfo` inside `hk_NgxInit`. All 4 DLSS hooks install all-or-nothing with prologue rollback, and `hk_DlssCrtCb` snapshots `arg` fields before calling `o_DlssCrtCb` (which frees `arg` on return).
2. **Double-Load Bug Fix (`a3141f2`)**:
   - **Symptom**: Even after restarting with `dlss_override=1`, `dlss_dll_source=0 (OTA)`, and `dlss_preset=11 (K)`, the UI stayed on `Restart Needed` and logs reported `ver=3.5.10.0 (Stock)` and `preset=Auto (clamped)`.
   - **Root Cause**: `ffxiv_dx11.exe` calls unhooked `NVSDK_NGX_D3D11_GetFeatureRequirements` (`Retail +0x206DE40`) *before* `Dlss.Init -> NGX_Init` (`+0x206DFD0`), leaving stock `game\nvngx_dlss.dll` (`3.5.10.0`) loaded alongside staged `dlss_cache\nvngx_dlss.dll` (`310.9.16.0`). Basename-only `GetModuleHandleW(L"nvngx_dlss.dll")` always matched the preloaded `3.5.10.0` module first.
   - **Fix**: `resolve_loaded_dlss_module()` checks the full staged path (`stagedDir\nvngx_dlss.dll`, plus `GetFullPathNameW` normalized form) before falling back to basename lookup, and updates `startupCustomDll` under `pathLock` (`SRWLOCK`) when Custom (`3`) actually loads.

### 5.3 Spurious-Free `hk_DlssUpdate` & Version-Safe Preset Clamping
- **`self->flags |= 0x10u` Masking**: `hk_DlssUpdate` temporarily sets bit `0x10` around `o_DlssUpdate` so stock logic updates optimal tables without tearing down our overridden feature on steady frames (`0` spurious releases). It calls `o_DlssReleaseFeat` and recreates once only when `0x2C`-byte `active != desired`.
- **8 Modes**: `Game`, `DLAA` (`PQ=5`, 100%), `UltraQuality` (`1/1.3 ≈ 76.9%`, `PQ=2` avoiding deprecated `PQ=4`), `Quality`/`Balanced`/`Perf`/`UPerf` (via `o_DlssOptSet` cache), and `Custom` (`33-100%`, **default `dlss_custom_scale=75` (`75%`)**, stock integer-truncated `(uint32_t)((float)outW * scale)` matching `Upscaler_2DB7D0` without even-rounding + `nearest_pq`). `DRS Lock` sets `min = max = render`; NGX built-in sharpness stays `0.0f` (deprecated since DLSS 2.5.1+) in favor of optional RCAS.
- **Version Clamping (`clamp_preset`)**:
  - `< 3.7`: `Auto (0)` or `C (3)` only (`E/J/K/L/M -> Auto`)
  - `3.7 - 309.x`: up to `E (5)` (`J/K/L/M -> E`)
  - `310.0 - 310.4`: up to `L (12)` (`M -> K`)
  - `310.5+`: full support including `M (13)`

### 5.4 `RenderManager` Live Resize Trigger for `DynamicRezoType=0`
- **Symptom (pre-`bd32820`)**: With in-game Dynamic Resolution disabled (`DynamicRezoType=0`), switching live from `DLAA` (`2560x1440`) to `Quality` (`1706x960`) recreated the NGX handle at `1706x960`, yet GPU frame time remained `9.58 ms`.
- **Root Cause**: Instrumenting `evalParams->InRenderSubrectW/H` inside `hk_NgxEvalExt` revealed the game kept submitting `2560x1440`. Disassembling `Dlss.UpdateSettings` (`4C 8B 3D <disp32>` `RenderManager*` at Retail `0x290D490` / Bench `0x2A25550`, `66 41 89 97 <disp32>` `minH` write at Retail `+0x706` / Bench `+0x716`) showed `RenderManager::TickDynamicResolution` reads:
  - `curRenderH` (`uint16_t`) at `minHOff - 4` (Retail `+0x702` / Bench `+0x712`)
  - `resizeFlag` (`uint8_t`) at `minHOff + 2` (Retail `+0x708` / Bench `+0x718`)
- **Fix**: `resolve_gpu_dlss()` extracts `(dlssRmPtr, dlssRmMinHOff)` structurally, and `trigger_render_target_resize(wantRenderH)` sets both fields whenever `arg3 != 0` and resolution changes (including rollback to stock). Live evaluation immediately dropped from `in=2560x1440` (`9.58 ms`) to **`in=1706x960` (`6.985 ms`, `+34.3% FPS`)**.

### 5.5 HUD-Less Post-DLSS FidelityFX RCAS Compute Pass
- **Execution Point**: Runs in `hk_NgxEvalExt` immediately after `o_NgxEvalExt` on `pInOutput`, strictly *before* HUD/UI rendering (zero UI ringing).
- **Shader (`tools/rcas.hlsl` -> `tools/compile_rcas.ps1` -> `src/features/gpu_dlss_rcas_cs.h`)**:
  - `[numthreads(16, 16, 1)]` 5-tap cross with luma noise attenuation (`nz`), HDR-safe upper bound `peakMax = max(mx4C, 1.0f)`, `isfinite`/non-negative guards, and optional motion-adaptive boost (`pInMotionVectors * InMVScale`).
  - Compiles both the motion-adaptive shader (`cs`) and a lighter 1-SRV `csNoMotion` (`RCAS_NO_MOTION`) variant selected automatically when `Motion Clarity == 0%`.
- **State Hygiene & Caching (`src/features/gpu_dlss_rcas.h`)**: Copies `pInOutput` into `scratchTex`, caches persistent `cachedOutUav`, `cachedMvSrv`, and dirty-checked `lastCb` state (zero per-frame view creation or CB maps in steady state; released cleanly via the `Dlss.ReleaseFeature` cleanup hook), cleanly restores prior `CS`, `SRV[0..1]`, `UAV[0]`, and `CB[0]` bindings, and releases resources lazily when disabled.

---

## 6. Display & Input Latency

### 6.1 `dxgi_max_latency` (and Bench `dxgi_flip`)
- **Stock Inefficiency**:
  D3D11 defaults to a 3-frame `MaximumFrameLatency`, allowing 2.3-2.9 frames to queue up in GPU-bound scenes and adding avoidable input-to-display lag.
- **Optimization (`src/features/dxgi.h`)**:
  Sets `IDXGIDevice1::SetMaximumFrameLatency(2)` once inside the `D3D11CreateDevice` IAT hook right after device creation.

```cpp
// src/features/dxgi.h - Retail (dxgi_flip=0) leaves all swap chain vtable slots untouched (0 vtable hooks)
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

## 7. 5-Tab Direct2D System Tray UI & Storage Layout

The optional tray UI (`ui_tray=1`, `src/ui/ui_*.h`) renders on a low-priority thread via CPU-backed Direct2D/DirectWrite `ID2D1DCRenderTarget` + GDI `BitBlt` (zero DXGI swap chains or `Present` hooks, so overlays such as RTSS never attach).

- **Fixed `680 x 628 DIP` 5-Tab Window (`ui_state.h`, `ui_render.h`)**:
  - `General (TAB_BASIC)`: Clean 3-card layout with the `Performance Optimization` master toggle card, 5 clickable `Categories` rows (batch-toggling live and next-launch features) plus the `DLSS Enhancement` summary/toggle row, and the `Input Latency` card (the redundant bottom system strip was removed). The `dxgi_status()` pill shows plain states (`Active`/`Pending`/`Game Default`/`Restart needed`).
  - `Details (TAB_DETAIL)`: 2 columns, 5 clickable group headers, and 25 individual tiles (`Scene Rendering` 8, `Graphics Card` 4, `Memory & Multitasking` 3, `Character Animation` 4, `Terrain & Collision` 6) with plain-language titles and tooltips.
  - `Extra Boost (TAB_BOOST)`: 5-card compact layout (`g_boostCard[0..4]`) fitting inside `680 x 628 DIP` even when the mismatch banner is active: an overview card (showing the `Full Quality Active` accent pill only when `anyBoostOn && bMask != 0`, with no misleading off badge) plus 4 independent opt-in toggle cards (`Smart Local Light Shadows` with `2`/`3`/`4`-frame selector, `Distant Sun Shadow Pacing`, `Refraction Copy Coalescing`, `Distant Crowd Animation Pacing`). All 4 are isolated from the lossless master toggle, batch toggles, and global hotkey; two-step `Reset Defaults` resets all 4 to `0` (interval `2`).
  - `DLSS (TAB_DLSS)`: `DLSS Version` (`NVIDIA Driver`/`Game Built-in`/`Custom File` + Browse), `Dynamic Resolution` (`Fixed Scale (Rec.)`/`Game Setting`), 8 upscaling modes, `Render Scale` (`33-100%`, default `75%`), `Quality Preset` (`Auto`/`C`/`E`/`J`/`K`/`L`/`M`), `Screen Sharpening (Excludes UI)` (`Strength` / `Motion Clarity` shown as integer `%`), and live status (`OptiScaler Detected`, `Restart Needed`, active resolution).
  - `Info (TAB_INFO)`: Version/language (`Auto`/`Korean`/`English`), Open Logs, Copy Diagnostics, two-step Reset Defaults, and legal notice. Internal engineering telemetry (`SOURCE_HASH`, `AOB 27/27`, raw DXGI queue counters `before`/`applied`/`flip`/`wantLat`, perceptual state/counters, detected OptiScaler filenames, and overwriter module names) is reserved for `Copy Diagnostics` (`format_diag()`) and log files rather than cluttering the UI.
- **Activity Dots (`feat_seen` / `feat_activity`)**: Cache-line-isolated byte flags set via read-then-write (`if (!seen) seen = 1`) with zero atomics/locks, polled every second by the UI thread.
- **Native Click-Through Toasts & Global Hotkey**: Direct2D `UpdateLayeredWindow` popups (`WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED`) surface launch status and global hotkey toggles (`ui_hotkey=ctrl+shift+f12` default; `none` disables; `ui_toast=0` disables all toasts) without stealing focus.
- **Test Isolation**: In `ui_selftest` (`g_test == true`), `WM_MOUSEMOVE` accepts only synthetic `kTestMouseTag` messages and `WM_KEYDOWN` ignores physical `VK_SHIFT`/`VK_CONTROL` states so desktop input cannot flake tests. `dlss_selftest.exe --no-game` verifies PE64 parsing (`kernel32.dll`), preset clamping, synthetic `hk_DlssUpdate` + `RenderManager` resize, OptiScaler detection, and WARP D3D11 RCAS on headless CI runners.
- **Unified Storage (`%LOCALAPPDATA%\Swiftcast`)**: Stores `swiftcast.ini` (**UTF-16LE BOM** for lossless Unicode paths, `cfg_ver=3`), `swiftcast_logs`, and `dlss_cache` under `%LOCALAPPDATA%\Swiftcast` so only `version.dll` resides in the `game` folder (`SWIFTCAST_INI` overrides for benchmarking; automatic one-time migration from legacy `<dllDir>\swiftcast.ini`). When upgrading a full `v1.1.0` INI (all 20 CPU keys present, `cfg_ver < 2`), the 4 GPU features and `bone_spinlock` default ON; when upgrading a full `v1.2.0` INI (all 24 keys present, `cfg_ver == 2`), `bone_spinlock` defaults ON while explicit user choices stay intact. Partial profiling INIs keep all omitted keys OFF (`0`), and perceptual opt-in keys always default `0`.

---

## 8. Empirical Benchmark & Profiling Summary

### 8.1 EVERCOLD BENCH Pure Optimization 3-Way Comparison (`2560x1440`, `dlss_override=0`, `nvngx_dlss.dll 3.5.10.0`, `dxgi_flip=0`, `dxgi_max_latency=0`)
Reported with official `ls.dat` scores alongside PresentMon `15-395s` gameplay-only windows (stripping the 2,000+ FPS blank loading burst at `5-10s`; `AvgGpuClock 2873-2875 MHz`).

| Metric | Vanilla (Stock) | GPU-Only (4 GPU ON) | CPU+GPU Full (20 CPU + 4 GPU ON) |
| :--- | ---: | ---: | ---: |
| **Official Score (`ls.dat`)** | **30,043** | **30,577** (`+534` / `+1.78%`) | **32,618** (`+2,575` / **`+8.57%`**) |
| **Official Avg / Min FPS (`ls.dat`)** | 163.89 / 81 | 166.66 (`+1.69%`) / 81 | **176.32 (`+7.58%`) / 87 (`+7.4%`)** |
| **Gameplay Avg FPS (`15-395s`)** | 178.05 (`5.616 ms`) | 180.15 (`5.551 ms`, `+1.18%`) | **191.32 (`5.227 ms`, `+7.45%`)** |
| **Gameplay 1% Low (`P99`)** | 92.1 FPS (`10.85 ms`) | 93.2 FPS (`10.73 ms`) | **103.2 FPS (`9.69 ms`, `+12.1%`)** |
| **Gameplay Avg CPUBusy / GPUBusy** | 4.69 / 5.24 ms | 4.68 / **5.17 ms (`-1.3%`)** | **4.00 ms (`-14.7%`) / 5.09 ms (`-2.9%`)** |
| **Avg GPU Util / Peak VRAM** | 89.5% / 5,198 MiB | 89.3% / **5,112 MiB (`-86 MiB`)** | **93.7% (`+4.2%p`) / 5,070 MiB (`-128 MiB`)** |
| **Bottleneck (`GPU-BOUND` / `CPU+MIXED`)** | 235 s / 165 s | 230 s / 165 s | **335 s (`+100 s`) / 60 s (`-63.6%`)** |

- **GPU-Only Counters**: `gpu_copy_elided=100,199 / 531,894 (18.8%)`, `gpu_shadow_hits=3,094 (allocs=2, skipped_tiny=2,404,274)`, `gpu_query_deferred=40,246 (flushes=0)`, `gpu_batch_uav_saved=1,025,810 / 3,259,670 (31.5%)`.
- **Bottleneck Shift**: In `CPU+GPU Full`, `CPU/SUBMIT-BOUND + MIXED` time dropped from `165 s -> 60 s (-63.6%)`, flipping late combat windows (`355-375s`) to 100% GPU-BOUND (`149.7-159.7 -> 216.5-249.5 FPS`). `DisplayLatency` rose slightly (`22.48 -> 25.44 ms`) strictly because `dxgi_max_latency=0` was disabled for pure comparison; the default `2` brings latency back down.

### 8.2 Retail 1440p Indoor GPU-100% Native NGX DLSS Comparison (`OTA 310.9.16.0`, 20s stationary)

| Configuration | Eval Input -> Output | Avg FPS | Avg Frametime | 1% Low | Power |
| :--- | :--- | ---: | ---: | ---: | ---: |
| `DLAA + Preset E (CNN)` | `2560x1440 -> 2560x1440` | 106.38 | 9.40 ms | 100.5 FPS | 167.7 W |
| `DLAA + Preset K (Transformer)` | `2560x1440 -> 2560x1440` | **106.59** | **9.382 ms** | 101.9 FPS | 179.2 W |
| `DLAA + Preset M (Transformer 310.5+)` | `2560x1440 -> 2560x1440` | 85.08 | 11.75 ms (`+2.17 ms`) | 81.2 FPS | 201.6 W |
| `DLAA + Preset K + RCAS 20%` | `2560x1440 -> 2560x1440` | 105.51 | 9.478 ms (**RCAS `+0.096 ms`**) | 100.3 FPS | 181.3 W (`+2.1 W`) |
| `Quality + Preset K` | `1706x960 -> 2560x1440` | **143.16 (`+34.3%`)** | **6.985 ms (`-2.397 ms`)** | **132.7 FPS (`+30.2%`)** | 171.7 W (`-7.5 W`) |

### 8.3 Retail 1440p DLAA Live Benchmark: Crowd CPU Bottleneck vs Indoor Lighting GPU Bottleneck
Captured on RTX 5070 (`2560x1440` DLAA, 25s PresentMon windows + Tier-3 `gpu_probe` baselines).

**Indoor Housing (100% GPU-bound, 14 active `VIEW_28` lights, `VIEW_28` Tier-3 `gpu_probe` share = `1.976 ms/f`)**

| Configuration | Avg FPS (`ms`) | 1% Low | 0.1% Low | Max Spike | Display / GPU Latency |
| :--- | ---: | ---: | ---: | ---: | ---: |
| Vanilla (`DLSS 3.5.10`, Lat 3) | `104.50` (`9.569 ms`) | `97.5 FPS` | `85.1 FPS` | `22.22 ms` | `46.46 / 28.67 ms` |
| Lossless `25/25` (`DLSS 310.9.16` K + RCAS 20%, Lat 2) | `101.29` (`9.873 ms`) | `93.2 FPS` | `91.0 FPS` | `11.20 ms` (`-49.6%`) | `37.89 / 19.75 ms` |
| Lossless `25/25` + **`VIEW_28` Only** (live toggle, `GTAO: High` kept) | **`87 -> 112 FPS` (`+28.7%`, `-2.56 ms/f`)** | `-` | `-` | `-` | `-` |
| *(Historical `v1.3.0`: `VIEW_28` + Standard GTAO, 25s PresentMon)* | *`138.59` (`7.216 ms`, `+36.8%` vs Lossless / `+32.6%` vs Vanilla)* | *`133.4 FPS` (`+43.1%`)* | *`121.6 FPS`* | *`8.74 ms` (`-60.7%`)* | *`29.94 (-35.6%) / 14.43 ms (-49.7%)`* |

In the historical `v1.3.0` run, the `-2.657 ms/f` gain matched the Tier-3 `gpu_probe` `VIEW_28 + GTAO` sum (`2.602 ms`) within `0.05 ms`, and `/gpose` automatically triggered full-quality bypass (`745` protected frames verified live). With the GTAO preset-lowering option removed in `v1.3.1`, `VIEW_28` alone retains the bulk of the indoor gain (`87 -> 112 FPS`, `+28.7%`) while leaving all in-game quality presets untouched.

**Limsa Lominsa Aetheryte Plaza (Daytime Crowd CPU-bound, `VIEW_28` = `0.015 ms`)**

| Configuration | Avg FPS (`ms`) | 1% Low | 0.1% Low | CPU / GPU Busy | Display Latency |
| :--- | ---: | ---: | ---: | ---: | ---: |
| Vanilla | `90.81` (`11.012 ms`) | `67.7 FPS` | `44.3 FPS` | `10.93 / 6.43 ms` | `19.82 ms` |
| Lossless `25/25` (Extra Boost OFF) | **`155.02` (`6.451 ms`, `+70.7%`)** | **`116.6 FPS` (`+72.2%`)** | **`65.6 FPS` (`+48.1%`)** | **`6.39 (-41.5%) / 6.03 ms`** | **`12.45 ms` (`-37.2%`)** |

- **Why `Extra Boost` Is Opt-In**: In sunlit outdoor city crowds (`CPUBusy > GPUBusy`, `VIEW_28` = `0.015 ms`), frame rate is governed by CPU submission rather than local-light shadow GPU work, so the lossless CPU/GPU optimizations provide the entire `+70.7%` jump. In GPU-saturated indoor/lighting scenes, `VIEW_28` alone unlocks `+28.7%` extra FPS while cutscenes and `/gpose` automatically revert to `1/1` stock quality.
- **Live Session Telemetry (`27/27` AOB target set in `v1.3.1`, `0` fallbacks in `v1.3.0` baseline)**: `gpu_shadow_cache` recorded `51,976` hits / `18,702` SRV swaps / **`restores=0`**, `staging_pool` achieved **`99.75%` hit rate** (`8,371,987` hits, `20,638` misses, `0` overflows), and `posttick` completed `222` audits with `0` failures.

---

## Disclaimer

Swiftcast is an unofficial, fan-made tool and is not affiliated with, endorsed, sponsored, or approved by SQUARE ENIX CO., LTD. or any of its affiliates.

FINAL FANTASY is a registered trademark of Square Enix Holdings Co., Ltd.<br>
FINAL FANTASY XIV © SQUARE ENIX CO., LTD. All Rights Reserved.<br>
All other trademarks are the property of their respective owners.
