<div align="center">

# Swiftcast

[English](README.md) | **한국어**

![Platform](https://img.shields.io/badge/platform-Windows%20x64-0078D6?style=flat-square&logo=windows)
[![CI](https://github.com/bloooowfish/Swiftcast/actions/workflows/ci.yml/badge.svg)](https://github.com/bloooowfish/Swiftcast/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/bloooowfish/Swiftcast?style=flat-square)](https://github.com/bloooowfish/Swiftcast/releases)
[![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support-FF5E5B?style=flat-square&logo=ko-fi&logoColor=white)](https://ko-fi.com/blooowfish)

파이널 판타지 XIV가 더 효율적으로 돌아가게 해 주는 경량 최적화 도구입니다.

<br>

<a href="https://github.com/bloooowfish/Swiftcast/releases/latest">
  <img src="docs/download-ko.svg" alt="Swiftcast 최신 릴리즈 다운로드 (Windows x64)" width="420">
</a>

</div>

---

<p align="center">
  <img src="docs/PREVIEW.webp" alt="Swiftcast 미리보기" width="800">
</p>

## 주요 특징

- **간편한 설치와 제거**: 디스크상의 게임 파일을 수정하지 않고 바로 적용할 수 있습니다.
- **25종 무손실 CPU 및 GPU 파이프라인 최적화**: CPU 병목 21종(충돌, 애니메이션, 컬링, 명령 정렬, 할당자 및 관절 스핀락 대기 완화, 워커 연쇄 기상, 락프리 스테이징 풀)에 더해 출력 픽셀이 비트 단위로 동일한 D3D11 GPU 파이프라인 최적화 4종(`gpu_copy_dedup`, `gpu_shadow_cache`, `gpu_query_dnf`, `gpu_cmd_batch`)을 기본 제공합니다.
- **선택적 추가 프레임 가속(비메뉴 4종) 및 자동 원본 화질 보호**: 4개 옵션 모두 기본값은 꺼짐(`gpu_v28_shadow_throttle=0`, `gpu_csm_far_throttle=0`, `gpu_refract_coalesce=0`, `cpu_crowd_anim_throttle=0`)입니다. 인게임 그래픽 메뉴 옵션을 낮추지 않으며, 하우징 가구나 간접 조명을 숨기지도 않습니다(패치 `7.51` 표시 제한 철회 및 간접광 동작 존중). 대신 변화 없는 주변 조명 그림자, 원거리 태양/달 그림자(`CSM2`/`CSM3`), 같은 프레임의 굴절 배경 중복 복사(`CB.0..CB.C`), 원거리(`22m` 이상) 군중 관절 계산의 갱신 간격을 조절해 추가 프레임을 확보하며, 컷신, 단체 자세(`/gpose`), 고해상도 촬영, 카메라 전환 중에는 자동으로 원본 화질을 복원합니다.
- **네이티브 NVIDIA NGX DLSS 브릿지 및 HUD 제외 화면 선명화 (선택 옵션)**: 외부 업스케일러 프록시 DLL 없이 `드라이버 최신`(`310+`), `게임 순정`, 사용자 지정 `파일 선택`(`nvngx_dlss.dll`) 전환과 화질 프리셋(`C`/`E`/`J`/`K`/`L`/`M`), 화질 및 배율 모드(`DLAA` / `초고화질` / `고화질`~`초고성능` / `직접 지정 33~100%, 기본 75%`), `동적 해상도` 고정(`해상도 고정 (권장)`), UI 글자나 메뉴를 건드리지 않는 `화면 선명화 (UI 제외)`(포스트-DLSS FidelityFX RCAS + 움직임 보정)를 제공합니다(`dlss_override=0` 기본 꺼짐).
- **입력 반응 속도 개선 옵션**: 스왑체인 `Present`나 `ResizeBuffers`를 후킹하지 않고 DXGI 선행 프레임 큐만 제한(`dxgi_max_latency=2` 권장)합니다.
- **5탭 실시간 Direct2D 트레이 UI**: `기본`(`성능 최적화`, 5개 `부문별 최적화`, `DLSS 향상 설정` 요약, `입력 반응 속도`), `세부 항목`(5개 부문 일괄 토글 및 25개 개별 타일), `추가 가속`(비메뉴 선택 가속 4종 토글 및 보호 상태 배지), 실시간 `DLSS` 탭, 문제 해결 및 진단 복사(`정보`)를 제공하며 `%LocalAppData%\Swiftcast`에 설정, 로그, DLSS 캐시를 통합 관리합니다.

## 설치 및 사용법

> 게임을 종료한 상태에서 진행하세요. 게임 폴더에 이미 다른 모드의 `version.dll`이 있다면 덮어쓰지 마세요.

1. [Releases](https://github.com/bloooowfish/Swiftcast/releases/latest)(또는 상단 다운로드 버튼)에서 최신 압축 파일을 받아 `version.dll`을 파이널 판타지 XIV의 `game` 폴더에 복사합니다.
2. 게임을 실행하면 첫 실행 시 권장 설정이 담긴 `swiftcast.ini`와 `swiftcast_logs` 폴더가 `%LocalAppData%\Swiftcast` 아래에 자동 생성됩니다(이전 버전에서 `game` 폴더에 있던 `swiftcast.ini`는 첫 실행 시 자동으로 옮겨지며, 게임 폴더에는 `version.dll`만 남습니다). 매 실행 시 우측 하단 알림으로 동작 상태를 안내합니다(`ui_toast=0`으로 끌 수 있습니다).
3. 시스템 트레이의 **Swiftcast** 아이콘을 열어 실행 중에 기능을 켜고 끄거나 언어, 입력 반응 속도, `추가 가속`, `DLSS 향상 설정`을 바꿀 수 있습니다.
4. 게임 중 언제든 `Ctrl+Shift+F12` 단축키로 **성능 최적화** 전체를 바로 켜고 끌 수 있습니다(`swiftcast.ini`의 `ui_hotkey`로 변경 가능하며, `ui_hotkey=none`으로 비활성화할 수 있습니다).

### 제거

게임을 종료한 뒤 `game` 폴더에서 `version.dll`을 삭제하면 즉시 원래 상태로 돌아갑니다. 저장된 설정과 로그까지 삭제하려면 `%LocalAppData%\Swiftcast` 폴더도 삭제하세요.

## 호환성 및 주의사항

- **이용 약관**: 런타임에 게임 클라이언트 메모리를 패치하므로 서비스 약관상 위험이 따릅니다.
- **파일명 충돌 방지**: 릴리즈 배포본은 `version.dll`로 제공되므로 XivAlexander(`dinput8.dll`), ReShade(`dxgi.dll`), OptiScaler(`winmm.dll`)와 파일명이 겹치지 않습니다.
- **OptiScaler 공존**: `game` 폴더에 OptiScaler가 감지되면 충돌 방지를 위해 `DLSS 향상 설정`만 자동으로 비활성화되며, 나머지 25종 무손실 최적화와 `추가 가속` 옵션은 그대로 동작합니다.
- **Dalamud 플러그인**: 특정 플러그인이 동일한 게임 함수를 후킹하거나 패턴 검사해 충돌할 경우 해당 항목만 끄면 됩니다.

## 빌드 및 상세 문서

- 전체 빌드 (전체 DLL 변형 + 오프라인 셀프테스트 21종 / 43회 검증): `.\scripts\build.ps1`
- 릴리즈 단일 DLL 빌드 (`out\perf\version.dll`): `.\scripts\build.ps1 -ReleaseOnly`
- 오프라인 전체 검증 실행: `.\scripts\run_offline_tests.ps1`

각 최적화의 원본 코드 비효율과 실제 코드/SIMD 기반 개선 원리는 기술 상세 문서([한국어](docs/DEVELOPMENT.ko.md) | [English](docs/DEVELOPMENT.md))를 참고하세요.

## 크레딧

개발 과정에서 아래 프로젝트를 참고했습니다. 두 프로젝트의 코드는 Swiftcast에 포함되어 있지 않습니다.

- [FFXIVClientStructs](https://github.com/aers/FFXIVClientStructs): 게임 클라이언트 구조체와 함수 이름 분석 자료
- [Dalamud](https://github.com/goatcorp/Dalamud): 후킹 방식과 플러그인 호환성 검토

## 라이선스

Swiftcast는 [MIT 라이선스](LICENSE)로 배포됩니다.

## 고지

Swiftcast는 비공식 팬메이드 도구이며, SQUARE ENIX CO., LTD. 및 그 계열사와 제휴, 보증, 후원, 승인 등 어떠한 관계도 없습니다.

FINAL FANTASY는 Square Enix Holdings Co., Ltd.의 등록 상표입니다.<br>
FINAL FANTASY XIV © SQUARE ENIX CO., LTD. All Rights Reserved.<br>
그 밖의 모든 상표는 각 소유자의 자산입니다.
