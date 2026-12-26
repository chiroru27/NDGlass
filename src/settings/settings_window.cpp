#include "../settings_window.h"
#include "settings_internal.h"

#include <windows.h>
#include <objidl.h>
#include <commctrl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <vsstyle.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "../config.h"
#include "../dimmer.h"
#include "../resource_ids.h"

namespace ndglass {

using namespace settings_internal;

namespace {

const wchar_t* ResolveFluentIconFontName() {
    static const wchar_t* cached = []() -> const wchar_t* {
        Gdiplus::FontFamily fluent(L"Segoe Fluent Icons");
        if (fluent.IsAvailable()) {
            return L"Segoe Fluent Icons";
        }
        return L"Segoe MDL2 Assets";
    }();
    return cached;
}

// UClock と完全同一の右ペイン角丸カード描画（背景塗り＋1px アンチエイリアス枠線）
void DrawRoundedCard(
    HDC hdc,
    const RECT& rc,
    COLORREF fillColor,
    COLORREF borderColor,
    int radiusPx,
    bool fillInterior
) {
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (hdc == nullptr || w <= 2 || h <= 2) {
        return;
    }

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    const float x = static_cast<float>(rc.left) + 0.5f;
    const float y = static_cast<float>(rc.top) + 0.5f;
    const float fw = static_cast<float>(w) - 1.0f;
    const float fh = static_cast<float>(h) - 1.0f;
    const float r = static_cast<float>((std::max)(0, radiusPx));

    Gdiplus::GraphicsPath path;
    AddRoundedRectPath(path, x, y, fw, fh, r);

    if (fillInterior) {
        Gdiplus::SolidBrush fillBrush(Gdiplus::Color(
            255, GetRValue(fillColor), GetGValue(fillColor), GetBValue(fillColor)));
        g.FillPath(&fillBrush, &path);
    }

    Gdiplus::Pen borderPen(
        Gdiplus::Color(255, GetRValue(borderColor), GetGValue(borderColor), GetBValue(borderColor)),
        1.0f);
    g.DrawPath(&borderPen, &path);
}

// 標準トラックバーを WS_VISIBLE 切替・WM_PRINT なしでオフスクリーン描画する（画面描画漏れを防止）
void PaintTrackBarOffscreen(HWND trackbarHwnd, HDC hdc, HBRUSH bgBrush) {
    RECT clientRc{};
    if (!GetClientRect(trackbarHwnd, &clientRc)) {
        return;
    }
    if (bgBrush != nullptr) {
        FillRect(hdc, &clientRc, bgBrush);
    }

    RECT chanRc{};
    RECT thumbRc{};
    SendMessageW(trackbarHwnd, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&chanRc));
    SendMessageW(trackbarHwnd, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumbRc));

    HTHEME hTheme = OpenThemeData(trackbarHwnd, L"TRACKBAR");
    if (hTheme != nullptr) {
        if (chanRc.right > chanRc.left && chanRc.bottom > chanRc.top) {
            DrawThemeBackground(hTheme, hdc, TKP_TRACK, TRS_NORMAL, &chanRc, nullptr);
        }
        if (thumbRc.right > thumbRc.left && thumbRc.bottom > thumbRc.top) {
            DrawThemeBackground(hTheme, hdc, TKP_THUMBBOTTOM, TUBS_NORMAL, &thumbRc, nullptr);
        }
        CloseThemeData(hTheme);
    } else {
        if (chanRc.right > chanRc.left && chanRc.bottom > chanRc.top) {
            HBRUSH trackBr = CreateSolidBrush(RGB(212, 216, 224));
            if (trackBr != nullptr) {
                FillRect(hdc, &chanRc, trackBr);
                DeleteObject(trackBr);
            }
        }
        if (thumbRc.right > thumbRc.left && thumbRc.bottom > thumbRc.top) {
            HBRUSH thumbBr = CreateSolidBrush(RGB(0, 120, 212));
            if (thumbBr != nullptr) {
                FillRect(hdc, &thumbRc, thumbBr);
                DeleteObject(thumbBr);
            }
        }
    }
}

std::wstring FormatBytesSimple(uint64_t bytes) {
    wchar_t buf[64]{};
    if (bytes >= 1024ULL * 1024ULL) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%.0f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::swprintf(buf, ARRAYSIZE(buf), L"%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

} // namespace

// ============================================================================
// SettingsWindow 本体（UClock と完全同一の UI・アニメーション・3 段 About 構造）
// ============================================================================

SettingsWindow::~SettingsWindow() {
    CloseIfOpen();
    StopWorkerThreads();
}

int SettingsWindow::Scale(int logicalPx) const {
    return ScaleByDpi(logicalPx, dpi_);
}

void SettingsWindow::StopWorkerThreads() {
    updateCancel_.Cancel();
    std::thread t1;
    std::thread t2;
    {
        std::lock_guard<std::mutex> lock(workerMutex_);
        if (checkThread_.joinable()) {
            t1 = std::move(checkThread_);
        }
        if (downloadThread_.joinable()) {
            t2 = std::move(downloadThread_);
        }
    }
    if (t1.joinable()) {
        t1.join();
    }
    if (t2.joinable()) {
        t2.join();
    }
}

void SettingsWindow::OpenOrActivate(
    HINSTANCE hInstance,
    int minGainPercent,
    int maxGainPercent,
    int stepPercent,
    bool smoothTransition,
    bool fullscreenBypass,
    bool autoStartEnabled,
    TrayIconStyle trayIconStyle,
    bool appRulesEnabled,
    bool showAppRuleInContextMenu,
    const std::vector<AppRule>& appRules,
    const AutoNdSettings& autoNdSettings,
    const IdleDimSettings& idleDimSettings,
    SettingsCallbacks callbacks
) {
    // 5 秒間の下限変更確認ダイアログ表示中は状態を上書きせず確認画面を前面へ戻す
    if (confirmInProgress_) {
        if (activeConfirmHwnd_ != nullptr && IsWindow(activeConfirmHwnd_)) {
            ShowWindow(activeConfirmHwnd_, SW_SHOWNORMAL);
            SetForegroundWindow(activeConfirmHwnd_);
        }
        return;
    }

    hInstance_ = hInstance;
    confirmedMin_ = minGainPercent;
    displayMin_ = minGainPercent;
    currentMax_ = maxGainPercent;
    currentStep_ = stepPercent;
    currentSmooth_ = smoothTransition;
    currentFullscreenBypass_ = fullscreenBypass;
    currentAutoStart_ = autoStartEnabled;
    currentTrayStyle_ = trayIconStyle;
    currentAppRulesEnabled_ = appRulesEnabled;
    currentShowAppRuleInMenu_ = showAppRuleInContextMenu;
    currentAppRules_ = appRules;
    currentAutoNd_ = autoNdSettings;
    currentIdleDim_ = idleDimSettings;
    callbacks_ = std::move(callbacks);

    if (hwnd_ != nullptr && IsWindow(hwnd_)) {
        SyncValues(minGainPercent, maxGainPercent, stepPercent, smoothTransition, fullscreenBypass, autoStartEnabled, trayIconStyle, appRulesEnabled, showAppRuleInContextMenu, appRules, autoNdSettings, idleDimSettings);
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd_);
        return;
    }

    static bool controlsInitialized = false;
    if (!controlsInitialized) {
        INITCOMMONCONTROLSEX icc = {};
        icc.dwSize = sizeof(icc);
        icc.dwICC = ICC_BAR_CLASSES | ICC_STANDARD_CLASSES | ICC_UPDOWN_CLASS;
        InitCommonControlsEx(&icc);

        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInstance_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.hIcon = LoadIconW(hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON));
        wc.hIconSm = LoadIconW(hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON));
        wc.lpszClassName = kSettingsWindowClass;
        RegisterClassExW(&wc);

        WNDCLASSEXW swc = {};
        swc.cbSize = sizeof(swc);
        swc.style = CS_HREDRAW | CS_VREDRAW;
        swc.lpfnWndProc = SidebarProc;
        swc.hInstance = hInstance_;
        swc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        swc.lpszClassName = kSidebarClass;
        RegisterClassExW(&swc);

        WNDCLASSEXW fwc = {};
        fwc.cbSize = sizeof(fwc);
        fwc.style = CS_HREDRAW | CS_VREDRAW;
        fwc.lpfnWndProc = PaneFadeOverlayProc;
        fwc.hInstance = hInstance_;
        fwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        fwc.lpszClassName = kPaneFadeOverlayClass;
        RegisterClassExW(&fwc);

        WNDCLASSEXW rwc = {};
        rwc.cbSize = sizeof(rwc);
        rwc.style = CS_HREDRAW | CS_VREDRAW;
        rwc.lpfnWndProc = RangeSliderProc;
        rwc.hInstance = hInstance_;
        rwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        rwc.lpszClassName = kRangeSliderClass;
        RegisterClassExW(&rwc);

        WNDCLASSEXW awc = {};
        awc.cbSize = sizeof(awc);
        awc.style = CS_HREDRAW | CS_VREDRAW;
        awc.lpfnWndProc = AutoNdSliderProc;
        awc.hInstance = hInstance_;
        awc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        awc.lpszClassName = kAutoNdSliderClass;
        RegisterClassExW(&awc);

        WNDCLASSEXW twc = {};
        twc.cbSize = sizeof(twc);
        twc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        twc.lpfnWndProc = TimelineChartProc;
        twc.hInstance = hInstance_;
        twc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        twc.lpszClassName = kTimelineChartClass;
        RegisterClassExW(&twc);

        WNDCLASSEXW lwc = {};
        lwc.cbSize = sizeof(lwc);
        lwc.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        lwc.lpfnWndProc = AppRuleListProc;
        lwc.hInstance = hInstance_;
        lwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        lwc.lpszClassName = kAppRuleListClass;
        RegisterClassExW(&lwc);

        controlsInitialized = true;
    }

    updateCancel_.Reset();
    dpi_ = GetDpiForSystem();
    if (dpi_ == 0) {
        dpi_ = 96;
    }

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_COMPOSITED;

    RECT rc = { 0, 0, Scale(662), Scale(562) };
    AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, dpi_);
    const int winW = rc.right - rc.left;
    const int winH = rc.bottom - rc.top;

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT workArea{};
    if (GetMonitorInfoW(hMon, &mi)) {
        workArea = mi.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    }
    const int x = workArea.left + ((workArea.right - workArea.left) - winW) / 2;
    const int y = workArea.top + ((workArea.bottom - workArea.top) - winH) / 2;

    hwnd_ = CreateWindowExW(
        exStyle,
        kSettingsWindowClass,
        L"NDGlass - 設定",
        style,
        x,
        y,
        winW,
        winH,
        nullptr,
        nullptr,
        hInstance_,
        this
    );

    if (hwnd_ != nullptr) {
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        UpdateWindow(hwnd_);
        SetForegroundWindow(hwnd_);
    }
}

