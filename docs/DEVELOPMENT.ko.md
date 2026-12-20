[English](DEVELOPMENT.md) | **한국어**

# Swiftcast 기술 상세 문서

이 문서는 Swiftcast에 포함된 21개 최적화(CPU 커널/스케줄링 20종 + DXGI 지연 제한 1종)가 **원본 게임 코드에서 어떤 비효율을 갖고 있었는지, 이를 실제 코드/SIMD/스케줄링 수준에서 어떻게 재구현했는지, 그리고 원본과 동일한 동작을 어떻게 검증하고 보장하는지**를 구체적인 코드 및 의사코드와 함께 정리한 레퍼런스입니다.

## 목차
- [공통 설계 원칙](#공통-설계-원칙)
- [1. 충돌 및 지형 판정 (6종)](#1-충돌-및-지형-판정-6종)
  - [1.1 sst_prefilter](#11-sst_prefilter-intersectsweptspheretriangle)
  - [1.2 icm_batch](#12-icm_batch-rayintersectfunctorintersectcheckmaterial)
  - [1.3 pcb_wrapper](#13-pcb_wrapper-meshpcbintersectwrapper)
  - [1.4 pcb_decode](#14-pcb_decode-meshpcbintersectimpl-리프-정점-디코드)
  - [1.5 raysphere_nosqrt](#15-raysphere_nosqrt-collidermeshraycast--intersectraysphere)
  - [1.6 raytri_batch](#16-raytri_batch-광선-vs-리프-삼각형-루프-2종)
- [2. 캐릭터 및 애니메이션 (4종)](#2-캐릭터-및-애니메이션-4종)
  - [2.1 q40](#21-q40-unpackquaternion40)
  - [2.2 q32_batch](#22-q32_batch-unpackquaternion32-b-spline-호출부)
  - [2.3 pose_avx2](#23-pose_avx2-hkapose-복사--calculatebonemodelspace)
  - [2.4 skinning_avx2](#24-skinning_avx2-get4x4columnmajor--스키닝-루프)
- [3. 렌더링, 컬링 및 메모리/스레드 (10종)](#3-렌더링-컬링-및-메모리-스레드-10종)
  - [3.1 posttick_prefetch](#31-posttick_prefetch-devicedx11posttick-notifier-순회)
  - [3.2 posttick_skip_idle](#32-posttick_skip_idle-notifierlink--unlink-활성-목록)
  - [3.3 occl](#33-occl-cullingmanagersoftwareocclusioninner)
  - [3.4 occl_snapshot](#34-occl_snapshot-prepareocclusion)
  - [3.5 frustum_avx2](#35-frustum_avx2-cullingfrustum-4종)
  - [3.6 cull_opt](#36-cull_opt-cullingmanager-trimclear--bucketscan)
  - [3.7 cmd_sort](#37-cmd_sort-contextgathercommands-16바이트-명령-정렬)
  - [3.8 alloc_lock](#38-alloc_lock-allocatorpool--allocatorheap-5종)
  - [3.9 worker_chain_wake](#39-worker_chain_wake-jobpoolwakeallthreads--innerthreadrun)
  - [3.10 staging_pool](#310-staging_pool-dynbufvbib-map--upload-6종)
- [4. 디스플레이 및 입력 반응 지연 (1종)](#4-디스플레이-및-입력-반응-지연-1종)
  - [4.1 dxgi_max_latency](#41-dxgi_max_latency-및-벤치용-dxgi_flip)
- [5. 시스템 트레이 UI 및 진단](#5-시스템-트레이-ui-및-진단)

---

## 공통 설계 원칙

### 1. 부동소수점 bit-exact 동등성 (`-ffp-contract=off` & `%{vex3%}`)
게임의 부동소수점 입력에는 `NaN`, `-0.0f`, 비정규수(denormal)가 섞여 들어올 수 있습니다. x86 SSE/AVX 명령은 두 피연산자가 모두 `NaN`일 때 **첫 번째 소스 피연산자**의 `NaN` 페이로드와 부호를 quiet 처리해 반환하므로, 컴파일러가 `a + b`를 `b + a`로 바꾸거나 LLVM 어셈블러가 `ymm8..15` 레지스터에서 2바이트 VEX2 인코딩을 쓰려고 피연산자를 교환하면 비트 불일치가 발생합니다. 이를 차단하기 위해 FMA 융합을 끄고(`/clang:-ffp-contract=off`), 부동소수점 입력에서 직접 출력이 나오는 커널은 `src/kernels.h`의 인라인 어셈블리로 피연산자 순서를 고정합니다.

```cpp
// src/kernels.h — 첫 번째 피연산자(a)의 NaN 우선순위를 강제 유지
static inline __m128 add_o(__m128 a, __m128 b) { __asm__("addps %1, %0" : "+x"(a) : "x"(b)); return a; }
static inline __m128 mul_o(__m128 a, __m128 b) { __asm__("mulps %1, %0" : "+x"(a) : "x"(b)); return a; }

// %{vex3%}: LLVM 어셈블러가 2바이트 VEX2 인코딩을 얻으려고 소스를 뒤집는 최적화를 금지
KERN_TARGET("avx") static inline __m256 add_o256(__m256 a, __m256 b) {
    __m256 r; __asm__("%{vex3%} vaddps %2, %1, %0" : "=x"(r) : "x"(a), "x"(b)); return r;
}
```

### 2. 무재시작 런타임 ON/OFF와 패치 무결성
게임 코드 바이트는 시작 시 1회만 최소 길이로 덮어쓰며, 실제 분기 목적지는 8바이트 정렬 포인터 슬롯 하나를 원자적으로 교체해 스위치합니다(`src/core/hook_engine.h`).

```text
[원본 함수 진입부] ── jmp rel32 ──▶ [Near Relay: jmp qword ptr [rip+0]]
                                            │
                       ┌── ON  ─────────────┴───────────── OFF ──┐
                       ▼                                         ▼
               [최적화 커널 hk_*]                      [트램폴린 / 재배치 원본 스텁 o_*]
                                                         (원본 stolen bytes + 본문 복귀)
```

상태 창이나 진단 시 `feat_intact()`가 패치한 바이트 시퀀스를 다시 읽어 타 모드가 덮어썼는지(`OVERWRITTEN`) 검사하며, 추적 가능한 경우 `feat_overwriter()`로 덮어쓴 모듈명을 식별하고 위험한 토글을 잠급니다.

### 3. 프록시 DLL 구성 (`version.dll` vs `dinput8.dll`)
- **리테일 클라이언트**: `ffxiv_dx11.exe`가 `version.dll`과 `dinput8.dll`을 모두 정적 임포트합니다. 릴리즈 배포(`.\scripts\build.ps1 -ReleaseOnly`)는 다른 모드와 파일명이 겹치지 않는 `version.dll`만 빌드합니다.
- **EVERCOLD BENCH**: 벤치마크 실행 파일은 `dinput8.dll`만 임포트하고 `version.dll`을 임포트하지 않으므로, 일반/개발 빌드(`.\scripts\build.ps1`)에서는 `dinput8.dll`과 `version.dll`을 모두 생성합니다.

---

## 1. 충돌 및 지형 판정 (6종)

### 1.1 `sst_prefilter` (`IntersectSweptSphereTriangle`)
- **원본 동작 (Before)** 및 **병목 원인**:
  구체-삼각형 스윕 판정 호출의 약 90%가 함수 초반 X/Z 축 AABB 슬랩 검사에서 교차 없음(`return 0`)으로 즉시 탈락합니다. 그럼에도 매 호출마다 레지스터 저장, 스택 프레임 초기화, 에필로그 비용을 지불합니다. (초기에 시험한 독립 3D 프리필터 `v1`은 연산량이 원본 조기 탈락보다 무거워 인게임 회귀가 발생해 폐기하고, 원본 X/Z 검사를 그대로 복제한 `v2`를 채택했습니다.)

```cpp
// Before (원본 함수 초반 X/Z 슬랩 검사 흐름 요약)
prologue_save_regs_and_stack();
for (axis in {X, Z}) {
    [lo, hi] = [min(v0,v1,v2) - r - c, max(v0,v1,v2) - r - c]; // lo/hi ±r
    if (d[axis]^2 < eps) { if (0 < lo || 0 > hi) return 0; }    // comiss + jbe
    else { t1 = lo/d; t2 = hi/d; update [tmin, tmax]; }         // X/Z 겹침 검사
}
if (tmin > tmax) return 0; // ← ~90%가 여기서 출력(*outNormal, *outT) 쓰기 전에 탈락
```

- **개선 구현 (`src/kernels.h`, `kern::sst_xz_reject`, SSE4.1)**:
  X/Z 축을 레인 0과 1(레인 2와 3은 `1.0f` 불활성)에 배치해 분기 없이 마스크로만 조기 탈락을 판정합니다.

```cpp
// After (kern::sst_xz_reject 핵심부)
const __m128 mn = _mm_min_ps(C, _mm_min_ps(B, A)); // minps(b,a)로 comiss+jbe NaN/±0 동작 일치
const __m128 mx = _mm_max_ps(C, _mm_max_ps(B, A));
const __m128 lo = _mm_sub_ps(_mm_sub_ps(mn, R), S);
const __m128 hi = _mm_sub_ps(_mm_add_ps(mx, R), S);
const __m128 par = _mm_cmplt_ps(_mm_mul_ps(D, D), k.eps); // eps = 0x358637BE (~1e-6)
const __m128 inv = _mm_div_ps(k.one, _mm_blendv_ps(D, k.one, par)); // 평행 레인 제수=1 (0-나눗셈 예외 차단)
// ... tn/tf swap & _mm_blendv_ps로 [tmin, tmax] 구간 교차 검사 ...
return ((_mm_movemask_ps(rejX) & 1) | (_mm_movemask_ps(rejZ) & 2)) != 0;
```

- **정확성 및 안전장치**: 탈락하는 모든 케이스는 원본이 `*outNormal`/`*outT`를 쓰기 전에 반환하는 경로이므로 부수효과까지 100% 동일하며, 통과한 ~10%만 트램폴린(`o_SST`)을 통해 원본 본문을 실행합니다.

---

### 1.2 `icm_batch` (`RayIntersectFunctor.IntersectCheckMaterial`)
- **원본 동작 (Before)** 및 **병목 원인**:
  전체 `IntersectSweptSphereTriangle` 호출의 99.7%를 발생시키는 외부 루프입니다. 12바이트 삼각형(`Tri12`: `u8 i0,i1,i2`, `u64 mat @+4`)을 1개씩 순회하며 재질 필터 통과 시마다 SST를 개별 호출해 호출 오버헤드와 광선 상수 재계산이 누적됩니다.

```cpp
// Before (원본 ICM 루프 요약)
for (uint32_t i = 0; i < count; ++i) {
    uint64_t x = mask & tris[i].mat;
    if (val ? (x == val) : (x != 0)) {
        if (SST(s, d, v0, v1, v2, n, &t))
            f->vtbl[1](f, v0, v1, v2, d, i, n, t, a7, &result);
    }
}
```

- **개선 구현 (`src/icm_batch.h`, `kern::icm_batched`, SSE4.1)**:
  루프 시작 시 광선과 구체 상수를 1회만 준비(`xz_batch_setup`)하고, 재질 필터를 통과한 삼각형 4개를 모아 `xz_reject4`로 X/Z 조기 탈락을 4개 동시 판정합니다.

```cpp
// After (kern::icm_batched)
xz_batch_setup(k, s, d, xb); // parX/Z, invX/Z, R, SX, SZ 1회 계산
icm_batches(tris, count, mask, val, vref, xb, [&](auto P, const uint32_t* idx, int m, int rej) {
    const int live = ~rej & ((1 << m) - 1);
    for (int j = 0; j < m; ++j)
        if ((live >> j) & 1)
            if (sst(s, d, P[j][0], P[j][1], P[j][2], n, &t)) // o_SST 직행 (X/Z 중복 검사 생략)
                cb(f, P[j][0], P[j][1], P[j][2], d, idx[j], n, t, a7, &result);
});
```

- **정확성 및 안전장치**: 4종 콜백 모두 `s`, `d`, 정점, 삼각형, 재질 마스크, `*vref`를 수정하지 않으며, X/Z 탈락 삼각형은 `n`/`t`를 쓰지 않으므로 4개 선판정 뒤 순서대로 콜백을 실행해도 관측 결과가 동일합니다.

---

### 1.3 `pcb_wrapper` (`MeshPCB.IntersectWrapper`)
- **원본 동작 (Before)** 및 **병목 원인**:
  매 지형 충돌 질의마다 256×12 B = **3,072 B(3 KB)** 스택 버퍼를 12바이트 스칼라 스토어 루프로 0-초기화한 뒤 `IntersectImpl`에 전달합니다. 프로파일상 이 래퍼 함수 자체 시간의 91~93%가 단순 0-초기화에 쓰였습니다.

```cpp
// Before vs After (src/kernels.h)
// Before: for (int i = 0; i < 256; ++i) store12_zero(buf + i * 12);
// After (kern::pcb_zero3k_sse):
const __m128 z = _mm_setzero_ps();
float* f = (float*)p; // 16B aligned, kPcbBufBytes = 3072
for (int i = 0; i < 768; i += 16) {
    _mm_store_ps(f + i, z);      _mm_store_ps(f + i + 4, z);
    _mm_store_ps(f + i + 8, z);  _mm_store_ps(f + i + 12, z);
}
```

- **정확성 및 안전장치**: 리프 경로가 실제로 `[0, numRaw + numCompressed)`를 전부 채우지만 손상 데이터 방어 차원에서 기본 SSE 0-초기화를 유지하며(`pcb_skip_zero=1` 옵션으로 생략 가능), `IntersectImpl`로 `rcx/rdx/r8/r9`와 `rax`를 손대지 않고 전달합니다.

---

### 1.4 `pcb_decode` (`MeshPCB.IntersectImpl` 리프 정점 디코드)
- **원본 동작 (Before)** 및 **병목 원인**:
  리프 노드(`+0x10 min[3]`, `+0x1C max[3]`, `+0x28 u16 numComp`, `+0x2C u16 numRaw`, `+0x30 raw[numRaw] + u16[3] comp[numComp]`)를 읽을 때 `memcpy`로 비압축 정점을 복사한 뒤 압축 정점을 **1정점씩** 스칼라 루프(`cvtdq2ps -> mulss -> addss`)로 역양자화했습니다.

```cpp
// After (src/kernels.h, kern::pcb_decode_leaf) — 4정점 = 12 float(3 x 4레인) 일괄 복원
const __m128 M = load3f((const float*)(node + 0x10));
const __m128 S = _mm_div_ps(_mm_sub_ps(load3f((const float*)(node + 0x1C)), M), _mm_set1_ps(k65535));
// S0=(sx,sy,sz,sx), S1=(sy,sz,sx,sy), S2=(sz,sx,sy,sz), M0/M1/M2 동일 회전
for (; i + 4 <= ncomp; i += 4) {
    const __m128i a = _mm_loadu_si128((const __m128i*)(src + 3 * i));    // 8 x u16
    const __m128i b = _mm_loadl_epi64((const __m128i*)(src + 3 * i + 8)); // 4 x u16
    // ... cvtepu16_epi32 -> cvtepi32_ps -> add_o(_mm_mul_ps(v, S_k), M_k) (product 먼저!)
}
```

- **런타임 ON/OFF 동기화 설계 (`src/features/pcb_decode.h`)**:
  `memcpy` 호출부와 직후 스칼라 루프 입구 두 지점이 짝을 이뤄 동작하므로, 전환 도중 한쪽만 바뀌는 레이스를 막기 위해 `TlsAlloc()`(`< 64`) TEB 슬롯 `gs:[0x1480 + 8 * slot]`을 표식으로 사용합니다.

```asm
; memcpy 후크(pcb_memcpy_decode)가 SSE 디코드 완료 시 gs:[slot] = dst 기록
; 루프 입구 스텁(48B stub):
mov rax, qword ptr gs:[slot]        ; 표식 읽기
mov qword ptr gs:[slot], 0          ; 즉시 소비(0으로 초기화)
cmp rax, rbx                        ; 이번 호출의 rbx 버퍼를 방금 디코드했는가?
jne fallback_original_loop          ; 아니면 원본 스칼라 루프 실행
xor ebx, ebx
jmp original_loop_exit              ; 맞으면 원본 스칼라 루프 건너뜀
```

- **정확성 및 안전장치**: `numRaw + numCompressed > 256`이면 3 KB 버퍼 한계 방어로 자동 원본 폴백하며, `add_o`로 `min`/`max`의 서로 다른 NaN 페이로드 우선순위까지 일치시켰습니다.

---

### 1.5 `raysphere_nosqrt` (`ColliderMesh.Raycast` -> `IntersectRaySphere`)
- **원본 동작 (Before)** 및 **병목 원인**:
  `ColliderMesh.Raycast` 호출부는 `IntersectRaySphere`의 `*outT`(`[rbp-0x70]`)를 전혀 읽지 않고 교차 여부 `al`만 검사하지만, 원본 함수는 히트 시 `sqrtf(disc)`로 거리까지 계산하고 `xmm6/7` 스택 스필과 분기를 매번 수행했습니다.

```cpp
// Before (IntersectRaySphere 본문 요약)
b = (my*d.y + mx*d.x) + mz*d.z;
c = ((my*my + mx*mx) + mz*mz) - r*r;
if (c > 0.0f && b > 0.0f) return 0;      // 분기 1
disc = b*b - c;
if (0.0f > disc) return 0;               // 분기 2
*outT = max(-b - sqrtf(disc), 0);        // 호출부 미사용 + 고비용 sqrtf
return 1;
```

- **개선 구현 (`src/kernels_ext.h`, `kern::kRaySphereCode`, 144 B 리프 스텁)**:
  호출 지점의 `call rel32`를 스택 프레임, 스필, `sqrtf`, 분기 없는 144 B 실행 스텁에 직결했습니다(`rax`, `xmm0..5`만 사용).

```asm
; After (kRaySphereCode 말미: NaN일 때 comiss/jbe 동작을 ordered cmpltss로 정확히 재현)
cmpltss xmm2, xmm4    ; 0 < c   (NaN -> 0)
cmpltss xmm3, xmm5    ; 0 < b   (NaN -> 0)
andps   xmm2, xmm3    ; (0 < c) & (0 < b)
cmpltss xmm1, xmm0    ; disc < 0 (NaN -> 0)
orps    xmm1, xmm2    ; miss mask (-1 or 0)
movd    eax, xmm1
inc     eax           ; miss -> 0, hit -> 1
ret
```

- **정확성 및 안전장치**: 스텁과 별개로 C 참조 구현 `raysphere_hit_br`을 보유해 `VERIFY_EQUIVALENCE` 및 `final_selftest`에서 NaN과 경계 케이스 동치를 검증합니다.

---

### 1.6 `raytri_batch` (광선 vs 리프 삼각형 루프 2종)
- **원본 동작 (Before)** 및 **병목 원인**:
  재질 필터 유/무만 다른 두 리프 루프가 삼각형 1개씩 `IntersectRayTriangleWithNormal`(Möller–Trumbore)을 개별 호출해 대부분 탈락하는 삼각형에도 호출 오버헤드가 누적되었습니다.
- **개선 구현 (`src/kernels_o4.h`, `kern::raytri_loop`, AVX2/SSE)**:
  재질 필터를 통과한 삼각형을 최대 8개 모아 5~8개는 `rt_live8`(AVX2), 1~4개는 `rt_live4`(SSE, 소배치 오버헤드 방지)로 원본과 동일한 결합 순서의 교차 판정(`RT_LIVE`)을 일괄 평가합니다.

```cpp
// After (kern::raytri_loop 핵심 흐름)
restart:
const Ray8 ray = broadcast_ray(s, d);
while (i < count) {
    unsigned m = gather_up_to_8_filtered_tris(...);
    unsigned live = (m > 4 ? rt_live8(ray, *vref, tr) : rt_live4(ray, *vref, tr)) & ((1u << m) - 1);
    while (live) {
        unsigned long j; _BitScanForward(&j, live); live &= live - 1;
        if (tri(s, d, v0, v1, v2, n, &t)) {          // 생존자만 원본 호출
            (*(PFN_RayTriCb**)f)[1](f, v0, v1, v2, d, idx[j], n, t, a7, &result);
            i = idx[j] + 1;
            goto restart;                            // 콜백이 s/d/*vref를 변경할 수 있으므로 재시작
        }
    }
}
```

- **정확성 및 안전장치**: packed `float3` 정점 배열 끝의 메모리 오버리드를 막기 위해 `_mm_maskload_ps` / `load_sd + load_ss`만 사용하며, 콜백 실행 직후 `goto restart`로 재진입과 상태 변경까지 원본과 완전 동치입니다.

---

## 2. 캐릭터 및 애니메이션 (4종)

### 2.1 `q40` (`unpackQuaternion40`)
- **원본 동작 (Before)** 및 **병목 원인**:
  40비트(5바이트) 압축 쿼터니언을 풀 때 8바이트를 읽은 뒤 `PSHUFB` 테이블 참조를 **16회 스칼라 바이트 루프**로 소프트웨어 에뮬레이션했습니다.
- **개선 구현 (`src/kernels.h`, `kern::q40`, SSSE3)**:
  정확히 5바이트만 읽어 `_mm_shuffle_epi8`(`PSHUFB`) 1명령으로 바이트 배치를 끝내고, 나머지 정수 마스킹(`0xFFF`/`0x7FF`), 역양자화(`-2047.0f`, `*0x39B51B97`), `w = rsqrt(1-s)*(1-s)`, 부호(`b4 & 0x40`) 및 성분 삽입(`b4 & 0x30` 4분기)을 SSE 레지스터 안에서 완료합니다.

```cpp
// After (kern::q40 발췌)
uint32_t lo; memcpy(&lo, p, 4); const uint32_t b4 = p[4]; // 정확히 5B만 로드
const __m128i raw = _mm_set_epi32(0, 0, (int)b4, (int)lo);
const __m128i tbl = _mm_setr_epi8(0, 1, 0, 0, 1, 2, 0, 0, 3, 4, 0, 0, 0, 0, 0, 0);
const __m128i sh  = _mm_shuffle_epi8(raw, tbl);          // 16회 스칼라 루프 → 1명령
```

- **정확성 및 안전장치**: 8바이트 오버리드 제거 + `movaps` 16B 정렬 출력 계약 및 `return sel` 반환값 규약 유지.

---

### 2.2 `q32_batch` (`unpackQuaternion32` B-spline 호출부)
- **원본 동작 (Before)** 및 **병목 원인**:
  B-spline 키 복원(차수 1~3 → 키 2~4개) 호출부가 매 키마다 128비트 SSE 기반 `unpackQuaternion32`를 개별 호출해 호출 오버헤드와 실행 유닛 유휴가 컸습니다.
- **개선 구현 (`src/kernels.h`, `kern::q32_pair` / `q32_batch`, AVX2)**:
  호출부 자체를 후킹해 256비트 AVX2 레지스터의 하위 및 상위 128비트 레인에 쿼터니언 2개씩 배치(`q32_pair(K, a, b)`)하고, 4개 키를 2회 패스로 한 번에 복원합니다. `sqrtps`, `rcpps`, 삼각함수 다항식 계수, `rsqrtps`, 부호 테이블 등 21개 이미지 상수(`Q32K`)는 AOB 해석기가 원본 명령어 오퍼랜드에서 동적으로 추출합니다.
- **정확성 및 안전장치**: $2^{32}$ 전체 32비트 입력 전수 대조에서 기본 MXCSR과 `FTZ|DAZ` 모두 비트 불일치 0건을 확인했습니다.

---

### 2.3 `pose_avx2` (`hkaPose` 복사 + `calculateBoneModelSpace`)
- **원본 동작 (Before)** 및 **병목 원인**:
  1) `setPoseLocalSpace` / `setPoseModelSpace`: 48B×`n`개 본 복사와 `uint32_t` 플래그 채우기를 소형 루프로 반복.
  2) `calculateBoneModelSpace`: 요청한 본의 dirty 조상에 비트 `0x08`을 표시한 뒤, **본 인덱스 `0..boneIdx` 전체를 선형 스캔**하며 dirty 본을 갱신했습니다(정작 필요한 조상은 수 개~십여 개뿐).

```cpp
// Before vs After (calculateBoneModelSpace)
// Before:
mark_dirty_ancestors_bit8(boneIdx);
for (int i = 0; i <= boneIdx; ++i)   // 앞쪽 무관한 본 플래그까지 전부 선형 스캔
    if (flags[i] & 8) update_bone_model_space(i);

// After (src/kernels_ext.h, kern::pose_calc_bone_model_space):
int32_t chain[256]; int depth = 0, cur = boneIdx;
while (flags[cur] & 2u) {            // 필요한 dirty 조상 체인만 수집
    int16_t par = parents[cur];
    if (par == -1) { dirtyRoot = cur; break; }
    if (par < 0 || par >= cur || depth >= 256) return false; // 비정상 트리 시 원본 폴백
    chain[depth++] = cur; cur = par;
}
for (int k = depth - 1; k >= 0; --k) update_one_bone_no_fma(chain[k]);
```

- **정확성 및 안전장치**: 포즈 복사는 `128B`(4×32B AVX2) 언롤링 + 8×`u32` 플래그 스토어를 사용하며 비정렬/메모리 중첩 시 원본 폴백, `calculateBoneModelSpace`는 비-FMA SSE 연산 순서를 보존하고 `depth >= 256` 시 트램폴린 폴백합니다.

---

### 2.4 `skinning_avx2` (`get4x4ColumnMajor` + 스키닝 루프)
- **원본 동작 (Before)** 및 **병목 원인**:
  캐릭터 스키닝 루프가 매 본마다 ① 내부 3단계 호출 + 스택 스필이 있는 `hkQsTransformf::get4x4ColumnMajor`를 호출하고, ② `worldRows × bone × invBind` 곱셈에 지연이 긴 `haddps`를 18회 썼으며, ③ 리테일에서는 출력 3×4 행렬을 스칼라 루프로 4×3 인플레이스 전치했습니다.
- **개선 구현 (`src/kernels_ext.h`, `kern::qs_to_mat4_sse`, `kern::qs_to_mat4_regs`, `kern::skinning_build_loop`)**:
  - 단독 `get4x4ColumnMajor` 호출을 내부 호출/스필 없는 단일 XMM 커널(`qs_to_mat4_sse`, `0.0f * rot` 항 유지로 `-0.0f`/QNaN 비트 일치)로 대체.
  - 스키닝 루프(`skinning_build_loop`)에는 레지스터 상주 헬퍼(`qs_to_mat4_regs`)를 인라인하고, `haddps` 18회를 `_MM_TRANSPOSE4_PS` + 브로드캐스트 `mulps`/`addps`로 교체했으며, 리테일의 4×3 출력(`transpose4x3=1`)도 SIMD 패킹 스토어로 처리합니다.

```cpp
// After — 리테일 4x3 전치 출력 (skinning_build_loop)
__m128 c0 = r0, c1 = r1, c2 = r2, c3 = zero;
_MM_TRANSPOSE4_PS(c0, c1, c2, c3);
const __m128 tA = _mm_shuffle_ps(c0, c1, _MM_SHUFFLE(0, 0, 2, 2));
_mm_storeu_ps(dst + 0, _mm_shuffle_ps(c0, tA, _MM_SHUFFLE(2, 0, 1, 0)));
_mm_storeu_ps(dst + 4, _mm_shuffle_ps(c1, c2, _MM_SHUFFLE(1, 0, 2, 1)));
const __m128 tB = _mm_shuffle_ps(c2, c3, _MM_SHUFFLE(0, 0, 2, 2));
_mm_storeu_ps(dst + 8, _mm_shuffle_ps(tB, c3, _MM_SHUFFLE(2, 1, 2, 0)));
```

---

## 3. 렌더링, 컬링 및 메모리/스레드 (10종)

### 3.1 `posttick_prefetch` (`DeviceDX11.PostTick` Notifier 순회)
- **원본 동작 (Before)** 및 **병목 원인**:
  `DeviceDX11.PostTick`이 전역 GPU 리소스 Notifier 단일 연결 리스트(수천~1만+ 노드)를 포인터 추적으로 순회하며 Loop A/C에서 `vtbl[2]`, Loop B에서 `vtbl[1]`을 호출합니다. 힙 전역에 흩어진 노드 포인터를 따라갈 때마다 L3/DRAM 캐시 미스가 연쇄 발생해 PostTick 시간의 약 93%(메인 스레드 비중 ~5.6%)를 소모했습니다.

```cpp
// Before: 포인터 추적 시마다 다음 노드 캐시 미스
for (Node* n = *head; n; n = n->next) n->vtbl[slot](n);

// After (src/features/posttick.h): 직전 프레임 순서(g_ntMir)로 D칸 앞 노드 2라인 선적재
for (Node* n = *head; n; ++i) {
    if (i + D < mirN) {
        const char* p = (const char*)g_ntMir[i + D];
        _mm_prefetch(p, _MM_HINT_T0);
        if (lines >= 2) _mm_prefetch(p + 64, _MM_HINT_T0);
    }
    curMir[i] = n;
    n->vtbl[slot](n);
    n = n->next; // 원본과 동일하게 호출 뒤 next 재독
}
```

- **정확성 및 안전장치**: 프리페치는 힌트이므로 연산 결과를 바꿀 수 없으며, 순회 순서, 호출 대상, `next` 재독 시점이 원본과 완전히 같습니다.

---

### 3.2 `posttick_skip_idle` (`Notifier.Link` / `Unlink` 활성 목록)
- **원본 동작 (Before)** 및 **병목 원인**:
  위 PostTick 리스트 노드의 대다수가 해당 프레임에 갱신 작업이 없는 유휴 노드이거나 빈 함수(`0xC3` `ret`)인데도 매 프레임 전체를 순회하며 간접 가상 호출을 실행했습니다.
- **개선 구현 (`src/features/posttick.h`, `ActiveList`, `pt_node_need`)**:
  `Notifier.Link`/`Unlink`를 후킹해 오픈 어드레싱 해시 + 밀집 배열(`ActiveList`, O(1) swap-remove)로 Loop A/C용(`g_activeA`)과 Loop B용(`g_activeB`) 활성 노드만 따로 추적해 순회합니다.

```cpp
// src/features/posttick.h — 검증된 5종 리소스 패밀리 플래그 판별 + 보수적 fallback
if (f1 == g_ptFnTexMap) {
    const uint32_t fl = *(const uint32_t*)(node + 60);
    *needB = !ret1 && ((fl & 0x100010u) == 0x100010u);
    *needA = !ret2 && (((fl & 0x100010u) == 0x100010u) || (fl & 0x2000u) != 0);
} else if (f1 == g_ptFnBufMap[0] || f1 == g_ptFnBufMap[1]) {
    const bool a = (*(const uint32_t*)(node + 28) & 0x11u) != 0;
    *needB = !ret1 && a; *needA = !ret2 && a;
} // ... IB(+32), CB(-20), 그 외 미인식 vtable은 보수적으로 !ret1 / !ret2 활성 유지
```

- **정확성 및 안전장치**: 매 600회(`kSkipAuditEvery`) 순회마다 원본 전체 연결 리스트와 대조 감사(audit)를 수행해 단 1건의 불일치라도 발견되면 즉시 무손실 프리페치 순회로 영구 폴백합니다.

---

### 3.3 `occl` (`CullingManager::SoftwareOcclusionInner`)
- **원본 동작 (Before)** 및 **병목 원인**:
  바운딩 박스 8개 꼭짓점을 클립/스크린 공간으로 변환할 때 1코너씩 순차 계산하고, `{1,1,0,0}` 지연 초기화용 thread-safe static 가드까지 매 호출 검사했습니다.
- **개선 구현 (`src/kernels.h`, `kern::occl_avx` / `occl_sse`)**:
  행렬 행(`c0..c3`, `d0..d3`)을 `_mm256_broadcast_ps`로 256비트 상하위 레인에 복제해 8코너를 2개씩 4반복으로 처리하고, `1.0f * c3`/`d3` 루프 불변 곱셈 추출 및 `add_o256`/`mul_o256`(`%{vex3%}`)으로 NaN 우선순위까지 비트 일치시켰습니다.

---

### 3.4 `occl_snapshot` (`PrepareOcclusion`)
- **원본 동작 (Before)** 및 **병목 원인**:
  `PrepareOcclusion`이 오클루전 행렬 9×`float4`(144 B, `mgr+0x25B0..0x263F`)를 쓴 뒤 여러 워커가 읽기만 하지만, `(mgr & 63) ∈ {16, 32, 48}` 정렬일 때 끝부분 `+0x2630`이 워커들이 `lock xadd`로 경합하는 카운터와 같은 64바이트 캐시라인에 겹칩니다. 이 **false sharing** 때문에 런/정렬에 따라 테스트 지연이 최대 5배까지 흔들렸습니다.

```text
Before (mgr 정렬이 16B 오프셋일 때):
[ ... mgr+0x2600..0x263F (행렬/스케일, 워커가 읽기만) | lock xadd 카운터 (타 워커가 쓰기!) ]
  └────────────────────── 동일 64B 캐시라인: 매 xadd마다 무효화(5x 지연 편차) ──────────────┘

After (src/features/occl.h):
PrepareOcclusion 직후 → alignas(64) 더블 버퍼 스냅샷(144 B) 복사 → 워커는 격리된 스냅샷만 읽기
```

---

### 3.5 `frustum_avx2` (`Culling::Frustum` 4종)
- **원본 동작 (Before)** 및 **병목 원인**:
  `FrustumBatch`, `FrustumSphereSingle`, `FrustumAABBSingle`, `FrustumCullChunk`가 8개 절두체 평면을 128비트 SSE로 4평면씩 2회 반복 계산했습니다.
- **개선 구현 (`src/kernels_ext.h`, `kern::frustum_*_avx2`)**:
  8평면을 단일 YMM(`[hi(4..7) | lo(0..3)]`)으로 묶어 1패스에 평가하고, `dist = ((cx*nx + d) + cy*ny) + cz*nz` 연산 순서와 `_CMP_LT_OS` NaN 비교를 보존했습니다. `FrustumCullChunk`는 청크(최대 60오브젝트 × 64프러스텀)에서 Phase 1(구체) 통과 시 로드한 중심 좌표를 Phase 2(AABB)에서 재사용합니다(`frustumCount > 64` 시 원본 폴백).

---

### 3.6 `cull_opt` (`CullingManager` TrimClear + BucketScan)
- **원본 동작 (Before)** 및 **병목 원인**:
  `TrimClear`는 매 프레임 `40,960 × 16 B = 640 KB` 가시성 버퍼 전체를 무조건 `memset`으로 0-초기화했고, `BucketScan`은 1,280개 `uint32_t` 마스크를 32-unrolled 스칼라 비트 테스트로 전부 훑었습니다.

```cpp
// After (src/kernels_ext.h) — 직전 프레임 마스크(prevMask) 합집합으로 빈 256슬롯 묶음 스킵
for (uint32_t i = 0; i < 1280; i += 8) {
    const __m256i vc = _mm256_loadu_si256((const __m256i*)(cur + i));
    const __m256i vp = _mm256_load_si256((const __m256i*)(s.prevMask + i));
    const __m256i vu = _mm256_or_si256(vc, vp);
    _mm256_store_si256((__m256i*)(s.prevMask + i), vc);
    if (_mm256_testz_si256(vu, vu)) continue;         // 256개 슬롯이 모두 비어있으면 스킵
    // 활성 비트만 _tzcnt_u32 + (w &= w - 1) 로 추출해 16B zero-store / 버킷 분류
}
```

- **정확성 및 안전장치**: `mgr` 또는 `vis` 버퍼 포인터 변경 시 640 KB 전체 클리어 + `prevMask` 재동기화로 안전 복구.

---

### 3.7 `cmd_sort` (`Context.GatherCommands` 16바이트 명령 정렬)
- **원본 동작 (Before)** 및 **병목 원인**:
  `sort(Cmd* dst, Cmd* src, int lo, int hi)`가 16바이트 렌더 명령(선두 `u32` 키, 안정 정렬)에 대해 매번 재귀 top-down 병합 정렬(구간 `< 7` 삽입 정렬)을 수행해 재귀와 분기 예측 실패 비용이 컸습니다.
- **개선 구현 (`src/kernels_o4.h`, `kern::cmd_sort`, AVX2)**:
  호출자 `GatherCommands`가 `dst`와 `src`에 동일 입력을 복사해 넘기는 계약을 활용해 4단계 적응형 정렬을 적용했습니다.

```cpp
// After (kern::cmd_sort)
if (n <= 7)               { cmd_insertion(d, s, n); return; } // 1) SSE 소규모 삽입 정렬
if (cmd_sorted(d, n))       return;                           // 2) AVX2 _mm256_max_epu32 8쌍씩 선형 통과
if (n <= 64)                cmd_merge(d, s, n);               // 3) 바텀업 병합 + cmoveq 무분기 선택
else                        cmd_radix(d, s, n);               // 4) 동일 바이트 스킵 + 복사 0 LSD 기수 정렬
```

- **정확성 및 안전장치**: 모든 경로가 키 동일 시 원순서를 보존(안정 정렬)하므로 바이트 단위 동치.

---

### 3.8 `alloc_lock` (`AllocatorPool` 2종 + `AllocatorHeap` 3종)
- **원본 동작 (Before)** 및 **병목 원인**:
  `AllocatorPool`(CS `a1+344`)과 `AllocatorHeap`(CS `a1+96`)이 `CRITICAL_SECTION` 안에서 `memcpy`와 부모 할당자(`parent->Allocate`/`parent->Free`) 호출까지 수행해 스레드 간 락 대기 시간이 길었습니다.

```cpp
// Before vs After (src/alloc_opt.h — pool_realloc / heap_free 예시)
// Before: EnterCS -> [GetSize + parent->Alloc + memcpy + parent->Free] -> LeaveCS
// After (pool_realloc):
EnterCriticalSection(cs); oldSz = vt_getsize(a1, a2); LeaveCriticalSection(cs);
void* nv = vt_alloc(a1, a3, a4);
if (nv && a2) { memcpy(nv, a2, min(a3, oldSz)); vt_free(a1, a2); }

// After (heap_free):
if (*(const uint16_t*)((const uint8_t*)a2 - 16) == 0xFFFFu) { // direct 대용량 블록은 CS 진입 없음
    vt_free(*(void**)(a1 + 8), *(void**)v6); return true;
}
EnterCriticalSection(cs); /* 슬랩 장부/병합/정렬 갱신, 비워진 슬랩은 deferred에 저장 */ LeaveCriticalSection(cs);
if (deferred) vt_free(*(void**)(a1 + 8), deferred);          // 부모 해제도 CS 밖에서 수행
```

- **정확성 및 안전장치**: 블록 헤더(`-64..-16`, `0xFFFF`), 슬랩/청크 리스트, 비트마스크, 통계 카운터를 원본과 100% 동일하게 유지해 ON/OFF 교차 할당과 해제 시에도 손상이 없습니다.

---

### 3.9 `worker_chain_wake` (`JobPool.WakeAllThreads` + `InnerThread.Run`)
- **원본 동작 (Before)** 및 **병목 원인**:
  메인 스레드가 잡을 투입할 때마다 `WakeAllThreads`가 모든 워커 스레드에 일제히 `SetEvent`를 날려 커널 IPI, 컨텍스트 스위치, 링 버퍼 경합(thundering herd)이 발생했습니다(벤치 W1 메인 스레드 ~3.1%).

```cpp
// Before: main -> WakeAllThreads() -> 모든 N개 워커에 SetEvent()
// After (src/features/chain_wake.h):
static void hk_WakeAllThreads(uint8_t* pool) {
    wake_n_threads(pool, 1, true);   // 메인 스레드는 라운드로빈 커서부터 유휴(+0x38==0) 워커 1개만 기상
}
// chain_worker_loop 내부:
const bool moreWork = (*g_ringHead != *g_ringTail); // 또는 (hasMore != 0)
LeaveCriticalSection(g_ringCs);
if (moreWork) wake_n_threads(pool, 2, false);         // 남은 일감이 있으면 워커가 다음 워커를 연쇄 기상
```

- **정확성 및 안전장치**: `+0x38 == 1`인 스레드만 있을 때의 `bumpCand` 백업 기상 처리로 작업 유실이나 영구 대기를 막았습니다.

---

### 3.10 `staging_pool` (`DynBuf`/`VB`/`IB` Map + UploadDraw/UploadSRB 6종)
- **원본 동작 (Before)** 및 **병목 원인**:
  매 프레임 동적/정점/인덱스 버퍼 `Map`마다 그래픽 할당자에서 새 스테이징 블록을 받고, `Upload` 직후 `UpdateSubresource`가 끝나면 곧바로 해제해 할당자 경합이 반복되었습니다.

```cpp
// After (src/features/staging_pool.h & src/staging_pool.h)
// 1) Map 시 제자리 재사용(hybrid_safe_getsize는 CS 없이 헤더에서 용량 판독)
if (cur) {
    const size_t cap = staging::hybrid_safe_getsize(alloc, cur);
    if (cap >= reqSz && cap > 0) return cur;             // 할당/해제 0회로 재사용
    if (!g_stagingPool.try_push(alloc, cur)) vt_free(alloc, cur);
}
// 2) 10개 크기 버킷(64 B..32 KB, alignas(64) SLIST_HEADER)에서 락프리 pop / Alloc
void* p = g_stagingPool.try_pop(reqSz, &allocSz);
if (!p) p = allocopt::vt_alloc(alloc, allocSz, 16);
```

- **정확성 및 안전장치**: `0xFFFF` direct 힙 블록 및 16B 비정렬 포인터는 풀에 넣지 않고 즉시 `vt_free`로 돌려보내며, 통계 카운터는 `thread_local` 4,096건 배치 플러시로 원자 연산 경합을 없앴습니다.

---

## 4. 디스플레이 및 입력 반응 지연 (1종)

### 4.1 `dxgi_max_latency` (및 벤치용 `dxgi_flip`)
- **원본 동작 (Before)** 및 **병목 원인**:
  D3D11 장치는 기본 `MaximumFrameLatency`가 `3`프레임으로 동작해, GPU 부하 구간에서 렌더 큐가 2.3~2.9프레임 쌓이며 입력→화면 표시 지연이 길어집니다.
- **개선 구현 (`src/features/dxgi.h`)**:
  `D3D11CreateDevice` IAT 훅 내부에서 장치 생성 직후 `IDXGIDevice1::SetMaximumFrameLatency`를 권장값 `2`로 1회 설정합니다.

```cpp
// src/features/dxgi.h — 리테일(dxgi_flip=0)에서는 스왑체인 vtable을 전혀 건드리지 않음
static void apply_max_latency(IUnknown* dev, const char* where) {
    if (g_cfg.maxLatency <= 0 || !dev) return;
    IDXGIDevice1* d1 = nullptr;
    if (SUCCEEDED(dev->QueryInterface(__uuidof(IDXGIDevice1), (void**)&d1)) && d1) {
        UINT cur = 0; d1->GetMaximumFrameLatency(&cur);
        d1->SetMaximumFrameLatency((UINT)g_cfg.maxLatency); // 기본 3 -> 권장 2
        d1->Release();
    }
}
```

- **정확성 및 안전장치**: 리테일 기본값(`dxgi_flip=0`)에서는 `CreateDXGIFactory`, `Present`, `ResizeBuffers` 등 스왑체인 vtable 훅을 전혀 설치하지 않아(vtable 훅 `0개`) 외부 오버레이와 충돌하지 않습니다. (벤치마크 창 모드 지연 측정용 `dxgi_flip=1` 설정 시에만 `FLIP_DISCARD` + `ALLOW_TEARING` + RTV 재바인딩 활성화.)

---

## 5. 시스템 트레이 UI 및 진단

선택적 트레이 UI(`ui_tray=1`, `src/ui/ui_*.h`)는 별도의 저우선순위 스레드에서 동작하며 CPU 기반 Direct2D/DirectWrite `ID2D1DCRenderTarget`을 GDI `BitBlt`로 출력합니다(DXGI 스왑체인이나 게임 창/`Present` 훅을 전혀 사용하지 않으며, `shell32`/`ole32`/`d2d1`/`dwrite`/`dwmapi`는 런타임 동적 로드해 정적 PE 임포트를 `GDI32`, `KERNEL32`, `USER32`로만 유지합니다).

- **고정 크기 창 및 위치 저장**: 세 탭(`일반`, `세부 항목`, `정보`) 모두 680 DIP 너비와 동일한 높이를 유지하며 탭 전환 시 창 크기가 바뀌지 않습니다(모니터별 DPI 스케일링은 `AdjustWindowRectExForDpi`와 작업 영역 클램프로 적용). 창 위치는 `swiftcast.ini`에 `ui_x`/`ui_y`로 저장되며, 다시 열 때 저장된 좌표가 유효한 모니터 작업 영역 안에 있을 때만 복원합니다.
- **4개 기능 그룹 (`src/core/feature_list.h`)**: 세부 항목 탭은 20개 CPU 최적화를 2열 4개 그룹(`kFeat[].uiGroup` / `uiOrder`)으로 묶어 표시합니다.
  - 왼쪽 열: **화면 그리기**(`posttick_prefetch`, `posttick_skip_idle`, `cmd_sort`, `staging_pool`, `frustum_avx2`, `cull_opt`, `occl`, `occl_snapshot`) 및 **메모리 및 스레드**(`alloc_lock`, `worker_chain_wake`)
  - 오른쪽 열: **캐릭터 애니메이션**(`q40`, `q32_batch`, `pose_avx2`, `skinning_avx2`) 및 **지형 및 충돌**(`sst_prefilter`, `icm_batch`, `raytri_batch`, `raysphere_nosqrt`, `pcb_wrapper`, `pcb_decode`)
- **타일별 활동 점 (`feat_seen` / `feat_activity`)**: C/C++ ON 경로 디투어는 64바이트 캐시 라인으로 분리된 플래그를 락/원자적 연산 없이 read-then-write(`if (!seen) seen = 1`)로 표시합니다. UI 스레드가 1초 주기로 플래그를 읽고 초기화해 최근 1초간 실행된 항목은 녹색 점, 유휴 항목은 회색 점으로 표시하며 순수 어셈블리 스텁/리프는 점을 표시하지 않습니다.
- **호버/포커스 툴팁 및 덮어쓴 모듈 식별 (`feat_overwriter`)**: 타일에 마우스를 올리거나 키보드 포커스를 두면 창 영역 안에 고정된 툴팁 카드가 이름, 상태/활동 여부, 설명을 보여 줍니다. 패치가 덮어쓰인(`OVERWRITTEN`) 경우 `feat_overwriter()`가 `VirtualQuery`로 검증된 읽기 전용 메모리 조회만 수행해 외부 점프 패턴(`E9`, `EB`, `FF 25 [rip]`, `48 B8 + FF E0`, `49 BB + 41 FF E3`)을 해석하고 비모듈 릴레이를 최대 2홉 추적한 뒤 `GetModuleHandleExW`로 모듈 파일명을 구해 툴팁과 진단 정보 복사에 함께 표시합니다.
- **패치 불일치 배너 및 헤더 상태 알약**: 게임 업데이트로 시그니처가 일치하지 않는 항목이 생기면 일반 탭 상단(및 세부 항목 탭의 축약 배너)에 릴리즈 페이지로 연결되는 안내 배너가 표시됩니다. 헤더의 주의/불일치 상태 알약을 클릭하면 세부 항목 탭으로 이동해 첫 번째 문제 타일에 포커스를 맞춥니다.
- **트레이 메뉴, 실행 상태 알림 및 전역 단축키**: 트레이 아이콘 우클릭 메뉴는 상태 요약 줄(비활성 항목), **CPU 최적화** 체크 토글, 열기(기본), 로그 열기(Explorer에서 최신 로그 파일을 선택한 상태로 열기, 실패 시 폴더 열기), 실수 방지를 위한 2단계 **트레이 아이콘 숨기기** 하위 메뉴로 구성됩니다. 시작 시(`g_cfg.firstRun` 안내 및 이후 매 실행 상태 요약)와 전역 단축키 토글(`ui_hotkey=ctrl+shift+f12` 기본값, `none`으로 비활성화; `ui_toast=0`으로 토스트 전체 비활성화) 알림은 포커스를 빼앗지 않는 클릭 통과형 자체 Direct2D 토스트 팝업(`WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED`, `UpdateLayeredWindow`)으로 표시되어 Windows 알림 지연이나 방해 금지 모드 차단에 영향받지 않습니다.
- **설정 및 로그 경로 일원화 (`src/core/config_log.h`)**: 게임 설치 위치와 무관하게 `swiftcast.ini`와 `swiftcast_logs`를 `%LOCALAPPDATA%\Swiftcast` 아래에 통합 저장합니다(보조 폴백: `%APPDATA%`, `%USERPROFILE%\AppData\Local`, `%TEMP%`). 덕분에 `game` 폴더에는 `version.dll` 1개만 남고 `Program Files (x86)` 같은 보호 폴더에서도 관리자 권한 없이 동작합니다. `%LOCALAPPDATA%\Swiftcast\swiftcast.ini`가 아직 없는 첫 실행 시 기존 `<dllDir>\swiftcast.ini`가 있으면 1회 자동 복사(읽기 전용 속성 해제 포함)해 설정을 이어받습니다. 프로파일링/벤치마크 등 특수 환경에서는 `SWIFTCAST_INI` 환경변수로 INI 경로를 재정의할 수 있으며, 사용자 지정 `log_dir`에 쓰기 실패 시 `open_log()`가 `<dataDir>\swiftcast_logs`로 폴백합니다. 모든 경로 처리와 디렉터리 생성은 `KERNEL32` API만 사용해 `DllMain` 로더 락 환경에서 안전하며 정적 PE 임포트 목록을 유지합니다.

---

## 고지

Swiftcast는 비공식 팬메이드 도구이며, SQUARE ENIX CO., LTD. 및 그 계열사와 제휴, 보증, 후원, 승인 등 어떠한 관계도 없습니다.

FINAL FANTASY는 Square Enix Holdings Co., Ltd.의 등록 상표입니다.<br>
FINAL FANTASY XIV © SQUARE ENIX CO., LTD. All Rights Reserved.<br>
그 밖의 모든 상표는 각 소유자의 자산입니다.
