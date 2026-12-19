#pragma once

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

// 設定ウィンドウのタブ分割実装間で共有する内部定数・描画ヘルパー

namespace ndglass::settings_internal {

inline constexpr wchar_t kSettingsWindowClass[] = L"NDGlassSettingsWindow_v3";
inline constexpr wchar_t kSidebarClass[] = L"NDGlassSettingsSidebar_v2";
inline constexpr wchar_t kPaneFadeOverlayClass[] = L"NDGlassPaneFadeOverlay_v1";
inline constexpr wchar_t kRangeSliderClass[] = L"NDGlassDualRangeSlider_v3";
inline constexpr wchar_t kAutoNdSliderClass[] = L"NDGlassAutoNdLiveSlider_v1";
inline constexpr wchar_t kTimelineChartClass[] = L"NDGlassTimelineChart_v1";
inline constexpr wchar_t kAppRuleListClass[] = L"NDGlassAppRuleList_v1";
inline constexpr wchar_t kConfirmWindowClass[] = L"NDGlassMinConfirmWindow_v3";

inline constexpr UINT WM_APP_START_MIN_CONFIRM = WM_APP + 50;
inline constexpr UINT WM_APP_CONFIRM_FORCE_CANCEL = WM_APP + 51;
inline constexpr UINT WM_APP_UPDATE_CHECK_DONE = WM_APP + 52;
inline constexpr UINT WM_APP_DOWNLOAD_PROGRESS = WM_APP + 53;
inline constexpr UINT WM_APP_DOWNLOAD_DONE = WM_APP + 54;
inline constexpr UINT WM_APP_PANE_FINISH_TRANSITION = WM_APP + 55;

inline constexpr int kTabGeneral = 0;
inline constexpr int kTabAutoNd = 1;
inline constexpr int kTabTimeline = 2;
inline constexpr int kTabAppRules = 3;
inline constexpr int kTabAbout = 4;

// UClock と完全同一のカード角丸・枠線定数
inline constexpr int kContentCardRadiusPx = 4;
inline constexpr COLORREF kContentCardBorderColor = RGB(224, 224, 224);

// コントロール ID（全般）
inline constexpr int kIdSliderStep = 2003;
inline constexpr int kIdChkSmooth = 2004;
inline constexpr int kIdChkAutoStart = 2005;
inline constexpr int kIdChkFullscreenBypass = 2006;
inline constexpr int kIdCmbTrayStyle = 2007;
inline constexpr int kIdBtnResetDefaults = 2010;
inline constexpr int kIdBtnClose = 2011;
inline constexpr int kIdLblCopyright = 2012;

// タブ 1: オート ND
inline constexpr int kIdChkAutoNdEnabled = 2030;
inline constexpr int kIdChkAutoNdLearn = 2031;
inline constexpr int kIdChkAutoNdLearnTime = 2039;
inline constexpr int kIdChkAutoNdSlowBrighten = 2040;
inline constexpr int kIdChkAutoNdSched = 2032;
inline constexpr int kIdCmbAutoNdStart = 2033;
inline constexpr int kIdCmbAutoNdEnd = 2034;
inline constexpr int kIdBtnAutoNdLearnNow = 2037;
inline constexpr int kIdBtnAutoNdResetLearn = 2038;

// タブ 2: タイムライン
inline constexpr int kIdBtnTimelineExport = 2045;
inline constexpr int kIdBtnTimelineImport = 2046;
inline constexpr int kIdBtnTimelineResetCurve = 2047;

// タブ 3: アプリ別ルール
inline constexpr int kIdChkAppRulesEnabled = 2050;
inline constexpr int kIdListAppRules = 2051;
inline constexpr int kIdCmbAppRuleProc = 2052;
inline constexpr int kIdEdtAppRuleTitle = 2058;
inline constexpr int kIdCmbAppRuleTrigger = 2053;
inline constexpr int kIdCmbAppRuleAction = 2054;
inline constexpr int kIdCmbAppRuleBrightness = 2055;
inline constexpr int kIdBtnAppRuleSave = 2056;
inline constexpr int kIdBtnAppRuleDelete = 2057;

// タイマー ID
inline constexpr UINT_PTR kAutoNdLiveTimerId = 20;
inline constexpr UINT kAutoNdLiveTimerMs = 500;
inline constexpr UINT_PTR kTimelineClockTimerId = 21;
inline constexpr UINT kTimelineClockTimerMs = 30000;

// タブ 4: NDGlass について
inline constexpr int kIdAboutIconBox = 2018;
inline constexpr int kIdAboutVersionLabel = 2019;
inline constexpr int kIdAboutDescLabel = 2020;
inline constexpr int kIdLinkGitHub = 2021;
inline constexpr int kIdBtnCheckUpdate = 2022;
inline constexpr int kIdBtnDownloadUpdate = 2023;
inline constexpr int kIdBtnOpenReleases = 2024;
inline constexpr int kIdAboutStatusText = 2025;
inline constexpr int kIdBtnOpenIni = 2026;

// 下限変更 5 秒確認ダイアログ
inline constexpr int kIdConfirmSave = 2101;
inline constexpr int kIdConfirmRevert = 2102;
inline constexpr UINT_PTR kConfirmTimerId = 1;
inline constexpr int kConfirmCountdownSeconds = 5;

inline int ClampInt(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

// 符号付き時間帯補正を小数第 1 位まで整形する（整数ちょうどなら .0 を省略、0 なら ±0）
inline std::wstring FormatSignedTenthWide(double v) {
    const int tenths = static_cast<int>(std::lround(v * 10.0));
    if (tenths == 0) {
        return L"\u00B10";
    }
    const int absT = (tenths < 0) ? -tenths : tenths;
    wchar_t buf[32]{};
    if ((absT % 10) == 0) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%s%d", (tenths < 0) ? L"-" : L"+", absT / 10);
    } else {
        std::swprintf(buf, ARRAYSIZE(buf), L"%s%d.%d", (tenths < 0) ? L"-" : L"+", absT / 10, absT % 10);
    }
    return std::wstring(buf);
}

inline int ScaleByDpi(int logicalPx, UINT dpi) {
    return MulDiv(logicalPx, static_cast<int>(dpi), 96);
}

// UClock とまったく同じシステムフォント生成 (SPI_GETNONCLIENTMETRICS)
inline HFONT CreateUClockStyleFont(UINT dpi, int num, int denom, int weightOverride, bool underline) {
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0) != FALSE) {
        LOGFONTW lf = ncm.lfMessageFont;
        lf.lfHeight = -MulDiv(num, static_cast<int>(dpi), denom);
        if (weightOverride > 0) {
            lf.lfWeight = weightOverride;
        }
        lf.lfUnderline = underline ? TRUE : FALSE;
        return CreateFontIndirectW(&lf);
    }
    return CreateFontW(
        -MulDiv(num, static_cast<int>(dpi), denom),
        0, 0, 0, (weightOverride > 0) ? weightOverride : FW_NORMAL, FALSE, underline ? TRUE : FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Yu Gothic UI"
    );
}

inline void AddRoundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float radius) {
    const float maxR = (std::min)(w, h) * 0.5f;
    const float r = std::clamp(radius, 0.0f, maxR);
    if (r <= 0.0f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    const float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

// 下限変更時の 5 秒カウントダウン安全確認ダイアログを表示する（マウス直接クリックのみ確定）
bool ShowMinGainConfirmDialog(
    HINSTANCE hInstance,
    HWND parentHwnd,
    int newMinPercent,
    int oldMinPercent,
    UINT dpi,
    HWND* outActiveDialogHwnd,
    bool* outCancelledByEmergency
);

} // namespace ndglass::settings_internal
