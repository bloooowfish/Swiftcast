#pragma once

namespace ui {

static constexpr LangStrings kLangKo = {
    // 트레이 메뉴, 툴팁 및 알림
    .trayTipFmt             = L"Swiftcast %hs - 최적화 %d/%d 켜짐",
    .menuStatusFmt          = L"Swiftcast %hs - %d/%d 켜짐",
    .menuOpen               = L"설정 열기",
    .menuLogs               = L"로그 폴더 열기",
    .menuHideSub            = L"트레이 아이콘 숨기기",
    .menuHideConfirm        = L"숨기기 (다음 실행 시 다시 표시)",
    .balloonFirstRunHkFmt   = L"최적화가 실행 중입니다. 트레이 아이콘을 클릭해 설정을 열거나 %s로 전환할 수 있습니다.",
    .balloonFirstRunNoHk    = L"최적화가 실행 중입니다. 트레이 아이콘을 클릭해 설정을 열 수 있습니다.",
    .balloonHkOnFmt         = L"CPU 최적화 켜짐 (%s)",
    .balloonHkOffFmt        = L"CPU 최적화 꺼짐 (%s)",
    .balloonStartupActiveFmt    = L"실행 중 (%d/%d 켜짐)",
    .balloonStartupOff          = L"실행됨 (CPU 최적화 꺼짐)",
    .balloonStartupAttentionFmt = L"확인 필요 (%d/%d 켜짐, %d개 건너뜀)",

    // 타일 상태 라벨 및 태그
    .tilePatternMismatch    = L"패턴 불일치 (건너뜀)",
    .tileInstallFailed      = L"설치 실패 (로그 참조)",
    .tileOverwritten        = L"다른 모드가 덮어씀",
    .tileOverwrittenByFmt   = L"다른 모드가 덮어씀 (%s)",
    .tileDisabled           = L"시작 시 꺼짐",
    .tileNextLaunchOn       = L"다음 실행부터 켜짐",
    .tileOn                 = L"켜짐",
    .tileOff                = L"꺼짐 (원본 코드)",
    .tileNextLaunchOff      = L"다음 실행부터 꺼짐",
    .actSeen                = L"최근 1초 동안 실행됨",
    .actIdle                = L"최근 1초 동안 호출 없음",

    // DXGI 상태
    .dxgiActiveFmt          = L"적용됨 (%d → %d)",
    .dxgiPending            = L"대기 중",
    .dxgiDefault            = L"기본값 유지",

    // 헤더
    .btnTurnAllOff          = L"모두 끄기",
    .btnTurnAllOn           = L"모두 켜기",
    .pillAttentionFmt       = L"주의 필요 %d",
    .pillMismatchFmt        = L"패치 확인 %d",
    .pillActiveFmt          = L"정상 작동 (%d/%d)",
    .pillAllOff             = L"모두 꺼짐",

    // 탭
    .tabGeneral             = L"기본",
    .tabDetails             = L"세부 항목",
    .tabInfo                = L"정보",

    // 패치 불일치 배너
    .bannerMismatchFmt      = L"게임 업데이트로 기능 %d개를 사용할 수 없습니다. 새 버전을 확인하세요.",
    .btnCheckReleases       = L"새 버전 확인",

    // 기본 탭
    .masterPillAttentionFmt = L"주의 %d",
    .masterPillMismatchFmt  = L"패치 확인 %d",
    .masterPillRestart      = L"재시작 시 적용",
    .masterPillPartialFmt   = L"일부 적용 %d/%d",
    .masterTitle            = L"CPU 최적화",
    .masterDesc             = L"프레임 저하를 유발하는 CPU 연산 병목을 줄여 성능을 높입니다.",
    .masterHotkeyFmt        = L"전역 단축키: %s",

    .latTitle               = L"입력 반응 속도",
    .latDefault             = L"게임 기본",
    .latDesc                = L"미리 쌓는 프레임을 줄여 조작 응답 지연을 낮춥니다.",
    .latHintPending         = L"변경 사항은 자동 저장되며, 다음 실행부터 적용됩니다. (권장: 2)",
    .latHintRec             = L"'2'를 권장하며, 변경 시 다음 실행부터 적용됩니다.",

    // 세부 항목 탭
    .badgeOverwritten       = L"덮어씀",
    .badgeFailed            = L"설치 실패",
    .badgeMismatch          = L"패치 미일치",
    .badgeRestart           = L"재시작 적용",
    .badgeDisabled          = L"시작 시 꺼짐",
    .detailHoverHint        = L"항목에 마우스를 올리거나 포커스를 옮기면 설명이 표시됩니다. 스위치는 즉시 적용됩니다.",
    .grpRender              = L"화면 그리기",
    .grpMem                 = L"메모리 및 스레드",
    .grpAnim                = L"캐릭터 애니메이션",
    .grpTerrain             = L"지형 및 충돌",
    .grpCountFmt            = L"%d/%d 켜짐",

    // 정보 탭
    .verVerifyFmt           = L"%hs (검증용)",
    .lblVersion             = L"버전",
    .lblLanguage            = L"언어",
    .langAuto               = L"자동",
    .troubleTitle           = L"문제 해결",
    .troubleDesc            = L"문제가 있으면 로그를 열거나 진단 정보를 복사하세요.",
    .btnOpenLogs            = L"로그 폴더 열기",
    .btnCopyDiag            = L"진단 정보 복사",
    .btnResetDefaults       = L"기본값 복원",
    .btnResetConfirm        = L"복원 확인",
    .infoTrayHint           = L"트레이 아이콘을 숨겨도 최적화는 계속 유지됩니다.",
    .aboutTitle             = L"프로그램 정보",
    .aboutDisclaimer        = L"비공식 팬메이드 도구이며, SQUARE ENIX CO., LTD.와 어떠한 관계도 없습니다.",
    .aboutTrademark         = L"FINAL FANTASY는 Square Enix Holdings Co., Ltd.의 등록 상표입니다.",
    .aboutCopyright         = L"FINAL FANTASY XIV © SQUARE ENIX CO., LTD. All Rights Reserved.",
    .btnGitHub              = L"GitHub",

    // 하단 푸터 안내 메시지
    .msgAutoSaveFail        = L"자동 저장 실패 - 폴더 권한을 확인하세요",
    .msgMasterOn            = L"CPU 최적화를 켰습니다 (저장됨)",
    .msgMasterOff           = L"CPU 최적화를 껐습니다 (저장됨)",
    .msgTileOn              = L"켰습니다 (즉시 적용 및 저장됨)",
    .msgTileOff             = L"껐습니다 (원본 코드 실행 및 저장됨)",
    .msgNextLaunch          = L"저장됨 (다음 실행부터 적용)",
    .msgLatencySaved        = L"저장됨 (지연 설정은 다음 실행부터 적용)",
    .msgLangSaved           = L"언어가 변경되어 저장되었습니다",
    .msgCopied              = L"진단 정보를 클립보드에 복사했습니다",
    .msgCopyFail            = L"클립보드 복사에 실패했습니다",
    .msgReset               = L"권장 설정으로 복원 및 저장되었습니다",
    .msgResetArm            = L"3초 안에 한 번 더 누르면 권장 설정으로 복원합니다",
    .msgAllOn               = L"모든 최적화를 켜고 저장했습니다",
    .msgAllOff              = L"모든 최적화를 끄고 저장했습니다",
    .msgSaved               = L"설정이 저장되었습니다",

    // 기능별 이름 및 설명
    .feat = {
        .sst         = {L"지형 삼각형 사전 선별",        L"닿지 않는 지형 삼각형을 본 계산 전에 빠르게 걸러냅니다."},
        .icm         = {L"재질 충돌 일괄 판정",          L"재질별 지형 충돌 검사를 여러 개씩 묶어 계산합니다."},
        .posttick    = {L"렌더 목록 데이터 미리 읽기",   L"화면 갱신 목록을 순회하기 전에 필요한 데이터를 미리 불러옵니다."},
        .q40         = {L"동작 회전값 빠른 복원",        L"압축된 캐릭터 관절 회전 데이터를 고속으로 풀어냅니다."},
        .q32         = {L"모션 연결 회전값 일괄 복원",   L"애니메이션 보간에 쓰이는 회전 데이터를 묶어서 복원합니다."},
        .occl        = {L"가려진 오브젝트 빠른 판별",    L"건물이나 지형 뒤에 가려 안 보이는 물체를 빠르게 걸러냅니다."},
        .occlSnap    = {L"가려짐 행렬 미리 복사",        L"가시성 판정 전 필요한 행렬을 따로 모아 워커 간 경합을 줄입니다."},
        .pcbWrap     = {L"충돌 작업 버퍼 빠른 비우기",   L"지형 충돌 판정에 쓰는 임시 작업 공간을 빠르게 초기화합니다."},
        .pcbDecode   = {L"지형 정점 일괄 압축 해제",     L"압축된 지형 꼭짓점 좌표를 한 번에 풀어냅니다."},
        .raySphere   = {L"광선-구 충돌 거리 계산 생략",  L"불필요한 제곱근 연산 없이 광선과 구의 충돌을 판별합니다."},
        .pose        = {L"캐릭터 자세 및 뼈대 계산 가속", L"캐릭터 뼈대 자세 복사와 계층 변환 계산을 고속 처리합니다."},
        .cmdSort     = {L"그리기 명령 정렬 최적화",      L"화면 그리기 명령의 정렬 속도를 개선합니다."},
        .rayTri      = {L"광선-삼각형 다중 판정",        L"광선과 지형 삼각형의 교차 검사를 여러 개씩 병렬로 판정합니다."},
        .allocLock   = {L"메모리 할당 잠금 시간 단축",   L"메모리 할당과 해제 시 잠금 유지 구간을 줄여 경합을 완화합니다."},
        .ptSkipIdle  = {L"쉬는 렌더 알림 건너뛰기",      L"할 일이 없는 그래픽 자원 알림을 순회 목록에서 생략합니다."},
        .chainWake   = {L"작업 스레드 연쇄 깨우기",      L"대기 중인 작업 스레드를 한꺼번에 깨우지 않고 순차 분배합니다."},
        .stagingPool = {L"임시 전송 버퍼 재사용",        L"GPU로 데이터를 넘기는 임시 전송 버퍼를 풀로 재사용합니다."},
        .frustum     = {L"시야 영역 오브젝트 일괄 판정", L"화면 시야 범위 안에 들어오는 물체를 고속으로 추려냅니다."},
        .cullOpt     = {L"가시성 슬롯 정리 및 탐색 가속", L"사용한 슬롯만 선택적으로 비우고 고속 탐색으로 순회합니다."},
        .skinning    = {L"캐릭터 스키닝 행렬 일괄 계산", L"움직이는 캐릭터의 관절 행렬 변환 루프를 일괄 처리합니다."},
    },
};

} // namespace ui