void SettingsWindow::SyncValues(
    int minGainPercent,
    int maxGainPercent,
    int stepPercent,
    bool smoothTransition,
    bool fullscreenBypass,
    bool autoStartEnabled,
    TrayIconStyle trayIconStyle,
    bool appRulesEnabled,
    bool showAppRuleInContextMenu,
    const std::vector<AppRule>& appRules,
    const AutoNdSettings& autoNdSettings,
    const IdleDimSettings& idleDimSettings
) {
    confirmedMin_ = minGainPercent;
    if (dragTarget_ == DragTarget::None) {
        displayMin_ = minGainPercent;
        currentMax_ = maxGainPercent;
    }
    currentStep_ = stepPercent;
    currentSmooth_ = smoothTransition;
    currentFullscreenBypass_ = fullscreenBypass;
    currentAutoStart_ = autoStartEnabled;
    currentTrayStyle_ = trayIconStyle;
    currentAppRulesEnabled_ = appRulesEnabled;
    currentShowAppRuleInMenu_ = showAppRuleInContextMenu;
    currentAppRules_ = appRules;
    currentIdleDim_ = idleDimSettings;

    const int draggingTargetApl = currentAutoNd_.targetApl;
    const auto draggingTimeOffsets = currentAutoNd_.timeOffsets;
    currentAutoNd_ = autoNdSettings;
    if (autoNdDragging_ || timelineDragSlot_ >= 0) {
        // ドラッグ中はユーザー操作中のつまみ・ポイント位置を維持する
        currentAutoNd_.targetApl = draggingTargetApl;
        currentAutoNd_.timeOffsets = draggingTimeOffsets;
    }

    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }

    suppressControlEvents_ = true;
    SendMessageW(sliderStep_, TBM_SETPOS, TRUE, currentStep_);
    SendMessageW(chkSmooth_, BM_SETCHECK, currentSmooth_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkFullscreenBypass_, BM_SETCHECK, currentFullscreenBypass_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkAutoStart_, BM_SETCHECK, currentAutoStart_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(cmbTrayStyle_, CB_SETCURSEL, static_cast<WPARAM>(ClampInt(static_cast<int>(currentTrayStyle_), 0, 3)), 0);
    SendMessageW(chkAppRulesEnabled_, BM_SETCHECK, currentAppRulesEnabled_ ? BST_CHECKED : BST_UNCHECKED, 0);
    if (chkShowAppRuleInMenu_ != nullptr) {
        SendMessageW(chkShowAppRuleInMenu_, BM_SETCHECK, currentShowAppRuleInMenu_ ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    RefreshAppRulesList();
    UpdateLabels();
    UpdateAutoNdUi();
    UpdateTimelineUi();
    UpdatePowerSaveUi();
    suppressControlEvents_ = false;
    if (rangeSlider_ != nullptr) {
        InvalidateRect(rangeSlider_, nullptr, FALSE);
    }
}

void SettingsWindow::CancelPendingConfirm(bool causedByEmergencyReset) {
    if (activeConfirmHwnd_ != nullptr && IsWindow(activeConfirmHwnd_)) {
        PostMessageW(
            activeConfirmHwnd_,
            WM_APP_CONFIRM_FORCE_CANCEL,
            causedByEmergencyReset ? 1 : 0,
            0
        );
    }
}

void SettingsWindow::CloseIfOpen() {
    CancelPendingConfirm(false);
    updateCancel_.Cancel();
    if (hwnd_ != nullptr && IsWindow(hwnd_)) {
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
}

// ============================================================================
// 左サイドバー & 右ペインフェードアニメーション（最新 UClock からそのまま移植）
// ============================================================================

int SettingsWindow::GetSidebarItemTopY(int tabIndex) const {
    const int itemH = Scale(36);
    if (tabIndex == kTabAbout) {
        const int navH = contentPaneRect_.bottom - contentPaneRect_.top;
        return navH - itemH - Scale(2);
    }
    return Scale(2) + tabIndex * (itemH + Scale(4));
}

int SettingsWindow::HitTestSidebar(HWND /*sidebarHwnd*/, int y) const {
    const int itemH = Scale(36);
    for (int t = 0; t <= kTabAbout; ++t) {
        const int top = GetSidebarItemTopY(t);
        if (y >= top && y < top + itemH) {
            return t;
        }
    }
    return -1;
}

void SettingsWindow::StartSidebarBarAnimation(int newTab, bool animate) {
    const int itemH = Scale(36);
    const int barInset = Scale(10);
    const int itemTop = GetSidebarItemTopY(newTab);
    const double newTop = static_cast<double>(itemTop + barInset);
    const double newBottom = static_cast<double>(itemTop + itemH - barInset);

    if (!navIndicatorInit_ || !animate || newTab == activeTab_) {
        activeTab_ = newTab;
        navCurTop_ = navStartTop_ = navTargetTop_ = newTop;
        navCurBottom_ = navStartBottom_ = navTargetBottom_ = newBottom;
        navIndicatorInit_ = true;
        navAnimating_ = false;
        if (sidebarHwnd_ != nullptr) {
            InvalidateRect(sidebarHwnd_, nullptr, FALSE);
        }
        return;
    }

    const int prevTab = activeTab_;
    activeTab_ = newTab;
    navStartTop_ = navCurTop_;
    navStartBottom_ = navCurBottom_;
    navTargetTop_ = newTop;
    navTargetBottom_ = newBottom;
    navAnimStartMs_ = NowMs();
    const bool isLongJump = (prevTab == kTabAbout || newTab == kTabAbout);
    navAnimDurationMs_ = isLongJump ? 450.0 : 380.0;
    navAnimating_ = true;

    if (sidebarHwnd_ != nullptr) {
        InvalidateRect(sidebarHwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::StepSidebarAnimation(double nowMs) {
    if (!navAnimating_) {
        return;
    }

    const double durationMs = (std::max)(1.0, navAnimDurationMs_);
    const double elapsed = nowMs - navAnimStartMs_;
    const double t = std::clamp(elapsed / durationMs, 0.0, 1.0);

    if (t >= 1.0) {
        navCurTop_ = navTargetTop_;
        navCurBottom_ = navTargetBottom_;
        navAnimating_ = false;
    } else {
        constexpr double kHoldMs = 55.0;
        if (elapsed <= kHoldMs) {
            navCurTop_ = navStartTop_;
            navCurBottom_ = navStartBottom_;
        } else {
            const double moveDuration = (std::max)(1.0, durationMs - kHoldMs);
            const double moveT = std::clamp((elapsed - kHoldMs) / moveDuration, 0.0, 1.0);

            auto evalCubicBezier = [](double targetX, double x1, double x2) {
                double lo = 0.0;
                double hi = 1.0;
                double u = targetX;
                for (int iter = 0; iter < 14; ++iter) {
                    u = 0.5 * (lo + hi);
                    const double inv = 1.0 - u;
                    const double bx = 3.0 * inv * inv * u * x1 + 3.0 * inv * u * u * x2 + u * u * u;
                    if (bx < targetX) {
                        lo = u;
                    } else {
                        hi = u;
                    }
                }
                u = 0.5 * (lo + hi);
                const double inv = 1.0 - u;
                return 3.0 * inv * u * u + u * u * u;
            };

            constexpr double kPi = 3.14159265358979323846;
            const double progress = evalCubicBezier(moveT, 0.72, 0.15);
            const double startCenter = (navStartTop_ + navStartBottom_) * 0.5;
            const double targetCenter = (navTargetTop_ + navTargetBottom_) * 0.5;
            const double curCenter = startCenter + (targetCenter - startCenter) * progress;
            const double restH = (std::max)(4.0, navTargetBottom_ - navTargetTop_);
            // 最新 UClock と同一の移動距離連動伸び率（隣接約 1.45 倍〜長距離最大約 1.95 倍）
            const double travel = std::abs(targetCenter - startCenter);
            const double stretch = std::clamp(0.35 + (travel / restH) * 0.04, 0.45, 0.95);
            const double curH = restH * (1.0 + stretch * std::sin(kPi * progress));
            const double halfH = curH * 0.5;
            navCurTop_ = curCenter - halfH;
            navCurBottom_ = curCenter + halfH;
        }
    }

    if (sidebarHwnd_ != nullptr) {
        InvalidateRect(sidebarHwnd_, nullptr, FALSE);
    }
}

bool SettingsWindow::CaptureRightPaneSnapshot() {
    if (hwnd_ == nullptr || pageBgBrush_ == nullptr) {
        return false;
    }

    // 角丸枠線の内側に収まる範囲だけを撮影し、外側の固定カード枠へ影響させない（UClock と同一）
    const int inset = Scale(kContentCardRadiusPx + 1);
    const int paneX = contentPaneRect_.left + inset;
    const int paneY = contentPaneRect_.top + inset;
    const int paneW = (contentPaneRect_.right - contentPaneRect_.left) - inset * 2;
    const int paneH = (contentPaneRect_.bottom - contentPaneRect_.top) - inset * 2;
    if (paneW <= 0 || paneH <= 0) {
        return false;
    }

    HDC wndDc = GetDC(hwnd_);
    if (wndDc == nullptr) {
        return false;
    }

    if (paneSnapBmp_ == nullptr || paneSnapW_ != paneW || paneSnapH_ != paneH) {
        if (paneSnapBmp_ != nullptr) {
            DeleteObject(paneSnapBmp_);
            paneSnapBmp_ = nullptr;
        }
        paneSnapBmp_ = CreateCompatibleBitmap(wndDc, paneW, paneH);
        paneSnapW_ = paneW;
        paneSnapH_ = paneH;
    }

    bool captured = false;
    if (paneSnapBmp_ != nullptr) {
        HDC snapDc = CreateCompatibleDC(wndDc);
        if (snapDc != nullptr) {
            HGDIOBJ oldSnapBmp = SelectObject(snapDc, paneSnapBmp_);
            RECT fullRc{ 0, 0, paneW, paneH };
            FillRect(snapDc, &fullRc, pageBgBrush_);

            const auto& tabCtrls = (activeTab_ == kTabGeneral)
                ? generalControls_
                : ((activeTab_ == kTabAutoNd)
                    ? autoNdControls_
                    : ((activeTab_ == kTabTimeline)
                        ? timelineControls_
                        : ((activeTab_ == kTabAppRules)
                            ? appRuleControls_
                            : ((activeTab_ == kTabPowerSave) ? powerSaveControls_ : aboutControls_))));
            for (HWND ctrl : tabCtrls) {
                if (ctrl == nullptr || !IsWindow(ctrl)) {
                    continue;
                }
                RECT cr{};
                if (!GetWindowRect(ctrl, &cr)) {
                    continue;
                }
                const int cw = cr.right - cr.left;
                const int ch = cr.bottom - cr.top;
                if (cw <= 0 || ch <= 0) {
                    continue;
                }

                MapWindowPoints(HWND_DESKTOP, hwnd_, reinterpret_cast<LPPOINT>(&cr), 2);
                const int localX = cr.left - paneX;
                const int localY = cr.top - paneY;

                if (ctrl == picAboutIcon_) {
                    // 64x64 オーナードローアイコンを直接オフスクリーンへ描画
                    DRAWITEMSTRUCT dis{};
                    dis.CtlType = ODT_STATIC;
                    dis.CtlID = static_cast<UINT>(kIdAboutIconBox);
                    dis.itemAction = ODA_DRAWENTIRE;
                    dis.hwndItem = ctrl;
                    dis.hDC = snapDc;
                    dis.rcItem = RECT{ localX, localY, localX + cw, localY + ch };
                    SendMessageW(hwnd_, WM_DRAWITEM, static_cast<WPARAM>(kIdAboutIconBox), reinterpret_cast<LPARAM>(&dis));
                } else if (ctrl == rangeSlider_) {
                    // カスタム両端レンジスライダーを直接オフスクリーンへ描画
                    const int saved = SaveDC(snapDc);
                    SetViewportOrgEx(snapDc, localX, localY, nullptr);
                    PaintRangeSlider(ctrl, snapDc);
                    RestoreDC(snapDc, saved);
                } else if (ctrl == autoNdSlider_) {
                    // 統合ライブ画面光量＋目標上限スライダーを直接オフスクリーンへ描画
                    const int saved = SaveDC(snapDc);
                    SetViewportOrgEx(snapDc, localX, localY, nullptr);
                    PaintAutoNdSlider(ctrl, snapDc);
                    RestoreDC(snapDc, saved);
                } else if (ctrl == timelineChart_) {
                    // 24 時間タイムライン EQ グラフを直接オフスクリーンへ描画
                    const int saved = SaveDC(snapDc);
                    SetViewportOrgEx(snapDc, localX, localY, nullptr);
                    PaintTimelineChart(ctrl, snapDc);
                    RestoreDC(snapDc, saved);
                } else if (ctrl == listAppRules_) {
                    // 自前 GDI+ アプリ別ルールリストを直接オフスクリーンへ描画
                    const int saved = SaveDC(snapDc);
                    SetViewportOrgEx(snapDc, localX, localY, nullptr);
                    PaintAppRuleList(ctrl, snapDc);
                    RestoreDC(snapDc, saved);
                } else if (ctrl == sliderStep_) {
                    // 標準トラックバーは WS_VISIBLE 切替＋WM_PRINT で画面漏れするためオフスクリーン直接描画
                    const int saved = SaveDC(snapDc);
                    SetViewportOrgEx(snapDc, localX, localY, nullptr);
                    PaintTrackBarOffscreen(ctrl, snapDc, pageBgBrush_);
                    RestoreDC(snapDc, saved);
                } else {
                    const LONG_PTR origStyle = GetWindowLongPtrW(ctrl, GWL_STYLE);
                    const bool tempVisible = ((origStyle & WS_VISIBLE) == 0);
                    if (tempVisible) {
                        SetWindowLongPtrW(ctrl, GWL_STYLE, origStyle | WS_VISIBLE);
                    }
                    const int saved = SaveDC(snapDc);
                    SetViewportOrgEx(snapDc, localX, localY, nullptr);
                    SendMessageW(
                        ctrl,
                        WM_PRINT,
                        reinterpret_cast<WPARAM>(snapDc),
                        PRF_CLIENT | PRF_NONCLIENT | PRF_CHILDREN | PRF_ERASEBKGND
                    );
                    RestoreDC(snapDc, saved);
                    if (tempVisible) {
                        SetWindowLongPtrW(ctrl, GWL_STYLE, origStyle);
                    }
                }
            }

            SelectObject(snapDc, oldSnapBmp);
            DeleteDC(snapDc);
            captured = true;
        }
    }

    ReleaseDC(hwnd_, wndDc);
    return captured;
}

void SettingsWindow::FinishRightPaneTransition() {
    paneFading_ = false;
    paneFadeAlpha_ = 255;
    paneSlideOffsetY_ = 0;

    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }

    SendMessageW(hwnd_, WM_SETREDRAW, FALSE, 0);
    SetActiveTabControlsVisible(true);
    if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_)) {
        ShowWindow(paneFadeHwnd_, SW_HIDE);
    }
    SendMessageW(hwnd_, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(
        hwnd_,
        &contentPaneRect_,
        nullptr,
        RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW
    );
}

void SettingsWindow::StepRightPaneAnimation(double nowMs) {
    if (!paneFading_) {
        return;
    }

    // UClock と完全同一のタイミング＆イージング (45ms クリア → 300ms フェードイン＆32px スライドアップ)
    constexpr double kClearMs = 45.0;
    constexpr double kEnterMs = 300.0;
    const double elapsed = nowMs - paneFadeStartMs_;
    if (elapsed <= kClearMs) {
        paneFadeAlpha_ = 0;
        paneSlideOffsetY_ = Scale(32);
        if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_)) {
            InvalidateRect(paneFadeHwnd_, nullptr, FALSE);
        }
    } else if (elapsed < kClearMs + kEnterMs) {
        const double t = std::clamp((elapsed - kClearMs) / kEnterMs, 0.0, 1.0);
        const double alphaT = (std::min)(1.0, t * 1.4);
        const double invA = 1.0 - alphaT;
        const double alphaEased = 1.0 - invA * invA * invA;

        const double invS = 1.0 - t;
        const double invS2 = invS * invS;
        const double slideEased = 1.0 - invS2 * invS2;

        paneFadeAlpha_ = static_cast<BYTE>(std::clamp(std::round(255.0 * alphaEased), 0.0, 255.0));
        paneSlideOffsetY_ = static_cast<int>(std::round(static_cast<double>(Scale(32)) * (1.0 - slideEased)));
        if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_)) {
            InvalidateRect(paneFadeHwnd_, nullptr, FALSE);
        }
    } else {
        FinishRightPaneTransition();
    }
}

