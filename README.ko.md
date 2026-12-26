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

- **파일 하나로 간편한 설치와 제거**: 원본 게임 파일을 건드리지 않고 `game` 폴더에는 `version.dll` 하나만 두며, 설정과 로그는 `%LocalAppData%\Swiftcast`에 따로 보관합니다.
- **화질과 판정은 그대로, 25종 무손실 최적화**: 그래픽 옵션을 낮추지 않고 대도시나 대규모 전투에서 헛도는 CPU 및 그래픽 카드 중복 연산만 정리합니다.
- **실내 조명과 인파 구간용 추가 가속 (선택 기능)**: 하우징 가구나 조명을 숨기지 않고 그림자, 배경 복사, 원거리 군중의 갱신 간격만 조절해 추가 프레임을 확보하며, 컷신과 `/gpose` 촬영 중에는 자동으로 원본 화질을 복원합니다.
- **최신 DLSS 적용 및 UI 제외 선명화 (선택 기능)**: 별도 업스케일러 모드 없이 드라이버의 최신 DLSS, `DLAA` 및 렌더링 배율 고정, 글자나 메뉴가 깨지지 않는 3D 화면 전용 선명화를 바로 조절할 수 있습니다.
- **입력 지연 완화 및 실시간 제어**: 화면 대기 프레임을 줄여 조작 밀림을 완화하고, 트레이 설정 창이나 `Ctrl+Shift+F12` 단축키로 게임 도중 즉시 켜고 끌 수 있습니다.

## 설치 및 사용법

> 게임을 종료한 상태에서 진행하세요. 게임 폴더에 이미 다른 모드의 `version.dll`이 있다면 덮어쓰지 마세요.

1. [Releases](https://github.com/bloooowfish/Swiftcast/releases/latest)(또는 상단 다운로드 버튼)에서 최신 압축 파일을 받아 `version.dll`을 파이널 판타지 XIV의 `game` 폴더에 복사합니다.
2. 게임을 실행하면 `%LocalAppData%\Swiftcast` 아래에 권장 설정과 로그 폴더가 자동 생성되고, 우측 하단 알림으로 작동 상태를 잠깐 알려 줍니다.
3. 시스템 트레이의 **Swiftcast** 아이콘을 열어 실행 중에 각 최적화 항목, 입력 반응 속도, `추가 가속`, `DLSS`, 언어를 바로 바꿀 수 있습니다.
4. 게임 중 언제든 `Ctrl+Shift+F12` 단축키로 **성능 최적화** 전체를 즉시 켜고 끌 수 있습니다.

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
