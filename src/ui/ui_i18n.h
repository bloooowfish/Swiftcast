#pragma once

namespace ui {

enum LangMode : int { LANG_AUTO = 0, LANG_EN = 1, LANG_KO = 2, LANG_COUNT = 3 };

static int g_langMode = LANG_AUTO;        // ui_lang=auto|en|ko
static wchar_t g_iniPath[MAX_PATH];       // where auto-save writes (%LOCALAPPDATA%\Swiftcast\swiftcast.ini; tests: temp file)

// ---------------------------------------------------------------- language helpers
static inline bool is_ko()
{
    if (g_langMode == LANG_KO) return true;
    if (g_langMode == LANG_EN) return false;
    return PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_KOREAN;
}
static const wchar_t* lang_ini_val(int m)
{
    return m == LANG_EN ? L"en" : m == LANG_KO ? L"ko" : L"auto";
}
static void load_lang()
{
    wchar_t v[16] = {};
    GetPrivateProfileStringW(L"swiftcast", L"ui_lang", L"auto", v, ARRAYSIZE(v), g_iniPath);
    if (_wcsicmp(v, L"en") == 0) g_langMode = LANG_EN;
    else if (_wcsicmp(v, L"ko") == 0) g_langMode = LANG_KO;
    else g_langMode = LANG_AUTO;
}

// ---------------------------------------------------------------- string table
struct FeatText { const wchar_t* name; const wchar_t* desc; };
struct FeatTextTable {
#define SWIFTCAST_FT_FIELD(E, fld, ...) FeatText fld;
    SWIFTCAST_FEATURES(SWIFTCAST_FT_FIELD)
#undef SWIFTCAST_FT_FIELD
};
static_assert(sizeof(FeatTextTable) == sizeof(FeatText) * F_COUNT && alignof(FeatTextTable) == alignof(FeatText), "FeatTextTable layout");

struct LangStrings {
    const wchar_t* trayTipFmt;
    const wchar_t* menuStatusFmt;
    const wchar_t* menuOpen;
    const wchar_t* menuLogs;
    const wchar_t* menuHideSub;
    const wchar_t* menuHideConfirm;
    const wchar_t* balloonFirstRunHkFmt;
    const wchar_t* balloonFirstRunNoHk;
    const wchar_t* balloonHkOnFmt;
    const wchar_t* balloonHkOffFmt;
    const wchar_t* balloonStartupActiveFmt;
    const wchar_t* balloonStartupOff;
    const wchar_t* balloonStartupAttentionFmt;

    const wchar_t* tilePatternMismatch;
    const wchar_t* tileInstallFailed;
    const wchar_t* tileOverwritten;
    const wchar_t* tileOverwrittenByFmt;
    const wchar_t* tileDisabled;
    const wchar_t* tileNextLaunchOn;
    const wchar_t* tileOn;
    const wchar_t* tileOff;
    const wchar_t* tileNextLaunchOff;
    const wchar_t* actSeen;
    const wchar_t* actIdle;

    const wchar_t* dxgiActive;
    const wchar_t* dxgiPending;
    const wchar_t* dxgiDefault;

    const wchar_t* btnTurnAllOff;
    const wchar_t* btnTurnAllOn;
    const wchar_t* pillAttentionFmt;
    const wchar_t* pillMismatchFmt;
    const wchar_t* pillActiveFmt;
    const wchar_t* pillAllOff;

    const wchar_t* tabGeneral;
    const wchar_t* tabDetails;
    const wchar_t* tabBoost;
    const wchar_t* tabDlss;
    const wchar_t* tabInfo;

    const wchar_t* bannerMismatchFmt;
    const wchar_t* btnCheckReleases;