void SettingsWindow::StepAllAnimations() {
    const double nowMs = NowMs();
    const bool needMainUpdate = (navAnimating_ || paneFading_);
    StepSidebarAnimation(nowMs);
    StepRightPaneAnimation(nowMs);
    StepTimelineAnimation(nowMs);
    if (needMainUpdate && hwnd_ != nullptr && IsWindow(hwnd_)) {
        UpdateWindow(hwnd_);
    } else if (timelineChart_ != nullptr && IsWindow(timelineChart_)) {
        UpdateWindow(timelineChart_);
    }
}

LRESULT CALLBACK SettingsWindow::PaneFadeOverlayProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandlePaneFadeMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandlePaneFadeMessage(HWND fadeHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
            if (hwnd_ != nullptr) {
                SendMessageW(hwnd_, WM_APP_PANE_FINISH_TRANSITION, 0, 0);
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(fadeHwnd, &ps);
            RECT rc{};
            GetClientRect(fadeHwnd, &rc);
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            if (hdc != nullptr && pageBgBrush_ != nullptr && w > 0 && h > 0) {
                HDC memDc = CreateCompatibleDC(hdc);
                if (paneBackBmp_ == nullptr || paneBackW_ != w || paneBackH_ != h) {
                    if (paneBackBmp_ != nullptr) {
                        DeleteObject(paneBackBmp_);
                        paneBackBmp_ = nullptr;
                    }
                    paneBackBmp_ = CreateCompatibleBitmap(hdc, w, h);
                    paneBackW_ = w;
                    paneBackH_ = h;
                }
                if (memDc != nullptr && paneBackBmp_ != nullptr) {
                    HGDIOBJ oldBmp = SelectObject(memDc, paneBackBmp_);
                    FillRect(memDc, &rc, pageBgBrush_);

                    if (paneSnapBmp_ != nullptr && paneFadeAlpha_ > 0 &&
                        paneSnapW_ == w && paneSnapH_ == h) {
                        const int dy = ClampInt(paneSlideOffsetY_, 0, h);
                        const int drawH = h - dy;
                        if (drawH > 0) {
                            HDC srcDc = CreateCompatibleDC(hdc);
                            if (srcDc != nullptr) {
                                HGDIOBJ oldSrc = SelectObject(srcDc, paneSnapBmp_);
                                BLENDFUNCTION bf{};
                                bf.BlendOp = AC_SRC_OVER;
                                bf.SourceConstantAlpha = paneFadeAlpha_;
                                AlphaBlend(memDc, 0, dy, w, drawH, srcDc, 0, 0, w, drawH, bf);
                                SelectObject(srcDc, oldSrc);
                                DeleteDC(srcDc);
                            }
                        }
                    }

                    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
                    SelectObject(memDc, oldBmp);
                }
                if (memDc != nullptr) {
                    DeleteDC(memDc);
                }
            }
            EndPaint(fadeHwnd, &ps);
            return 0;
        }

        default:
            break;
    }
    return DefWindowProcW(fadeHwnd, msg, wParam, lParam);
}

