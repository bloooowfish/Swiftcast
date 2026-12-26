[English](DEVELOPMENT.md) | **한국어**

# Swiftcast 기술 상세 문서

이 문서는 Swiftcast의 전체 아키텍처와 25개 무손실 최적화(CPU 커널/스케줄링/동기화 21종 + GPU 파이프라인 4종), 4중 자동 화질 보호를 갖춘 선택적 추가 프레임 가속(`Extra Boost`), 독립 서브시스템인 네이티브 NVIDIA NGX DLSS 브릿지 및 HUD 제외 RCAS 선명화, DXGI 프레임 지연 제한, 그리고 5탭 Direct2D 시스템 트레이 UI의 **원본 게임 구조, 구현 원리, 시행착오와 버그 수정 과정, 동등성 검증 체계, 실측 결과**를 코드 수준에서 정리한 엔지니어링 레퍼런스입니다.

## 목차
- [0. 공통 아키텍처 및 엔지니어링 원칙](#0-공통-아키텍처-및-엔지니어링-원칙)
  - [0.1 프록시 DLL 구조와 정적 PE 임포트 격리](#01-프록시-dll-구조와-정적-pe-임포트-격리)
  - [0.2 구조 검증형 AOB 리졸버 (27개 타겟)](#02-구조-검증형-aob-리졸버-27개-타겟)
  - [0.3 무재시작 원자적 런타임 토글 및 패치 무결성](#03-무재시작-원자적-런타임-토글-및-패치-무결성)
  - [0.4 부동소수점 Bit-Exact 동등성과 GPU 무손실 제약](#04-부동소수점-bit-exact-동등성과-gpu-무손실-제약)
  - [0.5 이중 실행 동등성 검증 및 오프라인 검증 스위트](#05-이중-실행-동등성-검증-및-오프라인-검증-스위트)
- [1. 충돌 및 지형 판정 (6종)](#1-충돌-및-지형-판정-6종)
  - [1.1 sst_prefilter](#11-sst_prefilter-intersectsweptspheretriangle)
  - [1.2 icm_batch](#12-icm_batch-rayintersectfunctorintersectcheckmaterial)
  - [1.3 pcb_wrapper](#13-pcb_wrapper-meshpcbintersectwrapper)
  - [1.4 pcb_decode](#14-pcb_decode-meshpcbintersectimpl-리프-정점-디코드)
  - [1.5 raysphere_nosqrt](#15-raysphere_nosqrt-collidermeshraycast---intersectraysphere)
  - [1.6 raytri_batch](#16-raytri_batch-광선-vs-리프-삼각형-루프-2종)
- [2. 캐릭터 및 애니메이션 (5종)](#2-캐릭터-및-애니메이션-5종)
  - [2.1 q40](#21-q40-unpackquaternion40)
  - [2.2 q32_batch](#22-q32_batch-unpackquaternion32-b-spline-호출부)
  - [2.3 pose_avx2](#23-pose_avx2-hkapose-복사--calculatebonemodelspace)
  - [2.4 skinning_avx2](#24-skinning_avx2-get4x4columnmajor--스키닝-루프)
  - [2.5 bone_spinlock](#25-bone_spinlock-bonesimulatortask-ttas--_mm_pause-스핀락)
- [3. 렌더링, 컬링 및 메모리/스레드 (10종)](#3-렌더링-컬링-및-메모리스레드-10종)
  - [3.1 posttick_prefetch](#31-posttick_prefetch-devicedx11posttick-notifier-순회)
  - [3.2 posttick_skip_idle](#32-posttick_skip_idle-notifierlink--unlink-활성-목록)
  - [3.3 occl](#33-occl-cullingmanagersoftwareocclusioninner)
  - [3.4 occl_snapshot](#34-occl_snapshot-prepareocclusion)
  - [3.5 frustum_avx2](#35-frustum_avx2-cullingfrustum-4종)
  - [3.6 cull_opt](#36-cull_opt-cullingmanager-trimclear--bucketscan)
  - [3.7 cmd_sort](#37-cmd_sort-contextgathercommands-16바이트-명령-정렬)
  - [3.8 alloc_lock](#38-alloc_lock-allocatorpool-2종--allocatorheap-3종)
  - [3.9 worker_chain_wake](#39-worker_chain_wake-jobpoolwakeallthreads--innerthreadrun)
  - [3.10 staging_pool](#310-staging_pool-dynbufvbib-map--uploaddrawuploadsrb-6종)
- [4. 무손실 GPU 파이프라인 및 선택적 체감 가속](#4-무손실-gpu-파이프라인-및-선택적-체감-가속)
  - [4.0 FFXIV DX11 커맨드 제출 아키텍처](#40-ffxiv-dx11-커맨드-제출-아키텍처)
  - [4.1 gpu_copy_dedup](#41-gpu_copy_dedup-중복-전체-복사-생략)
  - [4.2 gpu_shadow_cache](#42-gpu_shadow_cache-로컬-광원-동적-그림자-캐시)
  - [4.3 gpu_query_dnf](#43-gpu_query_dnf-비차단-gpu-쿼리-조회)
  - [4.4 gpu_cmd_batch](#44-gpu_cmd_batch-비트마스크-기반-srvuav-일괄-해제-및-뷰포트시저-필터링)
  - [4.5 선택적 추가 프레임 가속(비메뉴 4종) 및 4중 자동 화질 보호](#45-선택적-추가-프레임-가속비메뉴-4종-및-4중-자동-화질-보호)
- [5. 네이티브 NVIDIA NGX DLSS 브릿지 및 HUD 제외 RCAS](#5-네이티브-nvidia-ngx-dlss-브릿지-및-hud-제외-rcas)
  - [5.1 순정 파이프라인 역공학 구조 및 OptiScaler 자동 양보](#51-순정-파이프라인-역공학-구조-및-optiscaler-자동-양보)
  - [5.2 Driver OTA 탐색, 캐시 스테이징, 이중 모듈 로드 버그 수정](#52-driver-ota-탐색-캐시-스테이징-이중-모듈-로드-버그-수정)
  - [5.3 무스퓨리어스 재생성 hk_DlssUpdate 및 버전별 프리셋 클램프](#53-무스퓨리어스-재생성-hk_dlssupdate-및-버전별-프리셋-클램프)
  - [5.4 DynamicRezoType=0 환경의 RenderManager 리사이즈 트리거](#54-dynamicrezotype0-환경의-rendermanager-리사이즈-트리거)
  - [5.5 HUD 제외 포스트-DLSS FidelityFX RCAS 컴퓨트 패스](#55-hud-제외-포스트-dlss-fidelityfx-rcas-컴퓨트-패스)
- [6. 디스플레이 및 입력 반응 지연](#6-디스플레이-및-입력-반응-지연)
  - [6.1 dxgi_max_latency (및 벤치용 dxgi_flip)](#61-dxgi_max_latency-및-벤치용-dxgi_flip)
- [7. 5탭 Direct2D 시스템 트레이 UI 및 저장소 설계](#7-5탭-direct2d-시스템-트레이-ui-및-저장소-설계)
- [8. 실측 성능 및 오버헤드 검증 요약](#8-실측-성능-및-오버헤드-검증-요약)

---

## 0. 공통 아키텍처 및 엔지니어링 원칙

### 0.1 프록시 DLL 구조와 정적 PE 임포트 격리
- **리테일 클라이언트 vs EVERCOLD BENCH**: 리테일 `ffxiv_dx11.exe`는 `version.dll`과 `dinput8.dll`을 모두 정적 임포트합니다. 릴리즈 배포(`.\scripts\build.ps1 -ReleaseOnly`)는 XivAlexander(`dinput8.dll`), ReShade(`dxgi.dll`), OptiScaler(`winmm.dll`)와 파일명이 겹치지 않는 `version.dll`만 빌드합니다. 반면 EVERCOLD BENCH 실행 파일은 `dinput8.dll`만 임포트하므로 전체 개발 빌드(`.\scripts\build.ps1`)는 `perf`와 `verify` 각각에 대해 `dinput8.dll`, `version.dll` 4종을 모두 생성합니다.
- **지연 포워딩**: `src/core/proxy_forward.h`는 `DllMain` 로더 락 밖에서 `%SystemRoot%\System32\<dll>`을 지연 로드하여 모든 시스템 내보내기 심볼을 원본 DLL로 전달합니다. `ffxiv_dx11.exe`가 아닌 프로세스(런처 등)에 로드되면 패스스루 프록시로만 동작합니다.
- **정적 PE 임포트 엄격 제한 (`GDI32.dll`, `KERNEL32.dll`, `USER32.dll`)**:
  - CI(`.github/workflows/ci.yml`)와 릴리즈 워크플로(`.github/workflows/release-please.yml`)는 빌드된 모든 DLL의 PE import directory를 파싱해 정확히 `['GDI32.dll', 'KERNEL32.dll', 'USER32.dll']` 3개만 존재하는지 검증합니다.
  - 트레이 UI 및 시스템 유틸리티가 사용하는 `shell32.dll`, `ole32.dll`, `d2d1.dll`, `dwrite.dll`, `dwmapi.dll`, `comdlg32.dll`, `advapi32.dll`은 전부 `GetSystemDirectoryW` 전체 경로 기반 `LoadLibraryW` + `GetProcAddress`로 런타임 동적 로드합니다.
  - GPU 최적화(`gpu_exec.h`, `gpu_query.h`, `gpu_batch.h`), DLSS 브릿지(`gpu_dlss.h`), RCAS(`gpu_dlss_rcas.h`)는 게임이 넘겨준 `ID3D11Device*` / `ID3D11DeviceContext*` / `ID3D11Resource*`의 COM vtable만 호출하므로 `d3d11.lib` / `dxgi.lib` / `nvngx` 정적 임포트가 0개입니다. 또한 `gpu_csm_depth_blit_shaders.h`와 `gpu_dlss_rcas_cs.h` 모두 오프라인 사전 컴파일 DXBC 바이트코드를 내장하므로 런타임 `d3dcompiler_47.dll` 로드/임포트가 없습니다.

### 0.2 구조 검증형 AOB 리졸버 (27개 타겟)
빌드별 하드코딩 주소는 `src/` 어디에도 없습니다. `src/aob.h`와 `src/sigs/*.h`는 27개 타겟(`SWIFTCAST_TARGETS`: 무손실 기능/보조 타겟 25개 + `T_BONESPIN`, `T_GPU_V28`, `T_COUNT = 27`)을 **단순 바이트 패턴 일치가 아니라 구조 검증까지 통과**한 경우에만 활성화합니다.

1. **함수 경계 및 섹션 검증**: `pdata_primary()`로 `.pdata` 예외 테이블의 실제 함수 진입점인지 확인하고, 참조되는 전역 변수가 `.data`/`.rdata` 범위 및 쓰기 가능 여부(`data_ok()`)를 충족하는지 검사합니다.
2. **호출 그래프(Call-Graph) 검증**:
   - `T_GPU_EXEC`: `RenderThread_Frame +0x10C`의 `call rel32` 대상이 정확히 `ExecuteCommands`인지 확인.
   - `T_GPU_QUERY`: `QueryRingPoll`이 디코딩한 `Device*` 전역이 `ExecuteCommands`의 `Device*` 전역과 동일한지 교차 확인.
   - `T_GPU_DLSS`: `Dlss.UpdateSettings +0x17 -> Dlss.Init +0x32 -> NGX_Init` 호출 체인과 `+0x238 ReleaseFeature` 진입점을 검증.
   - `T_GPU_V28`: `evBypassOk`(`ShadowManager.UpdateShadows` 내 컷신/단체 자세 판별 호출), `ShadowView28_RenderSlot`, `ShadowConfig` 슬롯별 DSV 오프셋(Retail `+0x62` / Bench `+0x66`)을 검증하며, `evBypassOk` 실패 시 안전하게 `SKIPPED`로 폴백. 별도로 `resolve_gpu_csm()`이 `T_COUNT = 27`을 유지한 채 `csmOk`(`P_SHADOW_CSM_VF6` 및 `+0x1CD -> Camera_Base::UpdateConstants` 7바이트 프롤로그 `40 55 57 48 8D AC 24`)를 검증.
   - `T_BONESPIN`: 스핀락 진입부와 원본 양보 썽크(`yieldThunk`) 호출 대상을 함께 확인.
   - `T_ICM` vs `T_RAYTRI`: 동일한 루프 시그니처 쌍을 호출 대상(`SST2` vs `IntersectRayTriangleWithNormal`)으로 구별.
   - `T_CMDSORT`: `GatherCommands` 내 두 개의 `call rel32`가 모두 동일 정렬 함수로 향하는지 확인.
3. **동적 오퍼랜드 추출**:
   - `Q32K`: `unpackQuaternion32` 내부 명령어 오퍼랜드에서 21개 이미지 상수(다항식 계수, `rcpps`/`rsqrtps` 상수, 부호 테이블 등)를 직접 추출하고 중복 참조의 일치 여부를 검사.
   - `PCB_DEC`: `IntersectImpl` 내부 `65535.0f` 상수와 `jae` 루프 탈출 주소를 동적으로 추출.
   - `T_STAGING`: `DynBuf`/`VB`/`IB`/`UploadDraw`/`UploadSRB` 6개 함수에서 `allocMgr`, `frameIdx`, `stagingOff`, `d3dBufOff`, `mappedPtrOff`가 모두 일치하는지 확인.
   - `T_GPU_DLSS`: `Dlss.UpdateSettings` 본문(`+0..+0x240`)에서 `4C 8B 3D <disp32>`(`RenderManager*` 전역: Retail `0x290D490` / Bench `0x2A25550`)와 `66 41 89 97 <disp32>`(`minH` 오프셋: Retail `+0x706` / Bench `+0x716`)를 각각 정확히 1회씩 찾아 동적 리사이즈에 사용.
4. **부분 실패 격리**: 특정 타겟의 검증이 실패하면 해당 기능만 `SKIPPED` 처리되고 UI의 패치 불일치 배너와 진단 정보에 사유(`why[]`)가 노출되며, 나머지 기능은 정상 동작합니다.

### 0.3 무재시작 원자적 런타임 토글 및 패치 무결성
게임 `.text` 바이트는 시작 시 단 1회만 최소 길이로 덮어쓰며, 런타임 ON/OFF 전환은 8바이트 정렬 포인터 슬롯을 `InterlockedExchangePointer`로 원자 교체해 수행합니다(`src/core/hook_engine.h`).

```text
[원본 함수 진입부] ── jmp rel32 ──▶ [Near Relay: jmp qword ptr [rip+0]]
                                            │
                       ┌── ON  ─────────────┴───────────── OFF ──┐
                       ▼                                         ▼
               [최적화 커널 hk_*]                      [트램폴린 / 재배치 원본 스텁 o_*]
                                                         (원본 stolen bytes + 본문 복귀)
```

- **다중 슬롯 원자 그룹**: `gpu_cmd_batch`는 `CommandSetRenderTarget`, `CommandSetViewport` 및 `ExecuteCommands` `case 8`/`case 9` UAV 언바인드 스위치 2개(총 4슬롯)를 한 기능(`F_GPU_BATCH`)으로 묶어 관리합니다. `occl_snapshot`은 `PrepareOcclusion`과 함께 4개의 런타임 전환 가능 `lock xadd` 우회 릴레이를 관리하며, `gpu_perceptual`은 OFF 상태에서 `tramp`을 가리키는 수동 대기 `make_switch` 릴레이로 설치돼 재시작 없이 켜고 끌 수 있습니다.
- **공유 훅 동기화**: `gpu_copy_dedup`과 `gpu_shadow_cache`는 `RenderThread_Frame` / `ExecuteCommands` 훅 2개를 공유합니다. 두 기능이 모두 꺼지면 `ExecuteCommands` 릴레이는 즉시 원본으로 돌아가지만, `RenderThread_Frame` 릴레이는 `g_gpuExecNeedRelease`/`g_gpuExecNeedReset` 정리가 끝나는 1프레임 동안 유지되어 풀 텍스처 해제를 마친 뒤 원본(`o_GpuRtFrame`)으로 복귀합니다.
- **패치 무결성 및 덮어쓴 모듈 식별 (`feat_intact`, `feat_overwriter`)**: UI 상태 갱신 시 패치한 바이트를 재검사해 다른 모드가 덮어썼으면(`OVERWRITTEN`) 토글을 잠급니다. 이때 `feat_overwriter()`가 `VirtualQuery`로 검증된 읽기 전용 조회만으로 외부 점프 패턴(`E9`, `EB`, `FF 25 [rip]`, `48 B8 + FF E0`, `49 BB + 41 FF E3`)을 따라 최대 2홉 비모듈 릴레이를 추적하고, `GetModuleHandleExW`로 덮어쓴 DLL 파일명을 식별해 툴팁과 진단 텍스트에 표시합니다.

### 0.4 부동소수점 Bit-Exact 동등성과 GPU 무손실 제약
- **CPU 부동소수점 (`-ffp-contract=off` & `%{vex3%}`)**: 게임 입력에는 `NaN`, `-0.0f`, 비정규수(denormal)가 섞여 들어올 수 있습니다. x86 SSE/AVX는 두 피연산자가 모두 `NaN`일 때 **첫 번째 소스 피연산자**의 `NaN` 페이로드와 부호를 quiet 처리해 반환하므로, 컴파일러의 교환 법칙 최적화나 LLVM 어셈블러의 VEX2 축약(소스 교환)으로 비트 불일치가 발생할 수 있습니다. 모든 빌드에 `/clang:-ffp-contract=off`를 적용하고 순서 민감 커널은 `src/kernels.h` 인라인 어셈블리로 피연산자 순서를 고정합니다.

```cpp
// src/kernels.h - 첫 번째 피연산자(a)의 NaN 우선순위를 강제 유지
static inline __m128 add_o(__m128 a, __m128 b) { __asm__("addps %1, %0" : "+x"(a) : "x"(b)); return a; }
static inline __m128 mul_o(__m128 a, __m128 b) { __asm__("mulps %1, %0" : "+x"(a) : "x"(b)); return a; }

// %{vex3%}: LLVM 어셈블러가 2바이트 VEX2 인코딩을 얻으려고 소스를 뒤집는 최적화를 금지
KERN_TARGET("avx") static inline __m256 add_o256(__m256 a, __m256 b) {
    __m256 r; __asm__("%{vex3%} vaddps %2, %1, %0" : "=x"(r) : "x"(a), "x"(b)); return r;
}
```

- **GPU 무손실 최적화의 구조적 제약**: 최종 출력 픽셀이 비트 단위로 동일해야 한다는 계약 아래에서는 셰이더 수식 변경, 패스 생략, 해상도 축소 등을 적용할 수 없습니다. 따라서 바닐라 무손실 GPU 최적화로 성립 가능한 영역은 **(1) 중복 전체 리소스 복사 생략**, **(2) 동일 프레임 내 미변경 로컬 광원 그림자 서브패스 재사용**, **(3) 미완료 비동기 쿼리 조회 시 암묵적 플러시 제거**, **(4) D3D11 중복 바인딩 해제 및 상태 호출 병합**으로 좁혀집니다. 패스 갱신 간격 조절과 내장 셰이더 전환은 선택적 체감 가속 서브시스템(4.5절, 기본값 `0`, `VERIFY_EQUIVALENCE`에서 비활성)으로 엄격히 분리되어 있습니다.

### 0.5 이중 실행 동등성 검증 및 오프라인 검증 스위트
`out\verify\{version,dinput8}.dll`은 `VERIFY_EQUIVALENCE` 매크로로 빌드되며, 최적화 경로와 원본 경로를 실제 호출마다 이중 실행해 불일치 시 로그에 기록하고 실패 카운트를 올립니다.
- **CPU 검증**: `KStats` / `FStats`로 비트 일치(`bitExact`), 허용 오차(`withinTol`), 불일치(`mismatches`)를 집계하며 `bone_spinlock` 획득 후 상태 검증도 포함합니다.
- **GPU 검증**:
  - `gpu_copy_dedup` / `gpu_shadow_cache`: `D3D11_USAGE_STAGING` 텍스처로 복사 후 행 단위 `memcmp`를 수행하는 `gpu_verify_tex_equal()`로 비트 일치 확인(검증 빌드에서는 실제 원본 복사/렌더도 유지).
  - `gpu_query_dnf`: `DONOTFLUSH`가 `S_OK`를 반환한 직후 동기 `GetData(flags=0)`와 값을 교차 비교.
  - `gpu_cmd_batch`: `SetRT` SRV 언바인드 마스크와 참조 스캔 결과를 대조하고, 뷰포트/시저 `RSGet*` 필터링 일치 여부와 UAV 해제 뒤 `CSGetUnorderedAccessViews`가 모두 `nullptr`인지 검사.
  - 모든 검증 경로에는 `g_finTestCorrupt` 비트마스크 기반 고장 주입(fault injection) 테스트가 포함되어, 검증기 자체가 버그를 놓치지 않는지 확인합니다.
- **오프라인 검증 스위트**: `scripts/build.ps1`은 DLL 4종과 21개 테스트 바이너리(`perceptual_selftest.exe` 포함)를 빌드하고, `scripts/run_offline_tests.ps1`은 Bench/Retail 실행 파일 읽기 전용 매핑 + 라이브 D3D11/NGX + 체감 가속 스텁/자동 우회 + UI/프록시 검증까지 **43회 실행**을 자동화합니다.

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

### 1.3 `pcb_wrapper` (`MeshPCB.IntersectWrapper`)
- **원본 동작 (Before)** 및 **병목 원인**:
  매 지형 충돌 질의마다 256×12 B = **3,072 B(3 KB)** 스택 버퍼를 12바이트 스칼라 스토어 루프로 0-초기화한 뒤 `IntersectImpl`에 전달합니다. 프로파일상 이 래퍼 함수 자체 시간의 91~93%가 단순 0-초기화에 쓰였습니다.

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

- **정확성 및 안전장치**: 손상 데이터 방어 차원에서 기본 SSE 0-초기화를 유지하며(`pcb_skip_zero=1` 옵션으로 생략 가능), `IntersectImpl`로 `rcx/rdx/r8/r9`와 `rax`를 손대지 않고 전달합니다.

### 1.4 `pcb_decode` (`MeshPCB.IntersectImpl` 리프 정점 디코드)
- **원본 동작 (Before)** 및 **병목 원인**:
  리프 노드(`+0x10 min[3]`, `+0x1C max[3]`, `+0x28 u16 numComp`, `+0x2C u16 numRaw`, `+0x30 raw[numRaw] + u16[3] comp[numComp]`)를 읽을 때 `memcpy`로 비압축 정점을 복사한 뒤 압축 정점을 **1정점씩** 스칼라 루프(`cvtdq2ps -> mulss -> addss`)로 역양자화했습니다.

```cpp
// After (src/kernels.h, kern::pcb_decode_leaf) - 4정점 = 12 float(3 x 4레인) 일괄 복원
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

## 2. 캐릭터 및 애니메이션 (5종)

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

### 2.2 `q32_batch` (`unpackQuaternion32` B-spline 호출부)
- **원본 동작 (Before)** 및 **병목 원인**:
  B-spline 키 복원(차수 1~3 → 키 2~4개) 호출부가 매 키마다 128비트 SSE 기반 `unpackQuaternion32`를 개별 호출해 호출 오버헤드와 실행 유닛 유휴가 컸습니다.
- **개선 구현 (`src/kernels.h`, `kern::q32_pair` / `q32_batch`, AVX2)**:
  호출부 자체를 후킹해 256비트 AVX2 레지스터의 하위 및 상위 128비트 레인에 쿼터니언 2개씩 배치(`q32_pair(K, a, b)`)하고, 4개 키를 2회 패스로 한 번에 복원합니다. `sqrtps`, `rcpps`, 삼각함수 다항식 계수, `rsqrtps`, 부호 테이블 등 21개 이미지 상수(`Q32K`)는 AOB 해석기가 원본 명령어 오퍼랜드에서 동적으로 추출합니다.
- **정확성 및 안전장치**: $2^{32}$ 전체 32비트 입력 전수 대조에서 기본 MXCSR과 `FTZ|DAZ` 모두 비트 불일치 0건을 확인했습니다.

### 2.3 `pose_avx2` (`hkaPose` 복사 + `calculateBoneModelSpace`)
- **원본 동작 (Before)** 및 **병목 원인**:
  1) `setPoseLocalSpace` / `setPoseModelSpace`: 48B×`n`개 본 복사와 `uint32_t` 플래그 채우기를 소형 루프로 반복.
  2) `calculateBoneModelSpace`: 요청한 본의 dirty 조상에 비트 `0x08`을 표시한 뒤, **본 인덱스 `0..boneIdx` 전체를 선형 스캔**하며 dirty 본을 갱신했습니다(정작 필요한 조상은 수 개~십여 개뿐).

```cpp
// Before: mark_dirty_ancestors_bit8(boneIdx); for (i = 0..boneIdx) if (flags[i] & 8) update(i);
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

### 2.4 `skinning_avx2` (`get4x4ColumnMajor` + 스키닝 루프)
- **원본 동작 (Before)** 및 **병목 원인**:
  캐릭터 스키닝 루프가 매 본마다 ① 내부 3단계 호출 + 스택 스필이 있는 `hkQsTransformf::get4x4ColumnMajor`를 호출하고, ② `worldRows × bone × invBind` 곱셈에 지연이 긴 `haddps`를 18회 썼으며, ③ 리테일에서는 출력 3×4 행렬을 스칼라 루프로 4×3 인플레이스 전치했습니다.
- **개선 구현 (`src/kernels_ext.h`, `kern::qs_to_mat4_sse`, `kern::qs_to_mat4_2x_avx2`, `kern::skinning_build_loop`)**:
  - 단독 `get4x4ColumnMajor` 호출을 내부 호출/스필 없는 단일 XMM 커널(`qs_to_mat4_sse`, `0.0f * rot` 항 유지로 `-0.0f`/QNaN 비트 일치)로 대체.
  - 스키닝 루프(`skinning_build_loop`)에는 2본 동시 처리 256비트 AVX2 고속 경로(`qs_to_mat4_2x_avx2` + 인라인 YMM `worldRows`/`invBind` 곱셈)를 도입해 호이스팅된 월드 브로드캐스트, `(poseIdx, pose, flags, ms)` 캐시, 소프트웨어 프리페치로 처리량을 높였으며(dirty 본이나 홀수 끝단은 1본 경로 폴백), `haddps` 18회를 `_MM_TRANSPOSE4_PS` + 브로드캐스트 `mulps`/`addps`로 교체하고 리테일 4×3 출력(`transpose4x3=1`)도 SIMD 패킹 스토어로 처리합니다.

```cpp
// After - 리테일 4x3 전치 출력 (skinning_build_loop)
__m128 c0 = r0, c1 = r1, c2 = r2, c3 = zero;
_MM_TRANSPOSE4_PS(c0, c1, c2, c3);
const __m128 tA = _mm_shuffle_ps(c0, c1, _MM_SHUFFLE(0, 0, 2, 2));
_mm_storeu_ps(dst + 0, _mm_shuffle_ps(c0, tA, _MM_SHUFFLE(2, 0, 1, 0)));
_mm_storeu_ps(dst + 4, _mm_shuffle_ps(c1, c2, _MM_SHUFFLE(1, 0, 2, 1)));
const __m128 tB = _mm_shuffle_ps(c2, c3, _MM_SHUFFLE(0, 0, 2, 2));
_mm_storeu_ps(dst + 8, _mm_shuffle_ps(tB, c3, _MM_SHUFFLE(2, 1, 2, 0)));
```

### 2.5 `bone_spinlock` (`BoneSimulatorTask` TTAS + `_mm_pause` 스핀락)
- **원본 동작 (Before)** 및 **병목 원인**:
  애니메이션 워커가 공유하는 스핀락이 최대 `100,000`회 동안 매 반복 무조건 `lock cmpxchg`를 발행해 다중 코어 환경에서 캐시라인 무효화 경합을 유발했습니다.
- **개선 구현 (`src/features/bone_spin.h`, `hk_BoneSpinAcquire`)**:
  최초 1회 `_InterlockedCompareExchange(lock, 1, 0)` 시도 뒤 경합 시 읽기 전용 TTAS(test-and-test-and-set) + `_mm_pause()`를 `256`회 수행하고, 이후에만 AOB로 해석한 원본 양보 썽크(`o_BoneYieldThunk(0)`)를 호출합니다.
- **정확성 및 안전장치**: 상호 배제 획득 계약(`VERIFY_EQUIVALENCE`에서 획득 직후 `*lock == 1` 검증)을 100% 그대로 유지합니다.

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

### 3.2 `posttick_skip_idle` (`Notifier.Link` / `Unlink` 활성 목록)
- **원본 동작 (Before)** 및 **병목 원인**:
  위 PostTick 리스트 노드의 대다수가 해당 프레임에 갱신 작업이 없는 유휴 노드이거나 빈 함수(`0xC3` `ret`)인데도 매 프레임 전체를 순회하며 간접 가상 호출을 실행했습니다.
- **개선 구현 (`src/features/posttick.h`, `ActiveList`, `pt_node_need`)**:
  `Notifier.Link`/`Unlink`를 후킹해 오픈 어드레싱 해시 + 밀집 배열(`ActiveList`, O(1) swap-remove)로 Loop A/C용(`g_activeA`)과 Loop B용(`g_activeB`) 활성 노드만 따로 추적해 순회합니다.

```cpp
// src/features/posttick.h - 검증된 5종 리소스 패밀리 플래그 판별 + 보수적 fallback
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

### 3.3 `occl` (`CullingManager::SoftwareOcclusionInner`)
- **원본 동작 (Before)** 및 **병목 원인**:
  바운딩 박스 8개 꼭짓점을 클립/스크린 공간으로 변환할 때 1코너씩 순차 계산하고, `{1,1,0,0}` 지연 초기화용 thread-safe static 가드까지 매 호출 검사했습니다.
- **개선 구현 (`src/kernels.h`, `kern::occl_avx` / `occl_sse`)**:
  행렬 행(`c0..c3`, `d0..d3`)을 `_mm256_broadcast_ps`로 256비트 상하위 레인에 복제해 8코너를 2개씩 4반복으로 처리하고, `1.0f * c3`/`d3` 루프 불변 곱셈 추출 및 `add_o256`/`mul_o256`(`%{vex3%}`)으로 NaN 우선순위까지 비트 일치시켰습니다.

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
- 아울러 `mgr+0x2648`/`+0x264C`의 미사용 쓰기 전용 `lock xadd` 텔레메트리 지점 4곳을 런타임 전환 가능 릴레이(`g_occlXaddPatched`)로 우회합니다.

### 3.5 `frustum_avx2` (`Culling::Frustum` 4종)
- **원본 동작 (Before)** 및 **병목 원인**:
  `FrustumBatch`, `FrustumSphereSingle`, `FrustumAABBSingle`, `FrustumCullChunk`가 8개 절두체 평면을 128비트 SSE로 4평면씩 2회 반복 계산했습니다.
- **개선 구현 (`src/kernels_ext.h`, `kern::frustum_*_avx2`)**:
  8평면을 단일 YMM(`[hi(4..7) | lo(0..3)]`)으로 묶어 1패스에 평가하고, `dist = ((cx*nx + d) + cy*ny) + cz*nz` 연산 순서와 `_CMP_LT_OS` NaN 비교를 보존했습니다. `FrustumCullChunk`는 `frustum_cull_chunk_avx2`에서 Phase 1(구체)과 Phase 2(AABB) 8평면 검사를 단일 루프로 융합하고 중심 좌표를 재사용합니다(`frustumCount > 64` 시 원본 폴백).

### 3.6 `cull_opt` (`CullingManager` TrimClear + BucketScan)
- **원본 동작 (Before)** 및 **병목 원인**:
  `TrimClear`는 매 프레임 `40,960 × 16 B = 640 KB` 가시성 버퍼 전체를 무조건 `memset`으로 0-초기화했고, `BucketScan`은 1,280개 `uint32_t` 마스크를 32-unrolled 스칼라 비트 테스트로 전부 훑었습니다.

```cpp
// After (src/kernels_ext.h) - 직전 프레임 마스크(prevMask) 합집합으로 빈 256슬롯 묶음 스킵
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

### 3.8 `alloc_lock` (`AllocatorPool` 2종 + `AllocatorHeap` 3종)
- **원본 동작 (Before)** 및 **병목 원인**:
  `AllocatorPool`(CS `a1+344`)과 `AllocatorHeap`(CS `a1+96`)이 `CRITICAL_SECTION` 안에서 `memcpy`와 부모 할당자(`parent->Allocate`/`parent->Free`) 호출까지 수행해 스레드 간 락 대기 시간이 길었습니다.

```cpp
// Before: EnterCS -> [GetSize + parent->Alloc + memcpy + parent->Free] -> LeaveCS
// After (src/alloc_opt.h - pool_realloc / heap_free):
EnterCriticalSection(cs); oldSz = vt_getsize(a1, a2); LeaveCriticalSection(cs);
void* nv = vt_alloc(a1, a3, a4);
if (nv && a2) { memcpy(nv, a2, min(a3, oldSz)); vt_free(a1, a2); }

if (*(const uint16_t*)((const uint8_t*)a2 - 16) == 0xFFFFu) { // direct 대용량 블록은 CS 진입 없음
    vt_free(*(void**)(a1 + 8), *(void**)v6); return true;
}
EnterCriticalSection(cs); /* 슬랩 장부/병합/정렬 갱신, 비워진 슬랩은 deferred에 저장 */ LeaveCriticalSection(cs);
if (deferred) vt_free(*(void**)(a1 + 8), deferred);          // 부모 해제도 CS 밖에서 수행
```

- **정확성 및 안전장치**: 블록 헤더(`-64..-16`, `0xFFFF`), 슬랩/청크 리스트, 비트마스크, 통계 카운터를 원본과 100% 동일하게 유지해 ON/OFF 교차 할당과 해제 시에도 손상이 없습니다.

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

- **정확성 및 안전장치**: `+0x38 == 1`인 스레드만 있을 때의 `bumpCand` 백업 기상 처리로 작업 유실이나 영구 대기를 막았습니다. 또한 `g_chainSleepEpoch` / `g_chainAllAwakeEpoch`로 전원 기상 시 불필요한 워커 스캔을 생략하고(`skipScans`), 워커가 수면 전 `kChainSpinIters = 128`회 `_mm_pause()`로 연속 작업을 즉시 회수(`spinReclaims`)해 커널 대기 비용을 줄였습니다.

### 3.10 `staging_pool` (`DynBuf`/`VB`/`IB` Map + UploadDraw/UploadSRB 6종)
- **원본 동작 (Before)** 및 **병목 원인**:
  매 프레임 동적/정점/인덱스 버퍼 `Map`마다 그래픽 할당자에서 새 스테이징 블록을 받고, `Upload` 직후 `UpdateSubresource`가 끝나면 곧바로 해제해 할당자 경합이 반복되었습니다.

```cpp
// After (src/features/staging_pool.h & src/staging_pool.h)
// 1) Map 시 락프리 용량 레지스트리(reg[]) 우선 조회 -> hybrid_safe_getsize 폴백
if (cur) {
    const size_t cap = g_stagingPool.fast_getsize((const uint8_t*)alloc, cur);
    if (cap >= reqSz && cap > 0) return cur;             // 할당/해제/CS 0회로 제자리 재사용
    if (!g_stagingPool.try_push(alloc, cur)) vt_free(alloc, cur);
}
// 2) 10개 크기 버킷(64 B..32 KB, alignas(64) SLIST_HEADER)에서 락프리 pop / Alloc
void* p = g_stagingPool.try_pop(reqSz, &allocSz);
if (!p) p = allocopt::vt_alloc(alloc, allocSz, 16);
```

- **정확성 및 안전장치**: `32,768`칸 락프리 epoch 태그 용량 레지스트리(`StagingPool::reg[]`, `regHits`)로 제자리 재사용 `99.7%+` 구간에서 `AllocatorPool`의 `CRITICAL_SECTION` 진입을 제거했고, `drain()` 시 O(1) `bump_epoch()`으로 일괄 무효화합니다. `0xFFFF` direct 힙 블록 및 16B 비정렬 포인터는 풀에 넣지 않고 즉시 `vt_free`로 돌려보내며, 통계 카운터는 `thread_local` 4,096건 배치 플러시로 원자 연산 경합을 없앴습니다.

---

## 4. 무손실 GPU 파이프라인 및 선택적 체감 가속

### 4.0 FFXIV DX11 커맨드 제출 아키텍처
렌더 스레드는 `RenderThread_Frame`에서 메인 뷰(`viewId = 30`) 커맨드 배열을 `ImmediateContextDX11.ExecuteCommands(immCtx, viewId, cmdCounter, entries, count)`로 제출합니다.

| 구조 / 오프셋 | 의미 |
| :--- | :--- |
| `GpuCmdEntry` (`16 B`) | `{ uint32_t key; uint32_t pad; const void* cmd; }` (`entries` 배열 스트라이드) |
| `immCtx + 6072` (`0x17B8`) | 실제 `ID3D11DeviceContext*` 포인터 |
| `immCtx + 40 / +80 / +6065` | 현재 바인딩된 RTV[0..4], DSV, PushRT 스택 깊이(`stackDepth`) |
| `dev + 0x900` | 삼중 버퍼링 프레임 인덱스 `frameIdx` (`0..2`) |
| `dev + 0xD8 + 8 * flat` | 서브뷰 커맨드 배열 포인터 (`flat = subViewId + 87 * frameIdx`, `subViewId < 87`) |
| `dev + 0x648 + 4 * flat` | 서브뷰 커맨드 개수 (`subCount`) |
| `texWrap + 104` | 래퍼 텍스처가 감싸는 실제 `ID3D11Resource*` 포인터 |
| `texWrap + 72 / +76 / +88 / +92` | `width`, `height`, 포맷 ID, 플래그(`0x200000` 제외 조건) |

`ExecuteCommands`가 해석하는 주요 opcode는 다음과 같습니다.
- `0x0`: `CommandSetRenderTarget` | `0x1`: `CommandSetViewport` | `0x4`: `CommandClear`
- `0x5..0x7`: `Draw` / `DrawIndexed` / `DrawIndexedInstanced`
- `0x8..0x9`: `Dispatch` / `DispatchIndirect`
- `0xB`: `CopySubresourceRegion` | `0xC`: `Stretch / Resolve` | `0xE`: 외부 콜백(DLSS/ImGui 등)
- `0x13`: `ExecuteSubView` (`subViewId 32..63`이 로컬 광원 동적 그림자 맵)
- `0x14 / 0x15`: `PushRT` / `PopRT`

### 4.1 `gpu_copy_dedup` (중복 전체 복사 생략)
- **원본 비효율**: 메인 뷰(`viewId == 30`) 실행 도중 원본/대상 텍스처가 아무런 쓰기 명령을 받지 않았는데도 동일한 `(dstRes, dstSub, srcRes, srcSub)` 전체 `CopySubresourceRegion`(`op 0xB`)을 반복 제출합니다.
- **구현 (`src/features/gpu_exec.h`)**:
  - `gpu_is_fast_full_copy()`가 부분 박스/오프셋 없음(`+20/+24/+48/+72 == 0`), 포맷 일치, `dst != src`, `dstFlags & 0x200000 == 0` 조건을 모두 만족하는 전체 복사만 추적합니다.
  - 64슬롯 테이블(`g_copyTab`)에 `(dstRes, dstSub, srcRes, srcSub)`를 기록하고, 이후 `op 4`(Clear), `op 5..7`(Draw의 RTV/DSV 쓰기), `op 8..9`(Dispatch UAV 쓰기), `op 0xB/0xC`(복사/리졸브 대상), `op 0xE`(외부 콜백), 쓰기가 있는 `op 0x13`(서브뷰)가 발생하면 해당 리소스 또는 전체를 무효화합니다.
  - 중복이 적중하면 직전 커맨드 구간을 `flush_before(i)`로 `o_GpuExecCmd`에 제출하고 `op 0xB` 한 건만 건너뜁니다.
- **시행착오 및 수정 (`c46ed6d`)**:
  초기 구현은 그림자 서브뷰가 아닌 모든 `op 0x13`(`ExecuteSubView`)에서 무조건 `g_copyTab`을 통째로 비웠습니다. 실측 결과 비어 있거나 읽기/상태 변경만 하는 서브뷰까지 캐시를 날려 적중률이 떨어졌습니다. 이를 `gpu_scan_subview_effects()`로 개선해 서브뷰 내부 opcode를 스캔(`bit 0`: 텍스처 내용 변경 가능, `bit 1`: RTV/DSV 상태 변경 가능)하고, 읽기 전용/빈 서브뷰를 지나도 복사 캐시를 보존하도록 수정했습니다. (EVERCOLD BENCH 기준 `531,894`회 중 **`100,199`회 / `18.8%`** 생략)

### 4.2 `gpu_shadow_cache` (로컬 광원 동적 그림자 캐시)
- **원본 비효율**: 동일 프레임 안에서 로컬 광원 그림자 서브뷰(`VIEW_32..63`)가 똑같은 DSV, 뷰포트, 커맨드 리스트(`subEntries`, `subCount`)로 `op 4 (depth=1.0f clear) -> [op 1 SetViewport] -> op 0x13` 시퀀스를 반복 실행합니다.
- **시행착오 및 2계층 재설계 (`2dd8719` -> `be1b2eb`)**:
  초기 버전은 모든 그림자 서브뷰가 끝날 때마다 별도 백업 텍스처로 `CopyResource`를 즉시 수행했습니다. 하지만 드로우 콜이 1~2개뿐인 소형 그림자 맵에서는 텍스처 할당/복사 비용이 드로우 비용보다 커져 오히려 손해가 발생했습니다. 이를 해결하기 위해 최종 구현은 다음 2계층 구조로 동작합니다.

```cpp
// src/features/gpu_exec.h - 2계층 그림자 캐시 핵심 조건
static constexpr uint32_t kGpuShadowSlots = 32;        // VIEW_32..63
static constexpr uint32_t kGpuShadowPoolCap = 8;       // D3D11Texture2D 재사용 풀 상한
static constexpr uint32_t kGpuShadowLazyMinDraws = 16; // 16드로우 이상만 백업 복사 허용
```

1. **Zero-Copy 상주 DSV (`g_shResidentSlot`, `g_shActiveDsv`)**: 직전 서브뷰의 결과가 현재 바인딩된 DSV에 그대로 남아 있으면 텍스처 복사 없이 `op 4 + op 0x13`을 즉시 건너뜁니다.
2. **드로우 비용 게이트 + 지연 복사 + Zero-Restore SRV 스왑**: 다른 패스가 상주 DSV를 덮어쓰려는 순간 `draws >= 16`인 무거운 그림자 맵만 `g_shPool[8]`에 백업하며, 이후 `C5.0`에서 다른 슬롯이 공유 DSV를 점유 중일 때는 DSV로 `CopyResource` 복원하는 대신 풀 텍스처 SRV를 `texWrap`에 직접 교체(일치하는 VS/PS/CS SRV 캐시 무효화 동반)합니다. 리테일 실측에서 `51,976`회 적중, `18,702`회 스왑 동안 **`restores=0`**으로 복원 복사를 100% 제거했습니다. (`draws == 0`인 빈 서브뷰는 `g_gpuShadowSkippedTiny`로 즉시 제외.)
- **실측 동작**: EVERCOLD BENCH에서 소형 서브뷰 `2,404,274`건을 가볍게 건너뛰면서 풀 텍스처 단 **`2`개** 할당만으로 무거운 그림자 맵 **`3,094`회(Full 모드 `3,459`회)** 를 캐시 복원했습니다.

### 4.3 `gpu_query_dnf` (비차단 GPU 쿼리 조회)
- **원본 비효율**: `QueryRingPoll`은 `0x2000`칸 비동기 쿼리 링(3프레임 커서: `ring + 0x10014`, `+0x10018`)을 순회하며 `*(dev + 0xE0AB0)` 즉시 컨텍스트에서 `ctx->GetData(asyncObj, dst, sz, 0)`을 호출합니다. `flags = 0`은 미완료 쿼리를 만날 때마다 WDDM 드라이버 레벨에서 **암묵적 파이프라인 플러시**를 유발해 GPU/드라이버 제출 버블을 만듭니다.
- **구현 및 기아 방지 가드 (`src/features/gpu_query.h`)**:
  - `qType == 5`는 조회하지 않고 연기하며, 일반 오클루전/타임스탬프/Disjoint(`qType == 4`, 16 B) 쿼리에 `D3D11_ASYNC_GETDATA_DONOTFLUSH`를 전달해 미완료 시 플러시 없이 다음 프레임으로 넘깁니다.
  - 동일 슬롯이 연속 `kGpuQueryMaxDeferStreak = 3`회 미완료면 기아(starvation)를 막기 위해 단 1회 `flags = 0` 강제 플러시를 허용합니다.
- **실측 동작**: EVERCOLD BENCH GPU-Only에서 `ready=1,333,808`, `deferred=40,246`, **`flushes=0`** (CPU+GPU Full에서 `deferred=60,376`, **`flushes=0`**).

### 4.4 `gpu_cmd_batch` (비트마스크 기반 SRV/UAV 일괄 해제 및 뷰포트/시저 필터링)
- **원본 비효율**:
  1) `CommandSetRenderTarget`은 매 렌더 타겟 전환 시 VS(`+808`, 8슬롯), PS(`+1008`, 32슬롯), CS(`+5104`, 32슬롯) 총 72개 SRV 캐시와 최대 6개 타겟을 선형 교차 검사(`432`회)하고, 충돌하는 SRV를 1슬롯씩 개별 해제했습니다.
  2) `ExecuteCommands`의 `case 8`(`Dispatch`)과 `case 9`(`DispatchIndirect`)는 최대 8개 CS UAV(`+0x16E8`)를 루프로 돌며 `CSSetUnorderedAccessViews(slot, 1, ...)`를 개별 호출했습니다.
  3) `CommandSetViewport`와 `CommandSetRenderTarget`이 변경되지 않은 뷰포트/시저 사각형을 매번 재제출했습니다.
- **구현 (`src/features/gpu_batch.h`)**:
  - 엔진이 이미 유지하는 활성 비트마스크(VS `+992`, PS `+1768`, CS `+6056`, CS UAV `+0x17AC`)를 `_BitScanForward`로만 순회합니다.
  - 해제해야 할 슬롯들을 연속 구간 `(first, run)`으로 묶어 `VSSetShaderResources` / `PSSetShaderResources` / `CSSetShaderResources`(`kNullSrvs[32]`) 및 `CSSetUnorderedAccessViews`(`kNullUavs[8]`, `kInitCounts = {~0u...}`) 호출을 4슬롯 원자 릴레이(`SetRT`, `SetVP`, `case 8`/`case 9`)로 처리합니다.
  - 유저 모드 `RSGetViewports` / `RSGetScissorRects` 기반 dirty 필터(`gpu_apply_viewport_filtered`, `gpu_apply_scissor_filtered`, `vpSaved`, `scissorSaved`)로 중복 상태 호출을 제거하며, null-RTV/DSV 바인딩 시 `immCtx+0x17B0` 상태를 정확히 유지합니다.

```cpp
// src/features/gpu_batch.h - 연속 비트 구간 병합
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

- **실측 동작**: EVERCOLD BENCH 1회 실행당 `1,025,810 / 3,259,670` (**`31.5%`**, CPU+GPU Full `1,096,197`건)의 D3D11 UAV 언바인드 호출과 `640,815`건의 SRV 일괄 언바인드를 처리했고, 리테일 세션에서 수백만 회의 중복 뷰포트/시저 호출을 생략했습니다.

### 4.5 선택적 추가 프레임 가속(비메뉴 4종) 및 4중 자동 화질 보호
인게임 그래픽 메뉴 옵션을 낮추지 않고 **하우징 가구나 간접 조명도 숨기지 않는**(스퀘어에닉스 패치 `7.51` 표시 제한 철회 및 간접광 동작 존중) GPU 및 군중 밀집 구간용 독립 서브시스템(`src/features/gpu_perceptual.h`, `gpu_exec.h`, `skinning.h`, `SWIFTCAST_FEATURES` 외부)입니다. 모든 항목은 기본값이 **꺼짐**(`gpu_v28_shadow_throttle=0`, `gpu_v28_moving_interval=2`, `gpu_csm_far_throttle=0`, `gpu_refract_coalesce=0`, `cpu_crowd_anim_throttle=0`, `gpu_perceptual_auto_bypass=1`)이며, OFF 상태에서 수동 대기 릴레이로 설치되고 `VERIFY_EQUIVALENCE` 빌드에서는 항상 꺼집니다. (`GTAO: 고품질`을 `표준`으로 전환하던 초기 옵션은 인게임 그래픽 설정과 중복되어 `v1.3.1`에서 제거했습니다.)

1. **주변 조명 그림자 간격 조절 (`gpu_v28_shadow_throttle`)**:
   - `ShadowView28_Dispatch`가 계속 `1`을 반환하도록 유지(그림자 적용 셰이더 선택 보존)한 채 `ShadowView28_RenderSlot`(`VIEW_64..83`)을 후킹합니다.
   - 슬롯별 전용 DSV 할당(`per_slot_dsv != 0`: Retail `shadowCfg + 0x62` / Bench `+0x66`) 가드를 통과한 경우에만 동작하며, 정적 장면에서는 약 `32`프레임 분산 하트비트로 재그리기를 건너뛰고 `dirty_objs > 0`(`ShadowManager + 0x4B8`)일 때는 `2`/`3`/`4`프레임 주기로 갱신한 뒤 `dirty_objs -> 0` 전환 시 즉시 정착 렌더를 1회 수행합니다. `C5.0` 동일 프레임 재호출 가드도 포함합니다.
   - 광원 포인터, DSV 리소스, 플래그/타입, 위치/회전/스케일, 범위, `resScale` 변경 시 즉시 무효화하며, 엔진의 `0/1` 더블버퍼 `mapFrameIdx`를 락프리 단조 32비트 카운터(`frameClock`)로 변환해 사용합니다.
2. **원거리 태양 그림자 간격 조절 (`gpu_csm_far_throttle`)**:
   - `CSM` 카메라 가상 함수 `vf6`(`kShadowCsmVf6`, `T_COUNT == 27` 유지, `Camera_Base::UpdateConstants` 7바이트 프롤로그 `40 55 57 48 8D AC 24` 검증)를 후킹합니다.
   - 근거리 `CSM0`/`CSM1`은 100% `1/1` 유지하고, `CSM2`(짝수 갱신/홀수 동결)와 `CSM3`(홀수 갱신/짝수 동결)만 메인->렌더 더블버퍼 계획(`csmBufPlan[1 - (dev[+0x900] & 1)][slot]`)으로 교대 처리하며 재사용 프레임에서는 `[cam+0x10..0x9B]`를 동결하고 `UpdateConstants`를 호출합니다.
   - 깊이 아틀라스 2장에 `CopyResource` 스냅샷을 저장하고 재사용 스트립만 사전 컴파일된 `SV_Depth` 셰이더(`gpu_csm_snapshot_slot` / `gpu_csm_restore_tile`)로 복원하며, 건드린 모든 D3D11 파이프라인 상태를 저장/복원합니다.
3. **굴절 배경 중복 복사 병합 (`gpu_refract_coalesce`)**:
   - `CB.*` 반투명/굴절 패스(`CB.0..CB.C`, `(key & 0xFF000000u) == 0xCB000000u`) 내부에서 8슬롯 테이블(`g_refractTab`)로 동작합니다.
   - 첫 전체 복사는 실행하고, `src` 드로우 이후 `CB.0 -> CB.4 -> CB.8 -> CB.C` 구간에서 반복되는 동일 `(dst, dstSub, src, srcSub)` 복사는 병합하며, 모든 드로우를 100% 보존하고 `dst`에 대한 클리어/쓰기만 무효화합니다. `0xCB` 바깥 복사는 전혀 건드리지 않습니다.
4. **원거리 군중 애니메이션 간격 조절 (`cpu_crowd_anim_throttle`)**:
   - `src/features/skinning.h`(`namespace crowd_anim`, `#ifndef VERIFY_EQUIVALENCE`)에서 `dst = worldRows * (BoneModel * InvBind)`를 `crowd_build_local` + `crowd_apply_world`로 분해(`transpose4x3 == 0` 및 `1` 지원, 48 B 스트라이드 16 B 정렬 안전 로드/스토어).
   - 정적 `SRWLOCK_INIT` 기반 16샤드 x 32슬롯 지연 `HeapAlloc` 캐시(OFF 시 할당 0, 분리 시 `crowd_anim_shutdown()`에서 해제). 모든 거리에서 동일 프레임 다중 뷰 재사용(본 인덱스 범위는 `hkaPose + 0x38` 동기화 플래그 `syncWord38`와 분리해 실제 본 개수 `hkaSkeleton + 0x30`, 즉 `*(pose0) + 0x30`으로 검증한 뒤 3본 `flags0` + `ms0` 지문 비교), 뷰 공간 거리 `22m` 이상일 때만 격프레임 `1/2` 재사용하며 `worldRows`는 항상 새로 곱하고 `calcBoneFn`은 락 밖에서 호출합니다. 다중 포즈(`boneIdx >> 12 != 0`)와 `count > 256`은 안전하게 우회합니다.
- **4중 자동 원본 화질 보호 (`eval_bypass_mask` + `note_camera`)**:
  - 프레임당 1회 평가 후 `bypassCache`에 락프리 캐시해 다음 4가지 상황에서 4개 옵션 모두 자동으로 원본 `1/1` 화질을 복원하고 캐시 이력(`v28ResetGen`, `csmResetGen`, `crowdResetGen`)을 초기화합니다.
    1. **컷신** (`ShadowManager+0x1ED` 및 `EventFramework::IsInCutscene`),
    2. **단체 자세(`/gpose`)** (`UIModule::IsInGPose`),
    3. **고해상도 촬영 / Bazooka Lens** (`Device+0x7A` 리사이즈 요청, 해상도 전환, 또는 `SwapChain > ClientRect + 16 px`, `180`프레임 쿨다운),
    4. **카메라 전환** (`CullingManager+0x25B0`에서 `dot < 0.85` 또는 `|dc3w| > 3.0`, `4`프레임 쿨다운, 4개 옵션 중 하나만 켜져 있어도 동작).

---

## 5. 네이티브 NVIDIA NGX DLSS 브릿지 및 HUD 제외 RCAS

### 5.1 순정 파이프라인 역공학 구조 및 OptiScaler 자동 양보
게임이 기본으로 동봉한 `nvngx_dlss.dll`은 **`3.5.10.0`** 구버전으로, Preset C 계열에 묶여 있고 DLAA/UltraQuality/사용자 배율/Transformer 프리셋(J/K/L/M)/포스트-DLSS 선명화를 노출하지 않습니다. `src/features/gpu_dlss.h`는 외부 프록시 DLL(OptiScaler 등) 없이 게임의 네이티브 NGX 호출 경로를 직접 제어하는 독립 서브시스템입니다(`dlss_override=0` 기본 꺼짐, `SWIFTCAST_FEATURES` 외부).

#### 핵심 메모리 레이아웃 (`static_assert` 검증)
| 구조체 / 오프셋 | 필드 | 역할 |
| :--- | :--- | :--- |
| `DlssObj + 0xA0` (`0x2C B`) | `desired` (`DlssCfgBlock`) | `outW/H`, `renderW/H`, `minW/H`, `maxW/H`, `perfQuality`, `preset`, `sharpness` |
| `DlssObj + 0xCC` (`0x2C B`) | `active` (`DlssCfgBlock`) | 현재 생성된 NGX 피처 설정 블록 |
| `DlssObj + 0x158 / +0x160` | `ngxParams` / `ngxHandle` | NGX 파라미터/핸들 포인터 |
| `DlssObj + 0x181` | `flags` | `0x01=init`, `0x02=created`, `0x10=pending`, `0x20=queued` |
| `NgxD3D11DlssEvalParams + 0x00 / +0x08` | `pInColor` / `pInOutput` | 입력/출력 D3D11 리소스 (RCAS 대상은 `pInOutput`) |
| `+0x18 / +0x20` | `pInDepth` / `pInMotionVectors` | 깊이 / 모션 벡터 텍스처 |
| `+0x30 / +0x34` | `InRenderSubrectW / H` | 실제 DLSS 평가 입력 해상도(리사이즈 버그 진단에 결정적) |
| `+0x3C / +0x40` | `InMVScaleX / Y` | 모션 벡터 스케일 계수 |

후킹 대상은 4개(`NGX_Init`, `Dlss.UpdateSettings`, `Dlss.CreateFeatureCallback`, `NGX_EvalExt`), 직접 호출 헬퍼는 2개(`Dlss.QueryOptimalSettings`, `Dlss.ReleaseFeature`)입니다.
- **OptiScaler 자동 감지 및 양보 (`detect_optiscaler`)**: 후보 프록시 파일(`winmm.dll`, `dxgi.dll`, `dbghelp.dll`, `nvngx.dll`, `d3d12.dll`, `winhttp.dll`, `wininet.dll`, `version.dll`, `OptiScaler.dll`, `OptiScaler.asi`, Swiftcast 자신 제외)의 로드 모듈(비-System32/SysWOW64)과 게임 폴더 파일을 검사하되, **파일명이나 남은 `OptiScaler.ini`만 믿지 않고 순수 파일 I/O(`LoadLibrary` 미사용)로 PE Export DLL 이름과 `RT_VERSION` 리소스에 `OptiScaler`가 들어 있는지 검증**합니다. 따라서 ReShade(`dxgi.dll`, export `ReShade64.dll`)나 과거 `OptiScaler.ini` 잔여 파일에 오탐하지 않으며, 실제 OptiScaler가 있을 때만 충돌 방지를 위해 DLSS 훅을 설치하지 않고 양보합니다.

### 5.2 Driver OTA 탐색, 캐시 스테이징, 이중 모듈 로드 버그 수정
1. **순수 `KERNEL32` 지연 탐색 및 스테이징**: Driver OTA 탐색(`ensure_ota_scanned()` / `find_best_ota()`)은 **`DllMain` 로더 락 밖**(UI 스레드 시작 시 또는 첫 `hk_NgxInit`)에서 1회 실행됩니다. `C:\ProgramData\NVIDIA\NGX\models\dlss\versions\*\files\160_E658700.bin`을 스캔하고 없으면 `advapi32.dll` 동적 로드로 `HKLM\SYSTEM\CurrentControlSet\Services\nvlddmkm\NGXCore\NGXPath`의 `nvngx_dlss.dll`을 탐색합니다. PE32+ 시그니처와 `RT_VERSION`(`0xFEEF04BD`) 버전을 `CreateFileW` + `ReadFile`만으로 읽어(`LoadLibraryExW` 제거) `%LOCALAPPDATA%\Swiftcast\dlss_cache\nvngx_dlss.dll`에 복사한 뒤 `hk_NgxInit`에서 `PathListInfo`를 리다이렉트합니다. DLSS 4개 훅은 프롤로그 사전 검사 및 실패 롤백(all-or-nothing)으로 설치하며, `hk_DlssCrtCb`는 원본이 `arg`를 해제하기 전에 모든 필드를 복사합니다.
2. **이중 모듈 로드(`3.5.10.0` 선로드) 버그와 수정 (`a3141f2`)**:
   - **증상**: `dlss_override=1`, `dlss_dll_source=0 (OTA)`, `dlss_preset=11 (K)` 상태에서 게임을 재시작해도 UI에 계속 **`재시작 필요`**가 뜨고, 로그에 `ver=3.5.10.0 (Stock)`, `preset=Auto (clamped)`로 기록됨.
   - **근본 원인**: `ffxiv_dx11.exe`가 Swiftcast가 후킹하지 않는 `NVSDK_NGX_D3D11_GetFeatureRequirements`(`Retail +0x206DE40`)를 `Dlss.Init -> NGX_Init`(`+0x206DFD0`)보다 먼저 호출합니다. 이로 인해 게임 폴더의 순정 `nvngx_dlss.dll`(`3.5.10.0`)이 프로세스에 먼저 로드된 채 남고, 이후 `PathListInfo` 리다이렉트가 정상 작동해 `dlss_cache\nvngx_dlss.dll`(`310.9.16.0`)이 **추가 로드**되더라도 같은 파일명 DLL 2개가 공존합니다. 기존 `GetModuleHandleW(L"nvngx_dlss.dll")`는 파일명만 비교해 항상 먼저 로드된 `3.5.10.0`을 반환했습니다.
   - **수정**: `resolve_loaded_dlss_module()`을 도입해 스테이징된 전체 경로(`stagedDir\nvngx_dlss.dll`, 실패 시 `GetFullPathNameW` 정규화 경로)로 `GetModuleHandleW`를 먼저 조회하고, 없을 때만 파일명 폴백을 수행합니다. 또한 실제 로드 소스가 `Custom(3)`일 때 `pathLock`(`SRWLOCK`) 아래에서 `startupCustomDll`을 갱신해 타이틀 화면에서 Custom DLL을 바꿨을 때도 오판을 방지합니다.

### 5.3 무스퓨리어스 재생성 `hk_DlssUpdate` 및 버전별 프리셋 클램프
- **`self->flags |= 0x10u` 마스킹 기법**: `hk_DlssUpdate`는 원본 `o_DlssUpdate`를 호출하는 동안만 `pending` 비트(`0x10`)를 임시로 켜 둡니다. 덕분에 원본 함수는 내부 최적 해상도 테이블과 `desired` 블록을 정상 갱신하면서도, Swiftcast가 덮어쓴 `active` 블록과 다르다는 이유로 매 프레임 피처를 파괴/재생성하지 않습니다(`0` spurious releases). 원본 호출 뒤 `compute_override_cfg()` 결과를 `desired`에 쓰고, 실제로 `0x2C`바이트 `active != desired`일 때만 `o_DlssReleaseFeat`로 단 1회 재생성합니다.
- **지원 모드 (8종)**: `게임 설정`(Game), `DLAA`(`PQ=5`, 100%), `초고화질`(UltraQuality, `1/1.3 ≈ 76.9%`, 폐기된 `PQ=4` 대신 `PQ=2` 사용), `고화질`/`균형`/`성능`/`초고성능`(`o_DlssOptSet` 캐시 활용), `직접 지정`(Custom, `33~100%`, **기본값 `dlss_custom_scale=75` (`75%`)**, 순정 `Upscaler_2DB7D0`와 동일한 정수 절사 `(uint32_t)((float)outW * scale)` 및 `nearest_pq`). `동적 해상도` 고정(`DRS Lock`) 활성 시 `min = max = render`로 고정하며, NGX 내장 샤프닝은 DLSS 2.5.1+에서 폐기되었으므로 항상 `0.0f`로 두고 RCAS를 사용합니다.
- **버전별 안전 클램프 (`clamp_preset`)**:
  - `< 3.7`: `Auto (0)` 또는 `C (3)`만 허용 (`E/J/K/L/M` -> `Auto`)
  - `3.7 ~ 309.x`: `E (5)`까지 허용 (`J/K/L/M` -> `E`)
  - `310.0 ~ 310.4`: `L (12)`까지 허용 (`M (13)` -> `K (11)`)
  - `310.5+`: `M (13)`까지 전체 허용

### 5.4 `DynamicRezoType=0` 환경의 `RenderManager` 리사이즈 트리거
- **증상 (`bd32820` 이전)**: 인게임 동적 해상도가 꺼진 상태(`DynamicRezoType=0`)에서 `DLAA`(`2560x1440`)를 `Quality`(`1706x960`)로 실시간 전환하면 로그상 NGX 핸들은 `1706x960`으로 재생성되는데도 GPU 프레임 타임이 `9.58 ms`에 그대로 머물렀습니다.
- **원인 규명**: `hk_NgxEvalExt`에 `evalParams->InRenderSubrectW/H` 계측을 추가하자 실제로는 `2560x1440`이 계속 입력되고 있음이 확인되었습니다. `ffxiv_dx11.exe`(Retail 및 Bench) 역어셈블 결과 `Dlss.UpdateSettings`가 `RenderManager*` 전역(`4C 8B 3D <disp32>`, Retail `0x290D490` / Bench `0x2A25550`)과 `minH` 필드(`66 41 89 97 <disp32>`, Retail `+0x706` / Bench `+0x716`)를 직접 참조하며, `RenderManager::TickDynamicResolution`이 다음 구조로 렌더 타겟 리사이즈를 실행함을 확인했습니다.
  - `curRenderH` (`uint16_t`): `minHOff - 4` (Retail `+0x702` / Bench `+0x712`)
  - `resizeFlag` (`uint8_t`): `minHOff + 2` (Retail `+0x708` / Bench `+0x718`)
- **수정**: `resolve_gpu_dlss()`가 위 두 오프셋을 구조적으로 추출하고, `arg3 != 0`인 상태에서 `renderH` / `minH` / `maxH`가 바뀔 때(끄고 순정으로 복귀할 때 포함) `trigger_render_target_resize(wantRenderH)`를 호출합니다. 실측에서 `in=2560x1440` -> **`in=1706x960`**, GPU 프레임 타임 **`9.58 ms -> 6.985 ms` (`+34.3% FPS`)** 로 즉시 정상화되었습니다.

### 5.5 HUD 제외 포스트-DLSS FidelityFX RCAS 컴퓨트 패스
- **HUD 제외 위치 선정**: `hk_NgxEvalExt`에서 `o_NgxEvalExt` 호출 직후, 즉 UI/HUD가 그려지기 **전**에 `evalParams->pInOutput` 텍스처에 직접 CS 5.0 패스를 실행하므로 텍스트나 UI 아이콘에 과도한 링잉(halo)이 생기지 않습니다.
- **셰이더 알고리즘 (`tools/rcas.hlsl` -> `tools/compile_rcas.ps1` -> `src/features/gpu_dlss_rcas_cs.h`)**:
  - `[numthreads(16, 16, 1)]` 5탭 십자 커널 + 루마 기반 노이즈 억제(`nz`).
  - HDR `> 1.0` 영역에서 색이 클램프되지 않도록 상한을 `peakMax = max(mx4C, 1.0f)`로 계산하고, 모든 `isfinite` 및 비음수 가드를 통과한 값만 기록.
  - `motionBoost > 0`이면 `pInMotionVectors * float2(InMVScaleX, InMVScaleY)` 벡터 길이에 비례해 움직이는 피사체의 선명도를 동적으로 보강하며, `움직임 보정 == 0%`일 때는 가벼운 1-SRV `csNoMotion`(`RCAS_NO_MOTION`) 셰이더 변형을 자동 선택.
- **리소스 및 상태 캐시 보존 (`src/features/gpu_dlss_rcas.h`)**: `pInOutput`을 `scratchTex`로 복사한 뒤 영구 캐시된 `cachedOutUav`, `cachedMvSrv`와 dirty 검사 기반 `lastCb`를 재사용합니다(안정 구간에서 프레임당 뷰 생성 및 CB 맵 0회; `Dlss.ReleaseFeature` 후크에서 안전 해제). 이전 `CS`, `SRV[0..1]`, `UAV[0]`, `CB[0]` 상태를 완벽히 복원하고 기능을 끄면 임시 리소스를 즉시 해제합니다.

---

## 6. 디스플레이 및 입력 반응 지연

### 6.1 `dxgi_max_latency` (및 벤치용 `dxgi_flip`)
- **원본 동작 (Before)** 및 **병목 원인**:
  D3D11 장치는 기본 `MaximumFrameLatency`가 `3`프레임으로 동작해, GPU 부하 구간에서 렌더 큐가 2.3~2.9프레임 쌓이며 입력→화면 표시 지연이 길어집니다.
- **개선 구현 (`src/features/dxgi.h`)**:
  `D3D11CreateDevice` IAT 훅 내부에서 장치 생성 직후 `IDXGIDevice1::SetMaximumFrameLatency`를 권장값 `2`로 1회 설정합니다.

```cpp
// src/features/dxgi.h - 리테일(dxgi_flip=0)에서는 스왑체인 vtable을 전혀 건드리지 않음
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

## 7. 5탭 Direct2D 시스템 트레이 UI 및 저장소 설계

선택적 트레이 UI(`ui_tray=1`, `src/ui/ui_*.h`)는 별도 저우선순위 스레드에서 CPU 기반 Direct2D/DirectWrite `ID2D1DCRenderTarget` + GDI `BitBlt`로 그려집니다(DXGI 스왑체인/`Present` 훅 0개, RTSS 등 외부 오버레이 미부착).

- **고정 `680 x 628 DIP` 5탭 레이아웃 (`ui_state.h`, `ui_render.h`)**:
  - `기본 (TAB_BASIC)`: `성능 최적화` 마스터 토글 카드, `부문별 최적화` 5개 원클릭 토글 행(라이브 항목 + 다음 실행 항목 일괄 전환) 및 `DLSS 향상 설정` 요약/토글 행, `입력 반응 속도` 설정 카드의 3카드 구성으로 정리했습니다(하단 중복 시스템 스트립 제거). `dxgi_status()` 배지는 일반 사용자용 상태(`적용됨`/`대기 중`/`게임 기본`/`재시작 시 적용`)만 간결히 노출합니다.
  - `세부 항목 (TAB_DETAIL)`: 2열 5그룹 클릭 가능 부문 제목과 25개 개별 타일(`화면 그리기` 8종, `그래픽 카드 처리` 4종, `메모리 및 다중 작업` 3종, `캐릭터 애니메이션` 4종, `지형 및 충돌` 6종)을 전문용어 없는 평이한 명칭과 툴팁으로 제공합니다.
  - `추가 가속 (TAB_BOOST)`: `680 x 628 DIP` 안에 경고 배너 포함 시에도 모두 들어가는 5카드 구성(`g_boostCard[0..4]`)입니다. 상단 안내 카드(혼동되는 우상단 꺼짐 배지 제거, `anyBoostOn && bMask != 0`일 때만 `원본 화질 보호 중` 강조 배지 표시)와 비메뉴 선택 옵션 4개 카드(`주변 조명 그림자 간격 조절` + `2`/`3`/`4프레임` 주기 선택, `원거리 태양 그림자 간격 조절`, `굴절 배경 중복 복사 병합`, `원거리 군중 애니메이션 간격 조절`)로 구성됩니다. 무손실 마스터 토글, 일괄 토글, 전역 단축키와 분리되어 있으며 2단계 기본값 복원 시 4개 모두 `0`(주기 `2`)으로 초기화됩니다.
  - `DLSS (TAB_DLSS)`: `DLSS 버전`(`드라이버 최신`/`게임 순정`/`파일 선택` + 찾아보기), `동적 해상도`(`해상도 고정 (권장)`/`게임 설정 따름`), 8종 화질 및 배율 모드, `렌더링 해상도 배율`(`33~100%`, 기본 `75%`), `화질 프리셋`(`자동`/`C`/`E`/`J`/`K`/`L`/`M`), `화면 선명화 (UI 제외)`(`선명도` / `움직임 보정`, `%` 정수 단위 표기), 실시간 상태 안내(`OptiScaler 감지`, `재시작 필요`, 활성 해상도).
  - `정보 (TAB_INFO)`: 버전/언어(`자동`/`한국어`/`English`), 로그 폴더 열기, 진단 정보 복사, 2단계 기본값 복원, 프로그램 정보/고지. `SOURCE_HASH`, `AOB 27/27`, 원시 DXGI 큐 카운터(`before`/`applied`/`flip`/`wantLat`), 체감 가속 상태/카운터, 감지된 OptiScaler 파일명 및 덮어쓴 모듈명 같은 내부 기술 지표는 일반 화면을 어지럽히지 않도록 `진단 정보 복사`(`format_diag()`)와 로그 파일에만 수록합니다.
- **타일별 활동 점 (`feat_seen` / `feat_activity`)**: 64바이트 캐시 라인으로 분리된 플래그를 락/원자 연산 없이 read-then-write(`if (!seen) seen = 1`)로 표시하고 UI 스레드가 1초 주기로 읽어 녹색/회색 점으로 나타냅니다.
- **네이티브 클릭 통과 토스트 및 전역 단축키**: `UpdateLayeredWindow` 기반 `WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED` Direct2D 팝업으로 시작 상태 요약과 전역 단축키(`ui_hotkey=ctrl+shift+f12` 기본, `none` 비활성화, `ui_toast=0` 전체 끄기) 알림을 포커스 탈취 없이 즉시 표시합니다.
- **테스트 격리**: `ui_selftest` 실행 시(`g_test == true`) `WM_MOUSEMOVE`는 합성 태그(`kTestMouseTag`)만 허용하고 `WM_KEYDOWN`은 물리 `VK_SHIFT`/`VK_CONTROL` 상태를 차단해 백그라운드 데스크톱 입력에 의한 플래키 실패를 방지합니다. 또한 `dlss_selftest.exe --no-game`은 헤드리스 CI에서 `kernel32.dll` PE64 파싱, 프리셋 클램프, 합성 리사이즈, OptiScaler 감지기, WARP D3D11 RCAS를 검증합니다.
- **통합 저장소 (`%LOCALAPPDATA%\Swiftcast`)**: `swiftcast.ini`(**UTF-16LE BOM**으로 다국어 경로 손실 방지, `cfg_ver=3`), `swiftcast_logs`, `dlss_cache`를 모두 `%LOCALAPPDATA%\Swiftcast` 아래에 두어 `game` 폴더에는 `version.dll` 1개만 남습니다(`SWIFTCAST_INI` 환경변수로 재정의 가능; 최초 실행 시 기존 `<dllDir>\swiftcast.ini` 1회 자동 마이그레이션). 기존 전체 `v1.1.0` INI(CPU 20개 키 존재, `cfg_ver < 2`)는 GPU 4종 + `bone_spinlock`을, 전체 `v1.2.0` INI(24개 키 존재, `cfg_ver == 2`)는 `bone_spinlock`만 기본 ON으로 활성화하며 기존 사용자 설정은 보존합니다(부분 벤치용 INI는 생략된 키를 모두 `0`, 체감 가속 opt-in 키는 항상 기본 `0` 유지).

---

## 8. 실측 성능 및 오버헤드 검증 요약

### 8.1 EVERCOLD BENCH 순수 최적화 3자 비교 (`2560x1440`, `dlss_override=0`, `nvngx_dlss.dll 3.5.10.0`, `dxgi_flip=0`, `dxgi_max_latency=0`)
초반 `5~10s` 빈 로딩 화면의 2,000+ FPS 프레임 수 편차를 배제하기 위해 공식 `ls.dat` 결과와 PresentMon 본편 `15~395s` 실렌더 구간을 함께 기록했습니다(`AvgGpuClock 2873~2875 MHz`).

| 지표 | Vanilla (순정) | GPU-Only (GPU 4종 ON) | CPU+GPU Full (CPU 20 + GPU 4 ON) |
| :--- | ---: | ---: | ---: |
| **공식 Score (`ls.dat`)** | **30,043** | **30,577** (`+534` / `+1.78%`) | **32,618** (`+2,575` / **`+8.57%`**) |
| **공식 Avg / Min FPS (`ls.dat`)** | 163.89 / 81 | 166.66 (`+1.69%`) / 81 | **176.32 (`+7.58%`) / 87 (`+7.4%`)** |
| **본편 Avg FPS (`15~395s`)** | 178.05 (`5.616 ms`) | 180.15 (`5.551 ms`, `+1.18%`) | **191.32 (`5.227 ms`, `+7.45%`)** |
| **본편 1% Low (`P99`)** | 92.1 FPS (`10.85 ms`) | 93.2 FPS (`10.73 ms`) | **103.2 FPS (`9.69 ms`, `+12.1%`)** |
| **본편 Avg CPUBusy / GPUBusy** | 4.69 / 5.24 ms | 4.68 / **5.17 ms (`-1.3%`)** | **4.00 ms (`-14.7%`) / 5.09 ms (`-2.9%`)** |
| **전체 Avg GPU Util / Peak VRAM** | 89.5% / 5,198 MiB | 89.3% / **5,112 MiB (`-86 MiB`)** | **93.7% (`+4.2%p`) / 5,070 MiB (`-128 MiB`)** |
| **병목 (`GPU-BOUND` / `CPU+MIXED`)** | 235 s / 165 s | 230 s / 165 s | **335 s (`+100 s`) / 60 s (`-63.6%`)** |

- **GPU 4종 카운터(GPU-Only)**: `gpu_copy_elided=100,199 / 531,894 (18.8%)`, `gpu_shadow_hits=3,094 (allocs=2, skipped_tiny=2,404,274)`, `gpu_query_deferred=40,246 (flushes=0)`, `gpu_batch_uav_saved=1,025,810 / 3,259,670 (31.5%)`.
- **병목 전환 효과**: `CPU+GPU Full`에서 `CPU/SUBMIT-BOUND + MIXED` 시간이 `165 s -> 60 s (-63.6%)`로 줄며 후반 전투 구간(`355-375s`)이 100% GPU-BOUND로 전환되었습니다(`149.7~159.7 -> 216.5~249.5 FPS`). `DisplayLatency`는 순수 비교를 위해 `dxgi_max_latency=0`을 꺼둔 영향으로 GPU 큐가 차오른 수치이며(`22.48 -> 25.44 ms`), 기본값(`2`) 사용 시 해소됩니다.

### 8.2 리테일 클라이언트 실내 1440p GPU 100% 구간 네이티브 NGX DLSS 비교 (`OTA 310.9.16.0`, 20s 고정 시점)

| 설정 | 입력 -> 출력 해상도 | Avg FPS | Avg Frametime | 1% Low | 전력 |
| :--- | :--- | ---: | ---: | ---: | ---: |
| `DLAA + Preset E (CNN)` | `2560x1440 -> 2560x1440` | 106.38 | 9.40 ms | 100.5 FPS | 167.7 W |
| `DLAA + Preset K (Transformer)` | `2560x1440 -> 2560x1440` | **106.59** | **9.382 ms** | 101.9 FPS | 179.2 W |
| `DLAA + Preset M (Transformer 310.5+)` | `2560x1440 -> 2560x1440` | 85.08 | 11.75 ms (`+2.17 ms`) | 81.2 FPS | 201.6 W |
| `DLAA + Preset K + RCAS 20%` | `2560x1440 -> 2560x1440` | 105.51 | 9.478 ms (**RCAS `+0.096 ms`**) | 100.3 FPS | 181.3 W (`+2.1 W`) |
| `Quality + Preset K` | `1706x960 -> 2560x1440` | **143.16 (`+34.3%`)** | **6.985 ms (`-2.397 ms`)** | **132.7 FPS (`+30.2%`)** | 171.7 W (`-7.5 W`) |

### 8.3 리테일 1440p DLAA 실측 비교: 도시 군중 CPU 병목 vs 실내 조명 GPU 병목
RTX 5070 환경(`2560x1440` DLAA, 25초 PresentMon + Tier-3 `gpu_probe` 베이스라인) 기준 실측 결과입니다.

**하우징 실내 (GPU 100% 병목, 활성 `VIEW_28` 조명 14개, Tier-3 `gpu_probe` `VIEW_28` 단독 비중 = `1.976 ms/f`)**

| 구성 | 평균 FPS (`ms`) | 1% Low | 0.1% Low | Max Spike | Display / GPU 지연 |
| :--- | ---: | ---: | ---: | ---: | ---: |
| Vanilla (`DLSS 3.5.10`, Lat 3) | `104.50` (`9.569 ms`) | `97.5 FPS` | `85.1 FPS` | `22.22 ms` | `46.46 / 28.67 ms` |
| 무손실 `25/25` (`DLSS 310.9.16` K + RCAS 20%, Lat 2) | `101.29` (`9.873 ms`) | `93.2 FPS` | `91.0 FPS` | `11.20 ms` (`-49.6%`) | `37.89 / 19.75 ms` |
| 무손실 `25/25` + **`VIEW_28` 단독** (실시간 토글, `GTAO: 고품질` 유지) | **`87 -> 112 FPS` (`+28.7%`, `-2.56 ms/f`)** | `-` | `-` | `-` | `-` |
| *(과거 `v1.3.0`: `VIEW_28` + GTAO 표준 전환, 25s PresentMon)* | *`138.59` (`7.216 ms`, 무손실 대비 `+36.8%` / 바닐라 대비 `+32.6%`)* | *`133.4 FPS` (`+43.1%`)* | *`121.6 FPS`* | *`8.74 ms` (`-60.7%`)* | *`29.94 (-35.6%) / 14.43 ms (-49.7%)`* |

과거 `v1.3.0` 측정에서 단축된 **`2.657 ms/f`**는 Tier-3 `gpu_probe`가 측정한 `VIEW_28 + GTAO` 합계(`2.602 ms`)와 `0.05 ms` 이내로 일치했으며, `/gpose` 진입 시 `745`프레임 동안 원본 `1/1` 화질 자동 복원이 동작함을 실측 확인했습니다. `v1.3.1`에서 인게임 옵션과 중복되던 GTAO 전환을 제거한 뒤에도 `VIEW_28` 단독으로 실내 상승분의 대부분(`87 -> 112 FPS`, `+28.7%`)을 유지합니다.

**림사 로민사 에테라이트 광장 (낮 시간대 군중 CPU 병목, `VIEW_28 = 0.015 ms`)**

| 구성 | 평균 FPS (`ms`) | 1% Low | 0.1% Low | CPU / GPU Busy | Display 지연 |
| :--- | ---: | ---: | ---: | ---: | ---: |
| Vanilla | `90.81` (`11.012 ms`) | `67.7 FPS` | `44.3 FPS` | `10.93 / 6.43 ms` | `19.82 ms` |
| 무손실 `25/25` (추가 가속 OFF) | **`155.02` (`6.451 ms`, `+70.7%`)** | **`116.6 FPS` (`+72.2%`)** | **`65.6 FPS` (`+48.1%`)** | **`6.39 (-41.5%) / 6.03 ms`** | **`12.45 ms` (`-37.2%`)** |

- **추가 가속이 선택 옵션(opt-in)인 이유**: 낮 시간대 야외 도시 광장처럼 `CPUBusy > GPUBusy`이고 `VIEW_28` 비용이 `0.015 ms`에 불과한 구간에서는 무손실 CPU/GPU 최적화가 `+70.7%` 상승을 담당합니다. 반면 하우징 실내나 조명 밀집 GPU 포화 구간에서는 `VIEW_28` 단독으로 추가 `+28.7%` FPS를 확보하며 컷신과 `/gpose`에서는 자동으로 원본 `1/1` 화질로 복귀합니다.
- **실측 세션 텔레메트리 (`v1.3.1` 기준 `27/27` AOB 타겟, `v1.3.0` 베이스라인 fallback `0`)**: `gpu_shadow_cache`는 `51,976`회 적중 / `18,702`회 SRV 스왑 동안 **`restores=0`**, `staging_pool`은 **`99.75%` 히트율**(`8,371,987` hits, `20,638` misses, `0` overflows), `posttick`은 감사 `222`회 실패 `0`건을 기록했습니다.

---

## 고지

Swiftcast는 비공식 팬메이드 도구이며, SQUARE ENIX CO., LTD. 및 그 계열사와 제휴, 보증, 후원, 승인 등 어떠한 관계도 없습니다.

FINAL FANTASY는 Square Enix Holdings Co., Ltd.의 등록 상표입니다.<br>
FINAL FANTASY XIV © SQUARE ENIX CO., LTD. All Rights Reserved.<br>
그 밖의 모든 상표는 각 소유자의 자산입니다.