    const wchar_t* masterPillAttentionFmt;
    const wchar_t* masterPillMismatchFmt;
    const wchar_t* masterPillRestart;
    const wchar_t* masterPillPartialFmt;
    const wchar_t* masterTitle;
    const wchar_t* masterDesc;
    const wchar_t* masterHotkeyFmt;
    const wchar_t* basicSecTitle;
    const wchar_t* basicSecHint;
    const wchar_t* basicBtnDetails;
    const wchar_t* basicBtnDlss;
    const wchar_t* basicDlssOffSub;
    const wchar_t* basicDlssDrsLocked;
    const wchar_t* basicDlssDrsGame;
    const wchar_t* basicDlssSharpOnFmt;
    const wchar_t* basicDlssSharpMotionFmt;
    const wchar_t* basicDlssSharpOffFmt;

    const wchar_t* latTitle;
    const wchar_t* latDefault;
    const wchar_t* latDesc;
    const wchar_t* latHintPending;
    const wchar_t* latHintRec;

    const wchar_t* badgeOverwritten;
    const wchar_t* badgeFailed;
    const wchar_t* badgeMismatch;
    const wchar_t* badgeRestart;
    const wchar_t* badgeDisabled;
    const wchar_t* detailHoverHint;
    const wchar_t* grpRender;
    const wchar_t* grpGpu;
    const wchar_t* grpMem;
    const wchar_t* grpAnim;
    const wchar_t* grpTerrain;
    const wchar_t* grpCountFmt;

    const wchar_t* verVerifyFmt;
    const wchar_t* lblVersion;
    const wchar_t* lblLanguage;
    const wchar_t* langAuto;
    const wchar_t* troubleTitle;
    const wchar_t* troubleDesc;
    const wchar_t* btnOpenLogs;
    const wchar_t* btnCopyDiag;
    const wchar_t* btnResetDefaults;
    const wchar_t* btnResetConfirm;
    const wchar_t* infoTrayHint;
    const wchar_t* aboutTitle;
    const wchar_t* aboutDisclaimer;
    const wchar_t* aboutTrademark;
    const wchar_t* aboutCopyright;
    const wchar_t* btnGitHub;

    const wchar_t* msgAutoSaveFail;
    const wchar_t* msgMasterOn;
    const wchar_t* msgMasterOff;
    const wchar_t* msgTileOn;
    const wchar_t* msgTileOff;
    const wchar_t* msgNextLaunch;
    const wchar_t* msgLatencySaved;
    const wchar_t* msgLangSaved;
    const wchar_t* msgCopied;
    const wchar_t* msgCopyFail;
    const wchar_t* msgReset;
    const wchar_t* msgResetArm;
    const wchar_t* msgAllOn;
    const wchar_t* msgAllOff;
    const wchar_t* msgAllNextOn;
    const wchar_t* msgAllNextOff;
    const wchar_t* msgGrpOnFmt;
    const wchar_t* msgGrpOffFmt;
    const wchar_t* msgGrpNextOnFmt;
    const wchar_t* msgGrpNextOffFmt;
    const wchar_t* msgSaved;

    // DLSS tab
    const wchar_t* dlssTitle;
    const wchar_t* dlssPillOff;
    const wchar_t* dlssPillConflict;
    const wchar_t* dlssPillMismatch;
    const wchar_t* dlssPillRestart;
    const wchar_t* dlssPillStandby;
    const wchar_t* dlssPillActiveFmt;
    const wchar_t* dlssStatusConflict;
    const wchar_t* dlssStatusActiveFmt;
    const wchar_t* dlssStatusOtaReadyFmt;
    const wchar_t* dlssStatusCustomReadyFmt;
    const wchar_t* dlssStatusNoOta;
    const wchar_t* dlssHintRestart;
    const wchar_t* dlssHintInstant;
    const wchar_t* dlssHintOff;
    const wchar_t* dlssHintConflict;
    const wchar_t* dlssHintMismatch;
    const wchar_t* dlssSrcTitle;
    const wchar_t* dlssSrcOta;
    const wchar_t* dlssSrcStock;
    const wchar_t* dlssSrcCustom;
    const wchar_t* dlssBtnBrowse;
    const wchar_t* dlssDrsTitle;
    const wchar_t* dlssDrsLock;
    const wchar_t* dlssDrsGame;
    const wchar_t* dlssModeTitle;
    const wchar_t* dlssModes[8];
    const wchar_t* dlssScaleTitle;
    const wchar_t* dlssPresetTitle;
    const wchar_t* dlssPresetAuto;
    const wchar_t* dlssPresetGuide;
    const wchar_t* dlssRcasTitle;
    const wchar_t* dlssRcasSharp;
    const wchar_t* dlssRcasMotion;
    const wchar_t* dlssRcasDesc;
    const wchar_t* msgDlssSaved;
    const wchar_t* msgDlssRestart;
    const wchar_t* msgDlssCustomFmt;
    const wchar_t* msgDlssBadDll;