void SettingsWindow::PaintSidebar(HWND sidebarHwnd, HDC hdc) {
    RECT rc{};
    GetClientRect(sidebarHwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    HDC memDc = CreateCompatibleDC(hdc);
    if (navBackBmp_ == nullptr || navBackW_ != w || navBackH_ != h) {
        if (navBackBmp_ != nullptr) {
            DeleteObject(navBackBmp_);
            navBackBmp_ = nullptr;
        }
        navBackBmp_ = CreateCompatibleBitmap(hdc, w, h);
        navBackW_ = w;
        navBackH_ = h;
    }

    if (memDc != nullptr && navBackBmp_ != nullptr) {
        HGDIOBJ oldBmp = SelectObject(memDc, navBackBmp_);
        FillRect(memDc, &rc, GetSysColorBrush(COLOR_BTNFACE));

        const int itemH = Scale(36);
        const int sepH = Scale(11);
        constexpr COLORREF kAccentBlue = RGB(0, 120, 212);        // #0078D4 (Windows 11 / UClock 標準)
        constexpr COLORREF kNDGlassCyan = RGB(74, 202, 244);      // #4ACAF4 (NDGlass アイコンシアン)
        constexpr COLORREF kNDGlassPurple = RGB(126, 72, 232);    // #7E48E8 (NDGlass 光学パープル)
        constexpr COLORREF kNDGlassInfoBlue = RGB(91, 136, 236);  // #5B88EC (バー中間色の青紫・i マーク用)
        SetBkMode(memDc, TRANSPARENT);

        {
            const int lineY = GetSidebarItemTopY(kTabAbout) - sepH / 2;
            RECT sepRc{ Scale(10), lineY, w - Scale(10), lineY + 1 };
            HBRUSH sepBr = CreateSolidBrush(RGB(218, 218, 218));
            if (sepBr != nullptr) {
                FillRect(memDc, &sepRc, sepBr);
                DeleteObject(sepBr);
            }
        }

        struct NavSpec {
            int tabIdx;
            const wchar_t* glyph;
            const wchar_t* label;
        };
        const NavSpec specs[] = {
            { kTabGeneral, L"\uE713", L"全般" },
            { kTabAutoNd, L"\uE706", L"オート ND" },
            { kTabTimeline, L"\uE9D2", L"タイムライン" },
            { kTabAppRules, L"\uE71D", L"アプリ別ルール" },
            { kTabPowerSave, L"\uE708", L"省エネ" },
            { kTabAbout, L"\uE946", L"NDGlass について" },
        };

        for (const auto& item : specs) {
            const bool selected = (item.tabIdx == activeTab_);
            const bool hovered = (!selected && item.tabIdx == sidebarHover_);
            const int itemTop = GetSidebarItemTopY(item.tabIdx);
            RECT pillRc{
                Scale(2),
                itemTop + Scale(2),
                w - Scale(2),
                itemTop + itemH - Scale(2)
            };

            const COLORREF pillBg = selected ? RGB(226, 226, 226) : RGB(233, 233, 233);
            if (selected || hovered) {
                HBRUSH bgBr = CreateSolidBrush(pillBg);
                HGDIOBJ oldPen = SelectObject(memDc, GetStockObject(NULL_PEN));
                HGDIOBJ oldBr = SelectObject(memDc, bgBr);
                RoundRect(
                    memDc,
                    pillRc.left, pillRc.top, pillRc.right, pillRc.bottom,
                    Scale(kContentCardRadiusPx * 2),
                    Scale(kContentCardRadiusPx * 2)
                );
                SelectObject(memDc, oldBr);
                SelectObject(memDc, oldPen);
                DeleteObject(bgBr);
            }

            RECT iconRc{
                pillRc.left + Scale(12),
                pillRc.top,
                pillRc.left + Scale(32),
                pillRc.bottom
            };
            HGDIOBJ oldIconF = SelectObject(memDc, fluentIconFont_ ? fluentIconFont_ : uiFont_);
            const COLORREF iconCol = (item.tabIdx == kTabAbout && selected)
                ? kNDGlassInfoBlue
                : (selected ? kAccentBlue : RGB(82, 82, 82));
            SetTextColor(memDc, iconCol);
            DrawTextW(memDc, item.glyph, -1, &iconRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(memDc, oldIconF);

            RECT textRc{
                iconRc.right + Scale(6),
                pillRc.top,
                pillRc.right - Scale(8),
                pillRc.bottom
            };
            HGDIOBJ oldTextF = SelectObject(memDc, uiFont_);
            SetTextColor(memDc, selected ? RGB(20, 20, 20) : RGB(42, 42, 42));
            DrawTextW(memDc, item.label, -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(memDc, oldTextF);
        }

        // UClock と完全に同じ「移動距離連動で伸びて着地するアクセントバー」
        if (navIndicatorInit_) {
            const int barW = (std::max)(3, Scale(3));
            const int barLeft = Scale(4);
            const int barTop = static_cast<int>(std::round(navCurTop_));
            const int barBottom = (std::max)(barTop + barW, static_cast<int>(std::round(navCurBottom_)));

            if (activeTab_ == kTabAbout) {
                HRGN barRgn = CreateRoundRectRgn(barLeft, barTop, barLeft + barW + 1, barBottom + 1, barW, barW);
                const int savedClip = SaveDC(memDc);
                if (barRgn != nullptr) {
                    SelectClipRgn(memDc, barRgn);
                }
                TRIVERTEX verts[2]{};
                verts[0].x = barLeft;
                verts[0].y = barTop;
                verts[0].Red = static_cast<COLOR16>((kNDGlassCyan & 0xFFu) << 8);
                verts[0].Green = static_cast<COLOR16>(((kNDGlassCyan >> 8) & 0xFFu) << 8);
                verts[0].Blue = static_cast<COLOR16>(((kNDGlassCyan >> 16) & 0xFFu) << 8);
                verts[0].Alpha = 0xFF00;
                verts[1].x = barLeft + barW;
                verts[1].y = barBottom;
                verts[1].Red = static_cast<COLOR16>((kNDGlassPurple & 0xFFu) << 8);
                verts[1].Green = static_cast<COLOR16>(((kNDGlassPurple >> 8) & 0xFFu) << 8);
                verts[1].Blue = static_cast<COLOR16>(((kNDGlassPurple >> 16) & 0xFFu) << 8);
                verts[1].Alpha = 0xFF00;
                GRADIENT_RECT gRect{ 0, 1 };
                GradientFill(memDc, verts, 2, &gRect, 1, GRADIENT_FILL_RECT_V);
                RestoreDC(memDc, savedClip);
                if (barRgn != nullptr) {
                    DeleteObject(barRgn);
                }
            } else {
                HPEN barPen = CreatePen(PS_SOLID, 1, kAccentBlue);
                HBRUSH barBr = CreateSolidBrush(kAccentBlue);
                HGDIOBJ oldPen = SelectObject(memDc, barPen);
                HGDIOBJ oldBr = SelectObject(memDc, barBr);
                RoundRect(memDc, barLeft, barTop, barLeft + barW, barBottom, barW, barW);
                SelectObject(memDc, oldBr);
                SelectObject(memDc, oldPen);
                DeleteObject(barBr);
                DeleteObject(barPen);
            }
        }

        BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, oldBmp);
    }
    if (memDc != nullptr) {
        DeleteDC(memDc);
    }
}

LRESULT CALLBACK SettingsWindow::SidebarProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandleSidebarMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleSidebarMessage(HWND sidebarHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(sidebarHwnd, &ps);
            PaintSidebar(sidebarHwnd, hdc);
            EndPaint(sidebarHwnd, &ps);
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, (sidebarHover_ >= 0) ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE: {
            const int y = static_cast<short>(HIWORD(lParam));
            const int hit = HitTestSidebar(sidebarHwnd, y);
            if (hit != sidebarHover_) {
                sidebarHover_ = hit;
                InvalidateRect(sidebarHwnd, nullptr, FALSE);
            }
            if (!sidebarMouseTracking_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = sidebarHwnd;
                sidebarMouseTracking_ = (TrackMouseEvent(&tme) != FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            sidebarMouseTracking_ = false;
            if (sidebarHover_ != -1) {
                sidebarHover_ = -1;
                InvalidateRect(sidebarHwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            SetFocus(sidebarHwnd);
            const int y = static_cast<short>(HIWORD(lParam));
            const int hit = HitTestSidebar(sidebarHwnd, y);
            if (hit >= 0 && hit != activeTab_) {
                SwitchTab(hit, true);
            }
            return 0;
        }

        case WM_KEYDOWN: {
            int nextTab = activeTab_;
            if (wParam == VK_UP) {
                nextTab = (std::max)(kTabGeneral, activeTab_ - 1);
            } else if (wParam == VK_DOWN) {
                nextTab = (std::min)(kTabAbout, activeTab_ + 1);
            } else if (wParam == VK_HOME) {
                nextTab = kTabGeneral;
            } else if (wParam == VK_END) {
                nextTab = kTabAbout;
            } else {
                break;
            }
            if (nextTab != activeTab_) {
                SwitchTab(nextTab, true);
            }
            return 0;
        }

        default:
            break;
    }
    return DefWindowProcW(sidebarHwnd, msg, wParam, lParam);
}

// ============================================================================
// 1 本の両端レンジスライダー（0% ～ 100%）の描画と操作
// ============================================================================

float SettingsWindow::RangePercentToX(int width, int percent) const {
    const float pad = static_cast<float>(Scale(16));
    const float usable = (std::max)(1.0f, static_cast<float>(width) - pad * 2.0f);
    const float ratio = static_cast<float>(ClampInt(percent, 0, 100)) / 100.0f;
    return pad + usable * ratio;
}

int SettingsWindow::RangeXToPercent(HWND sliderHwnd, int x) const {
    RECT rc = {};
    GetClientRect(sliderHwnd, &rc);
    const float pad = static_cast<float>(Scale(16));
    const float usable = (std::max)(1.0f, static_cast<float>(rc.right - rc.left) - pad * 2.0f);
    const float ratio = (static_cast<float>(x) - pad) / usable;
    const int percent = static_cast<int>(std::lround(ratio * 100.0f));
    return ClampInt(percent, 0, 100);
}

SettingsWindow::DragTarget SettingsWindow::HitTestRangeThumb(HWND sliderHwnd, int x, int y) const {
    RECT rc = {};
    GetClientRect(sliderHwnd, &rc);
    const int width = rc.right - rc.left;
    const float trackY = static_cast<float>(Scale(18));
    const float minX = RangePercentToX(width, displayMin_);
    const float maxX = RangePercentToX(width, currentMax_);

    const float dy = std::fabs(static_cast<float>(y) - trackY);
    if (dy > static_cast<float>(Scale(18))) {
        return DragTarget::None;
    }

    const float hitRadius = static_cast<float>(Scale(15));
    const float distMin = std::fabs(static_cast<float>(x) - minX);
    const float distMax = std::fabs(static_cast<float>(x) - maxX);

    if (distMin <= hitRadius && distMax <= hitRadius) {
        if (distMin < distMax) return DragTarget::MinThumb;
        if (distMax < distMin) return DragTarget::MaxThumb;
        return (static_cast<float>(x) <= (minX + maxX) * 0.5f) ? DragTarget::MinThumb : DragTarget::MaxThumb;
    }
    if (distMin <= hitRadius) return DragTarget::MinThumb;
    if (distMax <= hitRadius) return DragTarget::MaxThumb;
    return DragTarget::None;
}

void SettingsWindow::PaintRangeSlider(HWND sliderHwnd, HDC hdc) {
    RECT rc = {};
    GetClientRect(sliderHwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    HDC memDc = CreateCompatibleDC(hdc);
    if (memDc == nullptr) {
        return;
    }
    if (rangeBackBmp_ == nullptr || rangeBackW_ != w || rangeBackH_ != h) {
        if (rangeBackBmp_ != nullptr) {
            DeleteObject(rangeBackBmp_);
            rangeBackBmp_ = nullptr;
        }
        rangeBackBmp_ = CreateCompatibleBitmap(hdc, w, h);
        rangeBackW_ = w;
        rangeBackH_ = h;
    }
    if (rangeBackBmp_ == nullptr) {
        DeleteDC(memDc);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(memDc, rangeBackBmp_);
    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        const Gdiplus::Color bgColor(255, GetRValue(pageBgColor_), GetGValue(pageBgColor_), GetBValue(pageBgColor_));
        const Gdiplus::Color trackColor(255, 212, 216, 224);
        const Gdiplus::Color accentColor(255, 0, 120, 212);
        const Gdiplus::Color thumbFill(255, 255, 255, 255);
        const Gdiplus::Color thumbBorder(255, 186, 192, 204);
        const Gdiplus::Color tickColor(255, 148, 154, 166);
        const Gdiplus::Color tickTextColor(255, 92, 98, 108);

        g.Clear(bgColor);

        const float trackY = static_cast<float>(Scale(18));
        const float trackH = static_cast<float>((std::max)(4, Scale(5)));
        const float x0 = RangePercentToX(w, 0);
        const float x100 = RangePercentToX(w, 100);
        const float xMin = RangePercentToX(w, displayMin_);
        const float xMax = RangePercentToX(w, currentMax_);

        {
            Gdiplus::GraphicsPath trackPath;
            AddRoundedRectPath(trackPath, x0, trackY - trackH * 0.5f, x100 - x0, trackH, trackH * 0.5f);
            Gdiplus::SolidBrush trackBrush(trackColor);
            g.FillPath(&trackBrush, &trackPath);
        }

        if (xMax > xMin) {
            Gdiplus::GraphicsPath activePath;
            AddRoundedRectPath(activePath, xMin, trackY - trackH * 0.5f, xMax - xMin, trackH, trackH * 0.5f);
            Gdiplus::SolidBrush activeBrush(accentColor);
            g.FillPath(&activeBrush, &activePath);
        }

        {
            Gdiplus::Pen tickPen(tickColor, 1.0f);
            Gdiplus::FontFamily fontFamily(L"Yu Gothic UI");
            Gdiplus::Font tickFont(&fontFamily, static_cast<Gdiplus::REAL>(Scale(10)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            Gdiplus::SolidBrush textBrush(tickTextColor);
            Gdiplus::StringFormat fmt;

            const float tickTop = trackY + static_cast<float>(Scale(10));
            const float tickBot = tickTop + static_cast<float>(Scale(4));
            const float labelY = tickBot + static_cast<float>(Scale(2));

            constexpr int kTicks[] = { 0, 25, 50, 75, 100 };
            for (int p : kTicks) {
                const float tx = RangePercentToX(w, p);
                g.DrawLine(&tickPen, tx, tickTop, tx, tickBot);

                wchar_t label[16] = {};
                std::swprintf(label, ARRAYSIZE(label), L"%d%%", p);
                Gdiplus::RectF textRect(tx - static_cast<float>(Scale(20)), labelY, static_cast<float>(Scale(40)), static_cast<float>(Scale(16)));
                if (p == 0) {
                    fmt.SetAlignment(Gdiplus::StringAlignmentNear);
                    textRect.X = tx - static_cast<float>(Scale(4));
                } else if (p == 100) {
                    fmt.SetAlignment(Gdiplus::StringAlignmentFar);
                    textRect.X = tx - static_cast<float>(Scale(36));
                } else {
                    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
                }
                g.DrawString(label, -1, &tickFont, textRect, &fmt, &textBrush);
            }
        }

        const auto drawThumb = [&](float cx, DragTarget kind) {
            const bool isActive = (dragTarget_ == kind);
            const bool isHover = (hoverTarget_ == kind);
            const float outerR = static_cast<float>(Scale(9));
            const float innerR = isActive
                ? static_cast<float>(Scale(4))
                : (isHover ? static_cast<float>(Scale(6)) : static_cast<float>(Scale(5)));

            Gdiplus::SolidBrush shadowBrush(Gdiplus::Color(35, 0, 0, 0));
            g.FillEllipse(&shadowBrush, cx - outerR, trackY - outerR + 1.0f, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::SolidBrush outerBrush(thumbFill);
            g.FillEllipse(&outerBrush, cx - outerR, trackY - outerR, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::Pen borderPen(thumbBorder, 1.0f);
            g.DrawEllipse(&borderPen, cx - outerR, trackY - outerR, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::SolidBrush innerBrush(accentColor);
            g.FillEllipse(&innerBrush, cx - innerR, trackY - innerR, innerR * 2.0f, innerR * 2.0f);
        };

        if (dragTarget_ == DragTarget::MinThumb) {
            drawThumb(xMax, DragTarget::MaxThumb);
            drawThumb(xMin, DragTarget::MinThumb);
        } else {
            drawThumb(xMin, DragTarget::MinThumb);
            drawThumb(xMax, DragTarget::MaxThumb);
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteDC(memDc);
}

LRESULT CALLBACK SettingsWindow::RangeSliderProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandleRangeSliderMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleRangeSliderMessage(HWND sliderHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(sliderHwnd, &ps);
            PaintRangeSlider(sliderHwnd, hdc);
            EndPaint(sliderHwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
        case WM_PRINT:
            PaintRangeSlider(sliderHwnd, reinterpret_cast<HDC>(wParam));
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                const bool interactive = (dragTarget_ != DragTarget::None || hoverTarget_ != DragTarget::None);
                SetCursor(LoadCursorW(nullptr, interactive ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            if (confirmInProgress_) {
                return 0;
            }
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));

            DragTarget target = HitTestRangeThumb(sliderHwnd, x, y);
            if (target == DragTarget::None) {
                const int clickedPercent = RangeXToPercent(sliderHwnd, x);
                const int dMin = std::abs(clickedPercent - displayMin_);
                const int dMax = std::abs(clickedPercent - currentMax_);
                target = (dMin <= dMax) ? DragTarget::MinThumb : DragTarget::MaxThumb;
            }

            dragTarget_ = target;
            hoverTarget_ = target;
            SetCapture(sliderHwnd);

            const int p = RangeXToPercent(sliderHwnd, x);
            if (dragTarget_ == DragTarget::MinThumb) {
                displayMin_ = ClampInt(p, kHardMinGainPercent, (std::min)(kMaxAllowedMinGainPercent, currentMax_ - 1));
            } else if (dragTarget_ == DragTarget::MaxThumb) {
                const int minAllowed = (std::max)(kMinAllowedMaxGainPercent, confirmedMin_ + 1);
                currentMax_ = ClampInt(p, minAllowed, kHardMaxGainPercent);
            }
            UpdateLabels();
            InvalidateRect(sliderHwnd, nullptr, FALSE);
            return 0;
        }

        case WM_MOUSEMOVE: {
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));

            if (dragTarget_ != DragTarget::None) {
                const int p = RangeXToPercent(sliderHwnd, x);
                if (dragTarget_ == DragTarget::MinThumb) {
                    const int nextMin = ClampInt(p, kHardMinGainPercent, (std::min)(kMaxAllowedMinGainPercent, currentMax_ - 1));
                    if (nextMin != displayMin_) {
                        displayMin_ = nextMin;
                        UpdateLabels();
                        InvalidateRect(sliderHwnd, nullptr, FALSE);
                    }
                } else if (dragTarget_ == DragTarget::MaxThumb) {
                    const int minAllowed = (std::max)(kMinAllowedMaxGainPercent, confirmedMin_ + 1);
                    const int nextMax = ClampInt(p, minAllowed, kHardMaxGainPercent);
                    if (nextMax != currentMax_) {
                        currentMax_ = nextMax;
                        UpdateLabels();
                        InvalidateRect(sliderHwnd, nullptr, FALSE);
                    }
                }
            } else {
                const DragTarget nextHover = HitTestRangeThumb(sliderHwnd, x, y);
                if (nextHover != hoverTarget_) {
                    hoverTarget_ = nextHover;
                    InvalidateRect(sliderHwnd, nullptr, FALSE);
                }
                if (!rangeMouseTracking_) {
                    TRACKMOUSEEVENT tme = {};
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = sliderHwnd;
                    rangeMouseTracking_ = (TrackMouseEvent(&tme) != FALSE);
                }
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            rangeMouseTracking_ = false;
            if (dragTarget_ == DragTarget::None && hoverTarget_ != DragTarget::None) {
                hoverTarget_ = DragTarget::None;
                InvalidateRect(sliderHwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP: {
            if (dragTarget_ != DragTarget::None) {
                const DragTarget released = dragTarget_;
                dragTarget_ = DragTarget::None;
                if (GetCapture() == sliderHwnd) {
                    ReleaseCapture();
                }
                InvalidateRect(sliderHwnd, nullptr, FALSE);

                if (released == DragTarget::MinThumb) {
                    if (displayMin_ != confirmedMin_ && !confirmInProgress_) {
                        PostMessageW(hwnd_, WM_APP_START_MIN_CONFIRM, static_cast<WPARAM>(displayMin_), 0);
                    }
                } else if (released == DragTarget::MaxThumb) {
                    if (callbacks_.onCommitLimits) {
                        callbacks_.onCommitLimits(confirmedMin_, currentMax_);
                    }
                }
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            if (dragTarget_ != DragTarget::None) {
                dragTarget_ = DragTarget::None;
                displayMin_ = confirmedMin_;
                UpdateLabels();
                InvalidateRect(sliderHwnd, nullptr, FALSE);
            }
            return 0;

        default:
            break;
    }

    return DefWindowProcW(sliderHwnd, msg, wParam, lParam);
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandleMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void SettingsWindow::CreateControls(HWND hwnd) {
    hwnd_ = hwnd;

    // UClock と完全に同じシステムフォントサイズ・ウェイト (10.5pt / 9pt / 15pt / 12.5pt Fluent Icons)
    uiFont_ = CreateUClockStyleFont(dpi_, 21, 144, 0, false);
    boldFont_ = CreateUClockStyleFont(dpi_, 21, 144, FW_SEMIBOLD, false);
    helpFont_ = CreateUClockStyleFont(dpi_, 9, 72, 0, false);
    titleFont_ = CreateUClockStyleFont(dpi_, 15, 72, FW_SEMIBOLD, false);
    linkFont_ = CreateUClockStyleFont(dpi_, 9, 72, 0, true);
    fluentIconFont_ = CreateFontW(
        -MulDiv(25, static_cast<int>(dpi_), 144),
        0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        ResolveFluentIconFontName()
    );
    pageBgBrush_ = CreateSolidBrush(pageBgColor_);
    bigAppIcon_ = static_cast<HICON>(LoadImageW(
        hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        Scale(64), Scale(64), LR_DEFAULTCOLOR
    ));

    const auto setFont = [](HWND ctrl, HFONT font) {
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    };

    const int margin = Scale(12);
    const int navW = Scale(156);
    const int navGap = Scale(10);
    const int paneX = margin + navW + navGap;
    const int paneY = Scale(12);
    const int paneW = Scale(472);
    const int paneH = Scale(484);
    contentPaneRect_ = RECT{ paneX, paneY, paneX + paneW, paneY + paneH };

    // 左サイドバー
    sidebarHwnd_ = CreateWindowExW(
        0, kSidebarClass, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        margin, paneY, navW, paneH,
        hwnd, nullptr, hInstance_, this
    );

    const int pageX = paneX + Scale(14);
    const int pageY = paneY + Scale(12);
    const int pageW = paneW - Scale(28);

    // ========================================================================
    // タブ 0: 全般
    // ========================================================================
    generalControls_.clear();
    const auto addGen = [&](HWND h) { generalControls_.push_back(h); return h; };

    grpRange_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"明るさの調整範囲",
        WS_CHILD | BS_GROUPBOX,
        pageX, pageY, pageW, Scale(132),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(grpRange_, uiFont_);

    lblRangeValue_ = addGen(CreateWindowExW(
        0, L"STATIC", L"",
        WS_CHILD | SS_RIGHT | SS_NOPREFIX,
        pageX + Scale(16), pageY + Scale(20), pageW - Scale(32), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblRangeValue_, boldFont_);

    rangeSlider_ = addGen(CreateWindowExW(
        0, kRangeSliderClass, L"",
        WS_CHILD,
        pageX + Scale(12), pageY + Scale(42), pageW - Scale(24), Scale(54),
        hwnd, nullptr, hInstance_, this
    ));

    lblRangeHint_ = addGen(CreateWindowExW(
        0, L"STATIC", L"※ 左つまみ（下限）を離すとプレビューし、5 秒間の確認画面が出ます。",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        pageX + Scale(16), pageY + Scale(102), pageW - Scale(32), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblRangeHint_, helpFont_);

    const int behY = pageY + Scale(140);
    grpBehavior_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"操作・動作設定",
        WS_CHILD | BS_GROUPBOX,
        pageX, behY, pageW, Scale(176),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(grpBehavior_, uiFont_);

    lblStepTitle_ = addGen(CreateWindowExW(
        0, L"STATIC", L"ホイール / タッチパッド 1 ノッチの変化量",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        pageX + Scale(16), behY + Scale(22), Scale(280), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblStepTitle_, uiFont_);

    lblStepValue_ = addGen(CreateWindowExW(
        0, L"STATIC", L"",
        WS_CHILD | SS_RIGHT | SS_NOPREFIX,
        pageX + pageW - Scale(136), behY + Scale(22), Scale(120), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblStepValue_, boldFont_);

    sliderStep_ = addGen(CreateWindowExW(
        0, TRACKBAR_CLASSW, L"",
        WS_CHILD | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
        pageX + Scale(12), behY + Scale(44), pageW - Scale(24), Scale(26),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSliderStep)), hInstance_, nullptr
    ));
    SendMessageW(sliderStep_, TBM_SETRANGE, TRUE, MAKELPARAM(1, 25));
    SendMessageW(sliderStep_, TBM_SETPAGESIZE, 0, 5);
    SendMessageW(sliderStep_, TBM_SETPOS, TRUE, currentStep_);

    chkSmooth_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"明るさの変化をなめらかにする",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        pageX + Scale(16), behY + Scale(78), pageW - Scale(32), Scale(24),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkSmooth)), hInstance_, nullptr
    ));
    setFont(chkSmooth_, uiFont_);
    SendMessageW(chkSmooth_, BM_SETCHECK, currentSmooth_ ? BST_CHECKED : BST_UNCHECKED, 0);

    chkFullscreenBypass_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"フルスクリーン時（動画・ゲーム等）は自動で一時解除する",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        pageX + Scale(16), behY + Scale(108), pageW - Scale(32), Scale(24),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkFullscreenBypass)), hInstance_, nullptr
    ));
    setFont(chkFullscreenBypass_, uiFont_);
    SendMessageW(chkFullscreenBypass_, BM_SETCHECK, currentFullscreenBypass_ ? BST_CHECKED : BST_UNCHECKED, 0);

    chkAutoStart_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"Windows 起動時に NDGlass を自動起動する",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        pageX + Scale(16), behY + Scale(138), pageW - Scale(32), Scale(24),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoStart)), hInstance_, nullptr
    ));
    setFont(chkAutoStart_, uiFont_);
    SendMessageW(chkAutoStart_, BM_SETCHECK, currentAutoStart_ ? BST_CHECKED : BST_UNCHECKED, 0);

    const int styleY = pageY + Scale(324);
    grpStyle_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"スタイル設定",
        WS_CHILD | BS_GROUPBOX,
        pageX, styleY, pageW, Scale(64),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(grpStyle_, uiFont_);

    lblTrayStyle_ = addGen(CreateWindowExW(
        0, L"STATIC", L"トレイアイコン:",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        pageX + Scale(16), styleY + Scale(27), Scale(116), Scale(22),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblTrayStyle_, uiFont_);

    cmbTrayStyle_ = addGen(CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        pageX + Scale(136), styleY + Scale(24), Scale(144), Scale(160),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbTrayStyle)), hInstance_, nullptr
    ));
    setFont(cmbTrayStyle_, uiFont_);
    SendMessageW(cmbTrayStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"オリジナル"));
    SendMessageW(cmbTrayStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"システム"));
    SendMessageW(cmbTrayStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ライト"));
    SendMessageW(cmbTrayStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ダーク"));
    SendMessageW(cmbTrayStyle_, CB_SETCURSEL, static_cast<WPARAM>(ClampInt(static_cast<int>(currentTrayStyle_), 0, 3)), 0);

    CreateAutoNdTabControls(hwnd, pageX, pageY, pageW);
    CreateTimelineTabControls(hwnd, pageX, pageY, pageW);
    CreateAppRulesTabControls(hwnd, pageX, pageY, pageW);
    CreatePowerSaveTabControls(hwnd, pageX, pageY, pageW);
    UpdatePowerSaveUi();

    // ========================================================================
    // タブ 4: NDGlass について（UClock の「UClock について」と完全同一の 3 段構成）
    // ========================================================================
    aboutControls_.clear();
    const auto addAbout = [&](HWND h) { aboutControls_.push_back(h); return h; };
    {
        int y = pageY + Scale(4);
        const int gx = pageX;
        const int gw = pageW;
        const int ix = gx + Scale(16);

        // 1. アプリ情報ヘッダー（グループ枠なしのシンプルなレイアウト・64x64 大アイコン）
        const int hdrX = gx + Scale(4);
        const int hdrW = gw - Scale(8);
        const int iconSz = Scale(64);
        picAboutIcon_ = addAbout(CreateWindowExW(
            0, L"STATIC", L"",
            WS_CHILD | SS_OWNERDRAW,
            hdrX, y, iconSz, iconSz,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutIconBox)), hInstance_, nullptr
        ));

        const int infoX = hdrX + iconSz + Scale(16);
        const int infoW = (hdrX + hdrW) - infoX;
        lblAboutTitle_ = addAbout(CreateWindowExW(
            0, L"STATIC", L"NDGlass",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            infoX, y + Scale(10), infoW, Scale(26),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblAboutTitle_, titleFont_);

        const std::wstring verSub = std::wstring(L"バージョン ") + kAppVersion + L"  \u2022  MIT License";
        lblAboutVer_ = addAbout(CreateWindowExW(
            0, L"STATIC", verSub.c_str(),
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            infoX, y + Scale(40), infoW, Scale(18),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutVersionLabel)), hInstance_, nullptr
        ));
        setFont(lblAboutVer_, helpFont_);

        lblAboutDesc_ = addAbout(CreateWindowExW(
            0, L"STATIC",
            L"DisplayHDR 環境でも色味を変えず画面全体の光量だけを調整できる、軽量・完全ポータブルな可変 ND フィルターツールです。",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            hdrX, y + Scale(74), hdrW, Scale(34),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutDescLabel)), hInstance_, nullptr
        ));
        setFont(lblAboutDesc_, helpFont_);

        const std::wstring ghLinkText = std::wstring(L"GitHub: ") + kRepoUrl;
        lblLinkGitHub_ = addAbout(CreateWindowExW(
            0, L"STATIC", ghLinkText.c_str(),
            WS_CHILD | SS_LEFT | SS_NOTIFY | SS_NOPREFIX,
            hdrX, y + Scale(114), hdrW, Scale(18),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLinkGitHub)), hInstance_, nullptr
        ));
        setFont(lblLinkGitHub_, linkFont_);

        y += Scale(142);

        // 2. アップデート確認グループ（UClock と完全同一のボタン配置・文言）
        grpUpdate_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"アップデート確認（GitHub Releases）",
            WS_CHILD | BS_GROUPBOX,
            gx, y, gw, Scale(136),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpUpdate_, uiFont_);

        int iy = y + Scale(28);
        const int uBtnH = Scale(28);
        btnCheckUpdate_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"最新版を確認",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix, iy, Scale(120), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnCheckUpdate)), hInstance_, nullptr
        ));
        setFont(btnCheckUpdate_, uiFont_);

        btnDownloadUpdate_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"最新版を DL...",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED,
            ix + Scale(128), iy, Scale(124), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnDownloadUpdate)), hInstance_, nullptr
        ));
        setFont(btnDownloadUpdate_, uiFont_);

        btnOpenReleases_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"リリースページを開く",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix + Scale(260), iy, Scale(152), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnOpenReleases)), hInstance_, nullptr
        ));
        setFont(btnOpenReleases_, uiFont_);

        iy += Scale(38);
        lblUpdateStatus_ = addAbout(CreateWindowExW(
            0, L"STATIC",
            L"「最新版を確認」を押すと、GitHub の最新リリースを確認します。\r\n"
            L"（自動通信は行わず、ボタンを押したときだけ確認します）",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, iy, gw - Scale(32), Scale(54),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutStatusText)), hInstance_, nullptr
        ));
        setFont(lblUpdateStatus_, helpFont_);

        y += Scale(148);

        // 3. 設定ファイルグループ（UClock と完全同一構造）
        grpIniFile_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"設定ファイル",
            WS_CHILD | BS_GROUPBOX,
            gx, y, gw, Scale(94),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpIniFile_, uiFont_);

        iy = y + Scale(28);
        btnOpenIni_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"設定ファイル (NDGlass.ini) を開く",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix, iy, Scale(224), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnOpenIni)), hInstance_, nullptr
        ));
        setFont(btnOpenIni_, uiFont_);

        iy += Scale(34);
        lblIniHint_ = addAbout(CreateWindowExW(
            0, L"STATIC",
            L"※ 詳細設定の編集やバックアップ用に NDGlass.ini を既定のエディタで開きます。",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, iy, gw - Scale(32), Scale(18),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblIniHint_, helpFont_);
    }

    // ========================================================================
    // 下部共通フッターバー（UClock 統一配置）
    // ========================================================================
    const int footerY = paneY + paneH + Scale(12);
    const int btnH = Scale(30);
    btnResetDefaults_ = CreateWindowExW(
        0, L"BUTTON", L"既定に戻す",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        margin, footerY, Scale(100), btnH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnResetDefaults)), hInstance_, nullptr
    );
    setFont(btnResetDefaults_, uiFont_);

    btnClose_ = CreateWindowExW(
        0, L"BUTTON", L"閉じる",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        paneX + paneW - Scale(96), footerY, Scale(96), btnH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnClose)), hInstance_, nullptr
    );
    setFont(btnClose_, uiFont_);

    const std::wstring footerCopy = std::wstring(L"NDGlass v") + kAppVersion + L"  \u00A9 2026 chiroru";
    lblCopyright_ = CreateWindowExW(
        0, L"STATIC", footerCopy.c_str(),
        WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_NOPREFIX,
        margin, footerY + btnH + Scale(8), (paneX + paneW) - margin, Scale(18),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLblCopyright)), hInstance_, nullptr
    );
    setFont(lblCopyright_, helpFont_);

    // 右ペイン切替フェードイン用の高速キャンバス（角丸枠線の内側に配置・初期非表示・UClock と同一）
    const int fadeInset = Scale(kContentCardRadiusPx + 1);
    paneFadeHwnd_ = CreateWindowExW(
        0,
        kPaneFadeOverlayClass,
        L"",
        WS_CHILD,
        paneX + fadeInset,
        paneY + fadeInset,
        paneW - fadeInset * 2,
        paneH - fadeInset * 2,
        hwnd,
        nullptr,
        hInstance_,
        this
    );

    UpdateLabels();
    suppressControlEvents_ = true;
    UpdateAutoNdUi();
    UpdateTimelineUi();
    RefreshAppRulesList();
    RefreshRunningAppsDropdown();
    suppressControlEvents_ = false;
    SwitchTab(kTabGeneral, false);
}

void SettingsWindow::SetActiveTabControlsVisible(bool visible) {
    const int genCmd = (visible && activeTab_ == kTabGeneral) ? SW_SHOW : SW_HIDE;
    const int autoCmd = (visible && activeTab_ == kTabAutoNd) ? SW_SHOW : SW_HIDE;
    const int timelineCmd = (visible && activeTab_ == kTabTimeline) ? SW_SHOW : SW_HIDE;
    const int appRuleCmd = (visible && activeTab_ == kTabAppRules) ? SW_SHOW : SW_HIDE;
    const int powerSaveCmd = (visible && activeTab_ == kTabPowerSave) ? SW_SHOW : SW_HIDE;
    const int aboutCmd = (visible && activeTab_ == kTabAbout) ? SW_SHOW : SW_HIDE;
    for (HWND h : generalControls_) {
        ShowWindow(h, genCmd);
    }
    for (HWND h : autoNdControls_) {
        ShowWindow(h, autoCmd);
    }
    for (HWND h : timelineControls_) {
        ShowWindow(h, timelineCmd);
    }
    for (HWND h : appRuleControls_) {
        ShowWindow(h, appRuleCmd);
    }
    for (HWND h : powerSaveControls_) {
        ShowWindow(h, powerSaveCmd);
    }
    for (HWND h : aboutControls_) {
        ShowWindow(h, aboutCmd);
    }
}