    // Extra Boost (opt-in perceptual GPU) tab
    const wchar_t* boostTitle;
    const wchar_t* boostPillOff;
    const wchar_t* boostPillActive;
    const wchar_t* boostPillProtected;
    const wchar_t* boostDesc;
    const wchar_t* boostHint;
    const wchar_t* boostV28Title;
    const wchar_t* boostV28Desc;
    const wchar_t* boostV28IvTitle;
    const wchar_t* boostV28IvLabels[3];
    const wchar_t* boostGtaoTitle;
    const wchar_t* boostGtaoDesc;
    const wchar_t* boostProtectTitle;
    const wchar_t* boostProtectModes;
    const wchar_t* boostStatsFmt;
    const wchar_t* boostStateReady;
    const wchar_t* boostStateOn;
    const wchar_t* boostStateOff;
    const wchar_t* boostStateSkipped;
    const wchar_t* boostStateOverwritten;
    const wchar_t* boostStateStandby;
    const wchar_t* msgBoostSaved;
    const wchar_t* msgBoostUnavailable;

    FeatTextTable feat;
};

constexpr bool lang_complete(const LangStrings& l)
{
    const bool uiOk = l.trayTipFmt && l.menuStatusFmt && l.menuOpen && l.menuLogs && l.menuHideSub && l.menuHideConfirm
        && l.balloonFirstRunHkFmt && l.balloonFirstRunNoHk && l.balloonHkOnFmt && l.balloonHkOffFmt
        && l.balloonStartupActiveFmt && l.balloonStartupOff && l.balloonStartupAttentionFmt
        && l.tilePatternMismatch && l.tileInstallFailed && l.tileOverwritten && l.tileOverwrittenByFmt && l.tileDisabled
        && l.tileNextLaunchOn && l.tileOn && l.tileOff && l.tileNextLaunchOff && l.actSeen && l.actIdle
        && l.dxgiActive && l.dxgiPending && l.dxgiDefault
        && l.btnTurnAllOff && l.btnTurnAllOn && l.pillAttentionFmt && l.pillMismatchFmt && l.pillActiveFmt && l.pillAllOff
        && l.tabGeneral && l.tabDetails && l.tabBoost && l.tabDlss && l.tabInfo
        && l.bannerMismatchFmt && l.btnCheckReleases
        && l.masterPillAttentionFmt && l.masterPillMismatchFmt && l.masterPillRestart && l.masterPillPartialFmt
        && l.masterTitle && l.masterDesc && l.masterHotkeyFmt
        && l.basicSecTitle && l.basicSecHint && l.basicBtnDetails && l.basicBtnDlss
        && l.basicDlssOffSub && l.basicDlssDrsLocked && l.basicDlssDrsGame
        && l.basicDlssSharpOnFmt && l.basicDlssSharpMotionFmt && l.basicDlssSharpOffFmt
        && l.latTitle && l.latDefault && l.latDesc && l.latHintPending && l.latHintRec
        && l.badgeOverwritten && l.badgeFailed && l.badgeMismatch && l.badgeRestart && l.badgeDisabled && l.detailHoverHint
        && l.grpRender && l.grpGpu && l.grpMem && l.grpAnim && l.grpTerrain && l.grpCountFmt
        && l.verVerifyFmt && l.lblVersion && l.lblLanguage && l.langAuto
        && l.troubleTitle && l.troubleDesc && l.btnOpenLogs && l.btnCopyDiag && l.btnResetDefaults && l.btnResetConfirm && l.infoTrayHint
        && l.aboutTitle && l.aboutDisclaimer && l.aboutTrademark && l.aboutCopyright && l.btnGitHub
        && l.msgAutoSaveFail && l.msgMasterOn && l.msgMasterOff && l.msgTileOn && l.msgTileOff
        && l.msgNextLaunch && l.msgLatencySaved && l.msgLangSaved && l.msgCopied && l.msgCopyFail
        && l.msgReset && l.msgResetArm && l.msgAllOn && l.msgAllOff && l.msgAllNextOn && l.msgAllNextOff
        && l.msgGrpOnFmt && l.msgGrpOffFmt && l.msgGrpNextOnFmt && l.msgGrpNextOffFmt && l.msgSaved
        && l.dlssTitle && l.dlssPillOff && l.dlssPillConflict && l.dlssPillMismatch && l.dlssPillRestart
        && l.dlssPillStandby && l.dlssPillActiveFmt && l.dlssStatusConflict && l.dlssStatusActiveFmt
        && l.dlssStatusOtaReadyFmt && l.dlssStatusCustomReadyFmt && l.dlssStatusNoOta && l.dlssHintRestart && l.dlssHintInstant
        && l.dlssHintOff && l.dlssHintConflict && l.dlssHintMismatch && l.dlssSrcTitle && l.dlssSrcOta && l.dlssSrcStock
        && l.dlssSrcCustom && l.dlssBtnBrowse && l.dlssDrsTitle && l.dlssDrsLock && l.dlssDrsGame
        && l.dlssModeTitle && l.dlssModes[0] && l.dlssModes[1] && l.dlssModes[2] && l.dlssModes[3]
        && l.dlssModes[4] && l.dlssModes[5] && l.dlssModes[6] && l.dlssModes[7]
        && l.dlssScaleTitle && l.dlssPresetTitle && l.dlssPresetAuto && l.dlssPresetGuide
        && l.dlssRcasTitle && l.dlssRcasSharp && l.dlssRcasMotion && l.dlssRcasDesc
        && l.msgDlssSaved && l.msgDlssRestart && l.msgDlssCustomFmt && l.msgDlssBadDll
        && l.boostTitle && l.boostPillOff && l.boostPillActive && l.boostPillProtected
        && l.boostDesc && l.boostHint && l.boostV28Title && l.boostV28Desc
        && l.boostV28IvTitle && l.boostV28IvLabels[0] && l.boostV28IvLabels[1] && l.boostV28IvLabels[2]
        && l.boostGtaoTitle && l.boostGtaoDesc && l.boostProtectTitle && l.boostProtectModes
        && l.boostStatsFmt && l.boostStateReady && l.boostStateOn && l.boostStateOff
        && l.boostStateSkipped && l.boostStateOverwritten && l.boostStateStandby
        && l.msgBoostSaved && l.msgBoostUnavailable;
#define SWIFTCAST_FT_CHK(E, fld, ...) && l.feat.fld.name && l.feat.fld.desc
    return uiOk SWIFTCAST_FEATURES(SWIFTCAST_FT_CHK);
#undef SWIFTCAST_FT_CHK
}

} // namespace ui

#include "lang/en.h"
#include "lang/ko.h"

namespace ui {

static_assert(lang_complete(kLangEn), "kLangEn is missing translation entries");
static_assert(lang_complete(kLangKo), "kLangKo is missing translation entries");

static inline const LangStrings& S() { return is_ko() ? kLangKo : kLangEn; }
static inline const FeatText& feat_text(int f) { return reinterpret_cast<const FeatText*>(&S().feat)[f]; }

} // namespace ui