void SettingsWindow::SyncAutoNdLiveTimer() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        autoNdLiveTimerActive_ = false;
        timelineClockTimerActive_ = false;
        return;
    }
    const bool needLive = (activeTab_ == kTabAutoNd);
    if (needLive) {
        if (!autoNdLiveTimerActive_) {
            SetTimer(hwnd_, kAutoNdLiveTimerId, kAutoNdLiveTimerMs, nullptr);
            autoNdLiveTimerActive_ = true;
        }
    } else if (autoNdLiveTimerActive_) {
        KillTimer(hwnd_, kAutoNdLiveTimerId);
        autoNdLiveTimerActive_ = false;
        if (callbacks_.onEndAutoNdPreview) {
            callbacks_.onEndAutoNdPreview();
        }
    }

    const bool needTimelineClock = (activeTab_ == kTabTimeline);
    if (needTimelineClock) {
        if (!timelineClockTimerActive_) {
            SetTimer(hwnd_, kTimelineClockTimerId, kTimelineClockTimerMs, nullptr);
            timelineClockTimerActive_ = true;
        }
    } else if (timelineClockTimerActive_) {
        KillTimer(hwnd_, kTimelineClockTimerId);
        timelineClockTimerActive_ = false;
    }
}

void SettingsWindow::SwitchTab(int tabIndex, bool animate) {
    const int targetTab = ClampInt(tabIndex, kTabGeneral, kTabAbout);
    const bool tabChanged = (targetTab != activeTab_);
    if (tabChanged && activeTab_ == kTabTimeline) {
        CommitSolarCoordsFromInputs();
    } else if (tabChanged && activeTab_ == kTabPowerSave) {
        CommitPowerSaveFromControls(true);
    }

    // ユーザーデータ保護のため、既定に戻すは「全般」「オート ND」「省エネ」タブのみ有効化
    const bool canResetTab = (targetTab == kTabGeneral || targetTab == kTabAutoNd || targetTab == kTabPowerSave);
    EnableWindow(btnResetDefaults_, canResetTab ? TRUE : FALSE);

    if (animate && tabChanged) {
        paneFading_ = false;
        // 新しいページを表示する前に本物コントロールを隠し、即座に背景色キャンバスを表示する
        SetActiveTabControlsVisible(false);
        paneFadeAlpha_ = 0;
        paneSlideOffsetY_ = Scale(32);
        if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_)) {
            SetWindowPos(
                paneFadeHwnd_,
                HWND_TOP,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW
            );
            InvalidateRect(paneFadeHwnd_, nullptr, FALSE);
            UpdateWindow(paneFadeHwnd_);
        }

        StartSidebarBarAnimation(targetTab, true);
        if (activeTab_ == kTabAutoNd) {
            RefreshAutoNdLiveMeter();
        } else if (activeTab_ == kTabTimeline) {
            UpdateTimelineUi();
        } else if (activeTab_ == kTabPowerSave) {
            UpdatePowerSaveUi();
        }
        SyncAutoNdLiveTimer();

        if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_) && CaptureRightPaneSnapshot()) {
            paneFadeStartMs_ = NowMs();
            paneFading_ = true;
        } else {
            FinishRightPaneTransition();
        }
        return;
    }

    paneFading_ = false;
    if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_)) {
        ShowWindow(paneFadeHwnd_, SW_HIDE);
    }

    StartSidebarBarAnimation(targetTab, false);
    if (activeTab_ == kTabAutoNd) {
        RefreshAutoNdLiveMeter();
    } else if (activeTab_ == kTabTimeline) {
        UpdateTimelineUi();
    } else if (activeTab_ == kTabPowerSave) {
        UpdatePowerSaveUi();
    }
    SyncAutoNdLiveTimer();
    SetActiveTabControlsVisible(true);
    if (hwnd_ != nullptr) {
        InvalidateRect(hwnd_, &contentPaneRect_, FALSE);
    }
}

void SettingsWindow::PaintMainBackground(HWND hwnd, HDC hdc) const {
    RECT clientRc{};
    GetClientRect(hwnd, &clientRc);
    FillRect(hdc, &clientRc, GetSysColorBrush(COLOR_BTNFACE));
    DrawRoundedCard(
        hdc,
        contentPaneRect_,
        pageBgColor_,
        kContentCardBorderColor,
        Scale(kContentCardRadiusPx),
        true
    );
}

void SettingsWindow::UpdateLabels() {
    wchar_t buf[128] = {};
    std::swprintf(buf, ARRAYSIZE(buf), L"下限 %d%%  〜  上限 %d%%", displayMin_, currentMax_);
    SetWindowTextW(lblRangeValue_, buf);

    const int stepPos = static_cast<int>(SendMessageW(sliderStep_, TBM_GETPOS, 0, 0));
    std::swprintf(buf, ARRAYSIZE(buf), L"%d%% / 1ノッチ", stepPos);
    SetWindowTextW(lblStepValue_, buf);
}

void SettingsWindow::HandleMinSliderReleased(int candidateMin) {
    if (confirmInProgress_) {
        return;
    }

    const int safeCandidate = ClampInt(candidateMin, kHardMinGainPercent, (std::min)(kMaxAllowedMinGainPercent, currentMax_ - 1));
    if (safeCandidate == confirmedMin_) {
        displayMin_ = confirmedMin_;
        UpdateLabels();
        if (rangeSlider_ != nullptr) {
            InvalidateRect(rangeSlider_, nullptr, FALSE);
        }
        return;
    }

    confirmInProgress_ = true;

    if (callbacks_.onPreviewMin) {
        callbacks_.onPreviewMin(safeCandidate);
    }

    bool cancelledByEmergency = false;
    const bool accepted = ShowMinGainConfirmDialog(
        hInstance_,
        hwnd_,
        safeCandidate,
        confirmedMin_,
        dpi_,
        &activeConfirmHwnd_,
        &cancelledByEmergency
    );

    confirmInProgress_ = false;

    if (accepted) {
        confirmedMin_ = safeCandidate;
        displayMin_ = confirmedMin_;
        if (IsWindow(hwnd_)) {
            UpdateLabels();
            if (rangeSlider_ != nullptr) {
                InvalidateRect(rangeSlider_, nullptr, FALSE);
            }
        }
        if (callbacks_.onCommitLimits) {
            callbacks_.onCommitLimits(confirmedMin_, currentMax_);
        }
    } else {
        displayMin_ = confirmedMin_;
        if (IsWindow(hwnd_)) {
            UpdateLabels();
            if (rangeSlider_ != nullptr) {
                InvalidateRect(rangeSlider_, nullptr, FALSE);
            }
        }
        if (!cancelledByEmergency && callbacks_.onRevertPreview) {
            callbacks_.onRevertPreview();
        }
    }
}

void SettingsWindow::HandleResetDefaults() {
    if (activeTab_ == kTabAppRules || activeTab_ == kTabTimeline || activeTab_ == kTabAbout) {
        return;
    }
    if (activeTab_ == kTabPowerSave) {
        currentIdleDim_ = IdleDimSettings{};
        UpdatePowerSaveUi();
        if (callbacks_.onCommitIdleDim) {
            callbacks_.onCommitIdleDim(currentIdleDim_);
        }
        return;
    }
    if (activeTab_ == kTabAutoNd) {
        // 動作設定（スイッチ・スケジュール）のみ既定値へ戻し、学習データ（ベース光量・回数・時間帯カーブ）は保護する
        AutoNdSettings defaults{};
        defaults.targetApl = currentAutoNd_.targetApl;
        defaults.learnedCount = currentAutoNd_.learnedCount;
        defaults.timeOffsets = currentAutoNd_.timeOffsets;
        currentAutoNd_ = defaults;
        suppressControlEvents_ = true;
        UpdateAutoNdUi();
        suppressControlEvents_ = false;
        if (callbacks_.onCommitAutoNd) {
            callbacks_.onCommitAutoNd(currentAutoNd_);
        }
        return;
    }

    currentMax_ = kDefaultMaxGainPercent;
    currentStep_ = kDefaultStepPercent;
    currentSmooth_ = true;
    currentFullscreenBypass_ = false;
    currentTrayStyle_ = TrayIconStyle::Original;
    suppressControlEvents_ = true;
    SendMessageW(sliderStep_, TBM_SETPOS, TRUE, currentStep_);
    SendMessageW(chkSmooth_, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(chkFullscreenBypass_, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(cmbTrayStyle_, CB_SETCURSEL, static_cast<WPARAM>(TrayIconStyle::Original), 0);
    suppressControlEvents_ = false;

    if (callbacks_.onCommitStep) {
        callbacks_.onCommitStep(currentStep_);
    }
    if (callbacks_.onCommitSmoothTransition) {
        callbacks_.onCommitSmoothTransition(true);
    }
    if (callbacks_.onCommitFullscreenBypass) {
        callbacks_.onCommitFullscreenBypass(false);
    }
    if (callbacks_.onCommitTrayIconStyle) {
        callbacks_.onCommitTrayIconStyle(TrayIconStyle::Original);
    }

    if (confirmedMin_ > kDefaultMinGainPercent) {
        displayMin_ = kDefaultMinGainPercent;
        UpdateLabels();
        if (rangeSlider_ != nullptr) {
            InvalidateRect(rangeSlider_, nullptr, FALSE);
        }
        if (callbacks_.onCommitLimits) {
            callbacks_.onCommitLimits(confirmedMin_, currentMax_);
        }
        PostMessageW(hwnd_, WM_APP_START_MIN_CONFIRM, static_cast<WPARAM>(kDefaultMinGainPercent), 0);
    } else {
        confirmedMin_ = kDefaultMinGainPercent;
        displayMin_ = kDefaultMinGainPercent;
        UpdateLabels();
        if (rangeSlider_ != nullptr) {
            InvalidateRect(rangeSlider_, nullptr, FALSE);
        }
        if (callbacks_.onCommitLimits) {
            callbacks_.onCommitLimits(confirmedMin_, currentMax_);
        }
    }
}

void SettingsWindow::UpdateAboutUiState() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }
    EnableWindow(btnCheckUpdate_, (!checkingUpdate_ && !downloadingUpdate_) ? TRUE : FALSE);
    const bool canDownload = !checkingUpdate_ && !downloadingUpdate_ &&
        lastUpdateResult_.success && lastUpdateResult_.hasUpdate && !lastUpdateResult_.assetDownloadUrl.empty();
    EnableWindow(btnDownloadUpdate_, canDownload ? TRUE : FALSE);
}

void SettingsWindow::StartUpdateCheck() {
    if (checkingUpdate_ || downloadingUpdate_) {
        return;
    }
    checkingUpdate_ = true;
    SetWindowTextW(lblUpdateStatus_, L"GitHub から最新リリース情報を確認しています...");
    UpdateAboutUiState();

    updateCancel_.Reset();
    HWND targetHwnd = hwnd_;
    std::lock_guard<std::mutex> lock(workerMutex_);
    if (checkThread_.joinable()) {
        checkThread_.join();
    }
    checkThread_ = std::thread([this, targetHwnd]() {
        auto result = std::make_unique<UpdateCheckResult>(CheckLatestReleaseSync(kAppVersion, &updateCancel_));
        if (!updateCancel_.IsCancelled() && IsWindow(targetHwnd)) {
            PostMessageW(targetHwnd, WM_APP_UPDATE_CHECK_DONE, 0, reinterpret_cast<LPARAM>(result.release()));
        }
    });
}

void SettingsWindow::StartUpdateDownload() {
    if (checkingUpdate_ || downloadingUpdate_ || lastUpdateResult_.assetDownloadUrl.empty()) {
        return;
    }

    std::wstring destPath;
    if (!PromptSaveZipPath(hwnd_, lastUpdateResult_.assetName, destPath)) {
        return;
    }

    downloadingUpdate_ = true;
    lastDownloadSavedPath_ = destPath;
    SetWindowTextW(lblUpdateStatus_, L"最新 ZIP をダウンロードしています...");
    UpdateAboutUiState();

    updateCancel_.Reset();
    const std::wstring url = lastUpdateResult_.assetDownloadUrl;
    HWND targetHwnd = hwnd_;

    std::lock_guard<std::mutex> lock(workerMutex_);
    if (downloadThread_.joinable()) {
        downloadThread_.join();
    }
    downloadThread_ = std::thread([this, targetHwnd, url, destPath]() {
        std::wstring err;
        const bool ok = DownloadFileWithProgressSync(
            url,
            destPath,
            updateCancel_,
            [this, targetHwnd](int pct, uint64_t recv, uint64_t total) {
                if (!updateCancel_.IsCancelled() && IsWindow(targetHwnd)) {
                    {
                        std::lock_guard<std::mutex> lk(workerMutex_);
                        pendingDownloadPercent_ = pct;
                        pendingDownloadReceived_ = recv;
                        pendingDownloadTotal_ = total;
                    }
                    PostMessageW(targetHwnd, WM_APP_DOWNLOAD_PROGRESS, 0, 0);
                }
            },
            err
        );

        if (!updateCancel_.IsCancelled() && IsWindow(targetHwnd)) {
            {
                std::lock_guard<std::mutex> lk(workerMutex_);
                pendingDownloadError_ = err;
            }
            PostMessageW(targetHwnd, WM_APP_DOWNLOAD_DONE, ok ? 1 : 0, 0);
        }
    });
}

LRESULT SettingsWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            CreateControls(hwnd);
            return 0;

        case WM_ERASEBKGND:
            PaintMainBackground(hwnd, reinterpret_cast<HDC>(wParam));
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (hdc != nullptr) {
                DrawRoundedCard(
                    hdc,
                    contentPaneRect_,
                    pageBgColor_,
                    kContentCardBorderColor,
                    Scale(kContentCardRadiusPx),
                    false
                );
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DRAWITEM: {
            const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            if (dis != nullptr && dis->CtlID == kIdAboutIconBox) {
                FillRect(dis->hDC, &dis->rcItem, pageBgBrush_);
                if (bigAppIcon_ != nullptr) {
                    const int w = dis->rcItem.right - dis->rcItem.left;
                    const int h = dis->rcItem.bottom - dis->rcItem.top;
                    DrawIconEx(dis->hDC, dis->rcItem.left, dis->rcItem.top, bigAppIcon_, w, h, 0, nullptr, DI_NORMAL);
                }
                return TRUE;
            }
            break;
        }

        case WM_TIMER:
            if (wParam == kAutoNdLiveTimerId) {
                if (activeTab_ == kTabAutoNd && !paneFading_) {
                    RefreshAutoNdLiveMeter();
                }
                return 0;
            }
            if (wParam == kTimelineClockTimerId) {
                if (activeTab_ == kTabTimeline && !paneFading_) {
                    RefreshTimelineClockIfNeeded();
                }
                return 0;
            }
            break;

        case WM_APP_PANE_FINISH_TRANSITION:
            if (paneFading_) {
                FinishRightPaneTransition();
            }
            return 0;

        case WM_ENTERSIZEMOVE:
            if (IsAnimating()) {
                // ドラッグ開始時はモーダルループへ入るため進行中のアニメを綺麗に完了させる（UClock と同一）
                if (navAnimating_) {
                    navCurTop_ = navTargetTop_;
                    navCurBottom_ = navTargetBottom_;
                    navAnimating_ = false;
                    if (sidebarHwnd_ != nullptr) {
                        InvalidateRect(sidebarHwnd_, nullptr, FALSE);
                    }
                }
                if (paneFading_) {
                    FinishRightPaneTransition();
                }
                if (timelineAnimating_) {
                    timelineAnimCur_ = timelineAnimTarget_;
                    timelineAnimating_ = false;
                    if (timelineChart_ != nullptr) {
                        InvalidateRect(timelineChart_, nullptr, FALSE);
                    }
                }
            }
            break;

        case WM_HSCROLL: {
            HWND targetSlider = reinterpret_cast<HWND>(lParam);
            const UINT code = LOWORD(wParam);
            if (targetSlider == sliderStep_) {
                currentStep_ = static_cast<int>(SendMessageW(sliderStep_, TBM_GETPOS, 0, 0));
                UpdateLabels();
                if (code == TB_ENDTRACK && callbacks_.onCommitStep) {
                    callbacks_.onCommitStep(currentStep_);
                }
            }
            return 0;
        }

        case WM_APP_START_MIN_CONFIRM:
            HandleMinSliderReleased(static_cast<int>(wParam));
            return 0;

        case WM_APP_UPDATE_CHECK_DONE: {
            std::unique_ptr<UpdateCheckResult> res(reinterpret_cast<UpdateCheckResult*>(lParam));
            checkingUpdate_ = false;
            if (res) {
                lastUpdateResult_ = *res;
                if (!res->success) {
                    SetWindowTextW(lblUpdateStatus_, res->errorMessage.c_str());
                } else if (res->hasUpdate) {
                    const std::wstring text =
                        L"新しいバージョン " + res->latestTag + L" が公開されています（現在 v" + kAppVersion + L"）。\r\n"
                        L"「最新版を DL...」から ZIP を保存して差し替えられます。";
                    SetWindowTextW(lblUpdateStatus_, text.c_str());
                } else {
                    const std::wstring text =
                        L"現在のバージョン（v" + std::wstring(kAppVersion) + L"）は最新です（最新タグ: " + res->latestTag + L"）。";
                    SetWindowTextW(lblUpdateStatus_, text.c_str());
                }
            }
            UpdateAboutUiState();
            return 0;
        }

        case WM_APP_DOWNLOAD_PROGRESS: {
            int pct = 0;
            uint64_t recv = 0;
            uint64_t total = 0;
            {
                std::lock_guard<std::mutex> lk(workerMutex_);
                pct = pendingDownloadPercent_;
                recv = pendingDownloadReceived_;
                total = pendingDownloadTotal_;
            }
            if (pct >= 0) {
                const std::wstring txt = L"ダウンロード中: " + std::to_wstring(pct) + L"% (" +
                    FormatBytesSimple(recv) + L" / " + FormatBytesSimple(total) + L")";
                SetWindowTextW(lblUpdateStatus_, txt.c_str());
            } else {
                const std::wstring txt = L"ダウンロード中: " + FormatBytesSimple(recv);
                SetWindowTextW(lblUpdateStatus_, txt.c_str());
            }
            return 0;
        }

        case WM_APP_DOWNLOAD_DONE: {
            const bool ok = (wParam != 0);
            std::wstring err;
            {
                std::lock_guard<std::mutex> lk(workerMutex_);
                err = pendingDownloadError_;
            }
            downloadingUpdate_ = false;
            UpdateAboutUiState();
            if (ok) {
                SetWindowTextW(lblUpdateStatus_, L"ダウンロードが完了しました。\r\nZIP を展開して NDGlass.exe を差し替えてください。");
                const std::wstring param = L"/select,\"" + lastDownloadSavedPath_ + L"\"";
                ShellExecuteW(nullptr, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL);
            } else {
                SetWindowTextW(lblUpdateStatus_, err.empty() ? L"ダウンロードに失敗しました。" : err.c_str());
            }
            return 0;
        }

        case WM_COMMAND: {
            if (suppressControlEvents_) {
                return 0;
            }
            switch (LOWORD(wParam)) {
                case kIdChkSmooth:
                    currentSmooth_ = (SendMessageW(chkSmooth_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitSmoothTransition) {
                        callbacks_.onCommitSmoothTransition(currentSmooth_);
                    }
                    return 0;

                case kIdChkFullscreenBypass:
                    currentFullscreenBypass_ = (SendMessageW(chkFullscreenBypass_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitFullscreenBypass) {
                        callbacks_.onCommitFullscreenBypass(currentFullscreenBypass_);
                    }
                    return 0;

                case kIdChkAutoStart:
                    currentAutoStart_ = (SendMessageW(chkAutoStart_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitAutoStart) {
                        callbacks_.onCommitAutoStart(currentAutoStart_);
                    }
                    return 0;

                case kIdCmbTrayStyle:
                    if (HIWORD(wParam) == CBN_SELCHANGE) {
                        const LRESULT sel = SendMessageW(cmbTrayStyle_, CB_GETCURSEL, 0, 0);
                        if (sel >= 0 && sel <= 3) {
                            currentTrayStyle_ = static_cast<TrayIconStyle>(sel);
                            if (callbacks_.onCommitTrayIconStyle) {
                                callbacks_.onCommitTrayIconStyle(currentTrayStyle_);
                            }
                        }
                    }
                    return 0;

                case kIdChkAutoNdEnabled:
                    currentAutoNd_.enabled = (SendMessageW(chkAutoNdEnabled_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    suppressControlEvents_ = true;
                    UpdateAutoNdUi();
                    suppressControlEvents_ = false;
                    return 0;

                case kIdChkAutoNdLearn:
                    currentAutoNd_.learnFromWheel = (SendMessageW(chkAutoNdLearn_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    suppressControlEvents_ = true;
                    UpdateAutoNdUi();
                    suppressControlEvents_ = false;
                    return 0;

                case kIdChkAutoNdLearnTime:
                    currentAutoNd_.learnTimeOfDay = (SendMessageW(chkAutoNdLearnTime_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    UpdateAutoNdTargetDisplay();
                    RefreshAutoNdLiveMeter();
                    return 0;

                case kIdChkAutoNdSlowBrighten:
                    currentAutoNd_.slowBrighten = (SendMessageW(chkAutoNdSlowBrighten_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    return 0;

                case kIdChkAutoNdSched:
                    currentAutoNd_.scheduleEnabled = (SendMessageW(chkAutoNdSched_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    suppressControlEvents_ = true;
                    UpdateAutoNdUi();
                    suppressControlEvents_ = false;
                    return 0;

                case kIdCmbAutoNdStart:
                    if (HIWORD(wParam) == CBN_SELCHANGE) {
                        const LRESULT sel = SendMessageW(cmbAutoNdStart_, CB_GETCURSEL, 0, 0);
                        if (sel >= 0 && sel < 48) {
                            currentAutoNd_.startMinutes = static_cast<int>(sel) * 30;
                            if (callbacks_.onCommitAutoNd) {
                                callbacks_.onCommitAutoNd(currentAutoNd_);
                            }
                            RefreshAutoNdLiveMeter();
                        }
                    }
                    return 0;

                case kIdCmbAutoNdEnd:
                    if (HIWORD(wParam) == CBN_SELCHANGE) {
                        const LRESULT sel = SendMessageW(cmbAutoNdEnd_, CB_GETCURSEL, 0, 0);
                        if (sel >= 0 && sel < 48) {
                            currentAutoNd_.endMinutes = static_cast<int>(sel) * 30;
                            if (callbacks_.onCommitAutoNd) {
                                callbacks_.onCommitAutoNd(currentAutoNd_);
                            }
                            RefreshAutoNdLiveMeter();
                        }
                    }
                    return 0;

                case kIdBtnAutoNdLearnNow:
                    if (callbacks_.onLearnAutoNdNow) {
                        AutoNdSettings updated = currentAutoNd_;
                        if (callbacks_.onLearnAutoNdNow(updated)) {
                            currentAutoNd_ = updated;
                            suppressControlEvents_ = true;
                            UpdateAutoNdUi();
                            suppressControlEvents_ = false;
                        }
                    }
                    return 0;

                case kIdBtnAutoNdResetLearn:
                    if (MessageBoxW(
                            hwnd,
                            L"オート ND の学習データ（基本光量・学習回数・時間帯カーブ）を既定値へリセットしますか？",
                            L"NDGlass",
                            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES &&
                        callbacks_.onResetAutoNdLearning) {
                        AutoNdSettings updated = currentAutoNd_;
                        callbacks_.onResetAutoNdLearning(updated);
                        currentAutoNd_ = updated;
                        suppressControlEvents_ = true;
                        UpdateAutoNdUi();
                        suppressControlEvents_ = false;
                    }
                    return 0;

                case kIdBtnTimelineExport:
                    ExportTimelineProfile();
                    return 0;

                case kIdBtnTimelineImport:
                    ImportTimelineProfile();
                    return 0;

                case kIdBtnTimelineResetCurve:
                    if (MessageBoxW(
                            hwnd,
                            L"時間帯ごとの光量補正（8 区分）をすべて ±0 にリセットしますか？",
                            L"NDGlass",
                            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
                        currentAutoNd_.timeOffsets.fill(0.0);
                        suppressControlEvents_ = true;
                        UpdateTimelineUi();
                        UpdateAutoNdTargetDisplay();
                        suppressControlEvents_ = false;
                        if (callbacks_.onCommitAutoNd) {
                            callbacks_.onCommitAutoNd(currentAutoNd_);
                        }
                    }
                    return 0;

                case kIdChkTimelineSolar:
                    currentAutoNd_.seasonalSolarEnabled = (SendMessageW(chkTimelineSolar_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    UpdateTimelineUi();
                    UpdateAutoNdTargetDisplay();
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    return 0;

                case kIdCmbTimelineSolarCity:
                    if (HIWORD(wParam) == CBN_SELCHANGE) {
                        const LRESULT sel = SendMessageW(cmbTimelineSolarCity_, CB_GETCURSEL, 0, 0);
                        if (sel >= 0 && sel <= kSolarPresetCustom) {
                            currentAutoNd_.solarPresetIndex = static_cast<int>(sel);
                            if (sel < kSolarPresetCount) {
                                const SolarCityPreset* presets = GetSolarCityPresets();
                                currentAutoNd_.solarLatitude = presets[sel].latitudeDeg;
                                currentAutoNd_.solarLongitude = presets[sel].longitudeDeg;
                            }
                            UpdateTimelineUi();
                            UpdateAutoNdTargetDisplay();
                            if (callbacks_.onCommitAutoNd) {
                                callbacks_.onCommitAutoNd(currentAutoNd_);
                            }
                        }
                    }
                    return 0;

                case kIdEdtTimelineSolarLat:
                case kIdEdtTimelineSolarLon:
                    if (HIWORD(wParam) == EN_KILLFOCUS) {
                        CommitSolarCoordsFromInputs();
                    }
                    return 0;

                case kIdChkIdleDimEnabled:
                case kIdChkIdleDimSkipAudio:
                    CommitPowerSaveFromControls(true);
                    return 0;

                case kIdCmbIdleDimTimeout:
                    if (HIWORD(wParam) == CBN_SELCHANGE) {
                        CommitPowerSaveFromControls(true);
                    }
                    return 0;

                case kIdEdtIdleDimBrightness:
                    if (HIWORD(wParam) == EN_CHANGE) {
                        CommitPowerSaveFromControls(false);
                    } else if (HIWORD(wParam) == EN_KILLFOCUS) {
                        CommitPowerSaveFromControls(true);
                    }
                    return 0;

                case kIdChkAppRulesEnabled:
                    currentAppRulesEnabled_ = (SendMessageW(chkAppRulesEnabled_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    RefreshAppRulesList();
                    if (callbacks_.onCommitAppRules) {
                        callbacks_.onCommitAppRules(currentAppRulesEnabled_, currentAppRules_);
                    }
                    return 0;

                case kIdChkShowAppRuleInMenu:
                    currentShowAppRuleInMenu_ = (SendMessageW(chkShowAppRuleInMenu_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitShowAppRuleInMenu) {
                        callbacks_.onCommitShowAppRuleInMenu(currentShowAppRuleInMenu_);
                    }
                    return 0;

                case kIdCmbAppRuleProc:
                    if (HIWORD(wParam) == CBN_DROPDOWN) {
                        RefreshRunningAppsDropdown();
                    } else if (HIWORD(wParam) == CBN_SELCHANGE) {
                        HandleAppRuleProcSelectionChanged();
                    } else if (HIWORD(wParam) == CBN_EDITCHANGE) {
                        pendingEditAppId_.clear();
                        UpdateAppRuleEditorControls();
                    }
                    return 0;

                case kIdCmbAppRuleAction:
                    if (HIWORD(wParam) == CBN_SELCHANGE) {
                        UpdateAppRuleEditorControls();
                    }
                    return 0;

                case kIdBtnAppRuleSave:
                    CommitAppRuleFromEditor();
                    return 0;

                case kIdBtnAppRuleDelete:
                    if (appRuleEditingIndex_ >= 0 || HasAppRuleProcInput()) {
                        CancelEditAppRule(true);
                    } else {
                        DeleteSelectedAppRule();
                    }
                    return 0;

                case kIdBtnCheckUpdate:
                    StartUpdateCheck();
                    return 0;

                case kIdBtnDownloadUpdate:
                    StartUpdateDownload();
                    return 0;

                case kIdBtnOpenReleases: {
                    const std::wstring url = lastUpdateResult_.releaseUrl.empty()
                        ? std::wstring(kReleasesUrl)
                        : lastUpdateResult_.releaseUrl;
                    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    return 0;
                }

                case kIdLinkGitHub:
                    if (HIWORD(wParam) == STN_CLICKED) {
                        ShellExecuteW(nullptr, L"open", kRepoUrl, nullptr, nullptr, SW_SHOWNORMAL);
                    }
                    return 0;

                case kIdBtnOpenIni:
                    if (callbacks_.onOpenIniFile) {
                        callbacks_.onOpenIniFile();
                    }
                    return 0;

                case kIdBtnResetDefaults:
                    HandleResetDefaults();
                    return 0;

                case IDCANCEL:
                    if (activeTab_ == kTabAppRules) {
                        if (appRuleEditingIndex_ >= 0 || HasAppRuleProcInput()) {
                            CancelEditAppRule(true);
                            return 0;
                        }
                        if (appRuleSelectedIndex_ >= 0) {
                            appRuleSelectedIndex_ = -1;
                            UpdateAppRuleEditorControls();
                            if (listAppRules_ != nullptr) {
                                InvalidateRect(listAppRules_, nullptr, FALSE);
                            }
                            return 0;
                        }
                    }
                    DestroyWindow(hwnd);
                    return 0;

                case kIdBtnClose:
                    if (activeTab_ == kTabTimeline) {
                        CommitSolarCoordsFromInputs();
                    } else if (activeTab_ == kTabPowerSave) {
                        CommitPowerSaveFromControls(true);
                    }
                    DestroyWindow(hwnd);
                    return 0;

                default:
                    break;
            }
            break;
        }

        case WM_SETCURSOR:
            if (reinterpret_cast<HWND>(wParam) == lblLinkGitHub_) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND ctrl = reinterpret_cast<HWND>(lParam);
            const int id = GetDlgCtrlID(ctrl);

            if (id == kIdLblCopyright) {
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, RGB(115, 115, 115));
                return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));
            }
            if (id == kIdBtnResetDefaults || id == kIdBtnClose) {
                SetBkMode(hdc, TRANSPARENT);
                return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));
            }

            SetBkMode(hdc, TRANSPARENT);
            SetBkColor(hdc, pageBgColor_);
            if (id == kIdLinkGitHub) {
                SetTextColor(hdc, RGB(0, 102, 204));
            } else if (id == kIdAboutVersionLabel || id == kIdAboutDescLabel ||
                       ctrl == lblRangeHint_ ||
                       ctrl == lblAutoNdHint_ || ctrl == lblAutoNdLiveStatus_ ||
                       ctrl == lblTimelineHint_ || ctrl == lblTimelineSolarTimes_ || ctrl == lblTimelineStats_ ||
                       ctrl == lblAppRuleHint_ ||
                       ctrl == lblIdleDimHint_ ||
                       ctrl == lblUpdateStatus_ || ctrl == lblIniHint_) {
                SetTextColor(hdc, RGB(96, 96, 96));
            } else {
                SetTextColor(hdc, RGB(24, 24, 24));
            }
            return reinterpret_cast<INT_PTR>(pageBgBrush_);
        }

        case WM_CLOSE:
            if (activeTab_ == kTabTimeline) {
                CommitSolarCoordsFromInputs();
            } else if (activeTab_ == kTabPowerSave) {
                CommitPowerSaveFromControls(true);
            }
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kAutoNdLiveTimerId);
            autoNdLiveTimerActive_ = false;
            KillTimer(hwnd, kTimelineClockTimerId);
            timelineClockTimerActive_ = false;
            if (callbacks_.onEndAutoNdPreview) {
                callbacks_.onEndAutoNdPreview();
            }
            CancelPendingConfirm(false);
            StopWorkerThreads();
            if (navBackBmp_ != nullptr) { DeleteObject(navBackBmp_); navBackBmp_ = nullptr; navBackW_ = navBackH_ = 0; }
            if (paneSnapBmp_ != nullptr) { DeleteObject(paneSnapBmp_); paneSnapBmp_ = nullptr; paneSnapW_ = paneSnapH_ = 0; }
            if (paneBackBmp_ != nullptr) { DeleteObject(paneBackBmp_); paneBackBmp_ = nullptr; paneBackW_ = paneBackH_ = 0; }
            if (rangeBackBmp_ != nullptr) { DeleteObject(rangeBackBmp_); rangeBackBmp_ = nullptr; rangeBackW_ = rangeBackH_ = 0; }
            if (autoNdBackBmp_ != nullptr) { DeleteObject(autoNdBackBmp_); autoNdBackBmp_ = nullptr; autoNdBackW_ = autoNdBackH_ = 0; }
            if (timelineBackBmp_ != nullptr) { DeleteObject(timelineBackBmp_); timelineBackBmp_ = nullptr; timelineBackW_ = timelineBackH_ = 0; }
            if (appRuleListBackBmp_ != nullptr) { DeleteObject(appRuleListBackBmp_); appRuleListBackBmp_ = nullptr; appRuleListBackW_ = appRuleListBackH_ = 0; }
            lastLiveCurrentText_.clear();
            lastLiveTargetText_.clear();
            lastLiveStatusText_.clear();
            lastLiveRenderedApl_ = -1.0;
            lastLiveRenderedTarget_ = -1;
            lastLiveRenderedHasSample_ = false;
            sidebarMouseTracking_ = false;
            rangeMouseTracking_ = false;
            autoNdMouseTracking_ = false;
            timelineMouseTracking_ = false;
            appRuleMouseTracking_ = false;
            appRuleSelectedIndex_ = -1;
            appRuleHoverIndex_ = -1;
            appRuleEditingIndex_ = -1;
            appRuleHoverEditIcon_ = false;
            appRuleScrollOffset_ = 0;
            appRuleScrollHovered_ = false;
            appRuleScrollDragging_ = false;
            appRuleScrollDragGrabY_ = 0.0f;
            pendingEditAppId_.clear();
            navIndicatorInit_ = false;
            navAnimating_ = false;
            paneFading_ = false;
            timelineAnimInit_ = false;
            timelineAnimating_ = false;
            lastTimelineClockKey_ = -1;
            if (uiFont_ != nullptr) { DeleteObject(uiFont_); uiFont_ = nullptr; }
            if (boldFont_ != nullptr) { DeleteObject(boldFont_); boldFont_ = nullptr; }
            if (helpFont_ != nullptr) { DeleteObject(helpFont_); helpFont_ = nullptr; }
            if (titleFont_ != nullptr) { DeleteObject(titleFont_); titleFont_ = nullptr; }
            if (linkFont_ != nullptr) { DeleteObject(linkFont_); linkFont_ = nullptr; }
            if (fluentIconFont_ != nullptr) { DeleteObject(fluentIconFont_); fluentIconFont_ = nullptr; }
            if (pageBgBrush_ != nullptr) { DeleteObject(pageBgBrush_); pageBgBrush_ = nullptr; }
            if (bigAppIcon_ != nullptr) { DestroyIcon(bigAppIcon_); bigAppIcon_ = nullptr; }
            ClearAppRuleIconCache();
            generalControls_.clear();
            autoNdControls_.clear();
            timelineControls_.clear();
            appRuleControls_.clear();
            powerSaveControls_.clear();
            aboutControls_.clear();
            hwnd_ = nullptr;
            sidebarHwnd_ = nullptr;
            paneFadeHwnd_ = nullptr;
            rangeSlider_ = nullptr;
            autoNdSlider_ = nullptr;
            timelineChart_ = nullptr;
            listAppRules_ = nullptr;
            activeTab_ = kTabGeneral;
            dragTarget_ = DragTarget::None;
            hoverTarget_ = DragTarget::None;
            autoNdDragging_ = false;
            autoNdHoverThumb_ = false;
            timelineDragSlot_ = -1;
            timelineHoverSlot_ = -1;
            return 0;

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace ndglass
