#include "tray.h"
#include "fluent_menu.h"

#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace ndglass {

namespace {

// 長いアプリ別ルール表示名をトレイメニュー・ツールチップ向けに簡潔に省略する
std::wstring TruncateRuleLabel(const std::wstring& label, size_t maxChars = 24) {
    if (label.size() <= maxChars) {
        return label;
    }
    return label.substr(0, maxChars - 1) + L"\u2026";
}

} // namespace

TrayIcon::~TrayIcon() {
    Destroy();
}

bool TrayIcon::Create(
    HWND hwnd,
    int effectivePercent,
    bool enabled,
    int storedPercent,
    bool autoNdActive,
    bool fullscreenBypassed,
    float displayPercentOverride,
    const std::wstring& activeAppRule,
    bool idleDimmed
) {
    hwnd_ = hwnd;
    lastEffectivePercent_ = effectivePercent;
    lastEnabled_ = enabled;
    lastStoredPercent_ = storedPercent;
    lastAutoNdActive_ = autoNdActive;
    lastFullscreenBypassed_ = fullscreenBypassed;
    lastActiveAppRule_ = activeAppRule;
    lastIdleDimmed_ = idleDimmed;

    const float initialIconPercent = (displayPercentOverride >= 0.0f)
        ? displayPercentOverride
        : static_cast<float>(effectivePercent);
    const bool darkTaskbar = (style_ == TrayIconStyle::System) ? IsSystemTaskbarDarkMode() : lastRenderedDarkTaskbar_;
    HICON newIcon = CreateGaugeIcon(initialIconPercent, enabled, style_, darkTaskbar, idleDimmed);
    if (newIcon == nullptr) {
        newIcon = LoadIconW(nullptr, IDI_APPLICATION);
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY_CALLBACK;
    nid.hIcon = newIcon;
    BuildTooltipText(nid.szTip, ARRAYSIZE(nid.szTip), effectivePercent, enabled, storedPercent, autoNdActive, fullscreenBypassed, activeAppRule, idleDimmed);

    if (!Shell_NotifyIconW(NIM_ADD, &nid)) {
        if (newIcon != nullptr) {
            DestroyIcon(newIcon);
        }
        return false;
    }

    if (currentIcon_ != nullptr) {
        DestroyIcon(currentIcon_);
    }
    currentIcon_ = newIcon;
    lastRenderedPercent_ = initialIconPercent;
    lastRenderedEnabled_ = enabled;
    lastRenderedIdleDimmed_ = idleDimmed;
    lastRenderedStyle_ = style_;
    lastRenderedDarkTaskbar_ = darkTaskbar;
    lastAnimIconTick_ = 0;
    added_ = true;
    return true;
}

void TrayIcon::Destroy() {
    if (added_ && hwnd_ != nullptr) {
        NOTIFYICONDATAW nid = {};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        added_ = false;
    }

    if (currentIcon_ != nullptr) {
        DestroyIcon(currentIcon_);
        currentIcon_ = nullptr;
    }
}

bool TrayIcon::Recreate() {
    if (hwnd_ == nullptr) {
        return false;
    }
    added_ = false;
    return Create(
        hwnd_,
        lastEffectivePercent_,
        lastEnabled_,
        lastStoredPercent_,
        lastAutoNdActive_,
        lastFullscreenBypassed_,
        -1.0f,
        lastActiveAppRule_,
        lastIdleDimmed_
    );
}

void TrayIcon::UpdateVisual(
    int effectivePercent,
    bool enabled,
    int storedPercent,
    bool autoNdActive,
    bool fullscreenBypassed,
    float displayPercentOverride,
    const std::wstring& activeAppRule,
    bool idleDimmed
) {
    const float targetIconPercent = (displayPercentOverride >= 0.0f)
        ? displayPercentOverride
        : static_cast<float>(effectivePercent);

    const bool tipChanged =
        (effectivePercent != lastEffectivePercent_) ||
        (enabled != lastEnabled_) ||
        (storedPercent != lastStoredPercent_) ||
        (autoNdActive != lastAutoNdActive_) ||
        (fullscreenBypassed != lastFullscreenBypassed_) ||
        (activeAppRule != lastActiveAppRule_) ||
        (idleDimmed != lastIdleDimmed_);
    const bool darkTaskbar = (style_ == TrayIconStyle::System) ? IsSystemTaskbarDarkMode() : lastRenderedDarkTaskbar_;
    const bool themeChanged = (style_ == TrayIconStyle::System) && (darkTaskbar != lastRenderedDarkTaskbar_);
    const bool iconChanged =
        (enabled != lastRenderedEnabled_) ||
        (idleDimmed != lastRenderedIdleDimmed_) ||
        (style_ != lastRenderedStyle_) ||
        themeChanged ||
        (enabled && std::fabs(targetIconPercent - lastRenderedPercent_) >= 0.25f);

    lastEffectivePercent_ = effectivePercent;
    lastEnabled_ = enabled;
    lastStoredPercent_ = storedPercent;
    lastAutoNdActive_ = autoNdActive;
    lastFullscreenBypassed_ = fullscreenBypassed;
    lastActiveAppRule_ = activeAppRule;
    lastIdleDimmed_ = idleDimmed;

    if (!added_ || hwnd_ == nullptr || (!tipChanged && !iconChanged)) {
        return;
    }

    HICON newIcon = iconChanged ? CreateGaugeIcon(targetIconPercent, enabled, style_, darkTaskbar, idleDimmed) : nullptr;

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = (tipChanged ? NIF_TIP : 0) | (newIcon != nullptr ? NIF_ICON : 0);
    nid.hIcon = newIcon;
    if (tipChanged) {
        BuildTooltipText(nid.szTip, ARRAYSIZE(nid.szTip), effectivePercent, enabled, storedPercent, autoNdActive, fullscreenBypassed, activeAppRule, idleDimmed);
    }

    if (nid.uFlags == 0) {
        return;
    }

    if (Shell_NotifyIconW(NIM_MODIFY, &nid)) {
        if (newIcon != nullptr) {
            if (currentIcon_ != nullptr) {
                DestroyIcon(currentIcon_);
            }
            currentIcon_ = newIcon;
            lastRenderedPercent_ = targetIconPercent;
            lastRenderedEnabled_ = enabled;
            lastRenderedIdleDimmed_ = idleDimmed;
            lastRenderedStyle_ = style_;
            lastRenderedDarkTaskbar_ = darkTaskbar;
            lastAnimIconTick_ = GetTickCount64();
        }
    } else if (newIcon != nullptr) {
        DestroyIcon(newIcon);
    }
}

void TrayIcon::UpdateGaugeIconAnimated(float displayPercent, bool enabled) {
    if (!added_ || hwnd_ == nullptr) {
        return;
    }
    // 一時 OFF 状態は斜線固定のためアニメーション更新不要
    if (!enabled && !lastRenderedEnabled_) {
        return;
    }

    const ULONGLONG now = GetTickCount64();
    if (lastAnimIconTick_ != 0 && (now - lastAnimIconTick_) < 28) {
        return;
    }
    if (enabled == lastRenderedEnabled_ &&
        lastIdleDimmed_ == lastRenderedIdleDimmed_ &&
        std::fabs(displayPercent - lastRenderedPercent_) < 0.5f) {
        return;
    }

    HICON newIcon = CreateGaugeIcon(displayPercent, enabled, style_, lastRenderedDarkTaskbar_, lastIdleDimmed_);
    if (newIcon == nullptr) {
        return;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON;
    nid.hIcon = newIcon;

    if (Shell_NotifyIconW(NIM_MODIFY, &nid)) {
        if (currentIcon_ != nullptr) {
            DestroyIcon(currentIcon_);
        }
        currentIcon_ = newIcon;
        lastRenderedPercent_ = displayPercent;
        lastRenderedEnabled_ = enabled;
        lastRenderedIdleDimmed_ = lastIdleDimmed_;
        lastRenderedStyle_ = style_;
        lastAnimIconTick_ = now;
    } else {
        DestroyIcon(newIcon);
    }
}

void TrayIcon::ForceRedrawIcon() {
    if (!added_ || hwnd_ == nullptr) {
        return;
    }
    const bool darkTaskbar = (style_ == TrayIconStyle::System) ? IsSystemTaskbarDarkMode() : lastRenderedDarkTaskbar_;
    HICON newIcon = CreateGaugeIcon(lastRenderedPercent_, lastRenderedEnabled_, style_, darkTaskbar, lastIdleDimmed_);
    if (newIcon == nullptr) {
        return;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON;
    nid.hIcon = newIcon;

    if (Shell_NotifyIconW(NIM_MODIFY, &nid)) {
        if (currentIcon_ != nullptr) {
            DestroyIcon(currentIcon_);
        }
        currentIcon_ = newIcon;
        lastRenderedIdleDimmed_ = lastIdleDimmed_;
        lastRenderedStyle_ = style_;
        lastRenderedDarkTaskbar_ = darkTaskbar;
        lastAnimIconTick_ = GetTickCount64();
    } else {
        DestroyIcon(newIcon);
    }
}

void TrayIcon::SetStyle(TrayIconStyle style) {
    const bool changed = (style_ != style);
    style_ = style;
    if (changed && added_) {
        ForceRedrawIcon();
    }
}

void TrayIcon::RefreshTheme() {
    if (!added_ || style_ != TrayIconStyle::System) {
        return;
    }
    const bool darkTaskbar = IsSystemTaskbarDarkMode();
    if (darkTaskbar != lastRenderedDarkTaskbar_) {
        ForceRedrawIcon();
    }
}

void TrayIcon::ShowContextMenu(
    HWND hwnd,
    int effectivePercent,
    bool enabled,
    int storedPercent,
    bool fullscreenBypassed,
    bool autoNdEnabled,
    bool autoNdActive,
    bool autoStartEnabled,
    bool /*shiftHeld*/,
    const std::wstring& activeAppRule,
    const TrayQuickAppRuleInfo& quickAppRule,
    bool idleDimmed
) {
    if (menuOpen_) {
        return;
    }
    menuOpen_ = true;

    POINT cursorPos = {};
    GetCursorPos(&cursorPos);

    // 現在のステータス文字列を組み立てる
    wchar_t statusText[128] = {};
    if (!enabled) {
        std::swprintf(statusText, ARRAYSIZE(statusText), L"状態: 一時OFF（記憶: %d%%）", storedPercent);
    } else if (fullscreenBypassed) {
        std::swprintf(statusText, ARRAYSIZE(statusText), L"状態: 一時解除中（フルスクリーン）");
    } else if (!activeAppRule.empty()) {
        const std::wstring shortRule = TruncateRuleLabel(activeAppRule);
        std::swprintf(statusText, ARRAYSIZE(statusText), L"明るさ: %d%%（ルール: %ls）", effectivePercent, shortRule.c_str());
    } else if (idleDimmed) {
        std::swprintf(statusText, ARRAYSIZE(statusText), L"明るさ: %d%%（省エネ減光中）", effectivePercent);
    } else if (effectivePercent >= 100) {
        std::swprintf(statusText, ARRAYSIZE(statusText), L"明るさ: 100%%（減光なし）");
    } else {
        std::swprintf(
            statusText,
            ARRAYSIZE(statusText),
            L"明るさ: %d%%（%d%% 減光中）",
            effectivePercent,
            100 - effectivePercent
        );
    }
    const std::wstring statusLabel(statusText);
    const bool isDimming = enabled && (effectivePercent < 100);

    // メニュー表示中に Shift を押す／離すだけでリアルタイムに項目を切り替えられる
    const UINT selectedCmd = ShowFluentContextMenu(
        hwnd,
        cursorPos,
        [&](bool shiftDown) {
            std::vector<FluentMenuItem> items;

            // 1. ステータス表示行（無効化・明るさアイコン付き）
            FluentMenuItem statusItem;
            statusItem.enabled = false;
            statusItem.accentIcon = isDimming;
            statusItem.iconGlyph = L"\uE706"; // Brightness (太陽)
            statusItem.label = statusLabel;
            items.push_back(std::move(statusItem));

            FluentMenuItem sep;
            sep.isSeparator = true;
            items.push_back(sep);

            // 2. 設定...
            FluentMenuItem settingsItem;
            settingsItem.commandId = kMenuCmdSettings;
            settingsItem.iconGlyph = L"\uE713"; // Settings (歯車)
            settingsItem.label = L"設定...";
            items.push_back(std::move(settingsItem));

            // 2.5. 最前面アプリのアプリ別ルール追加／編集（カスケードサブメニュー＋実寸ライブ Peek）
            if (quickAppRule.available && !quickAppRule.displayName.empty()) {
                FluentMenuItem appRuleRoot;
                appRuleRoot.iconGlyph = L"\uE71D"; // AllApps
                appRuleRoot.label = quickAppRule.alreadyRegistered
                    ? L"アプリ別ルールを編集"
                    : L"アプリ別ルールに追加";
                if (quickAppRule.previewHwnd != nullptr && IsWindow(quickAppRule.previewHwnd)) {
                    appRuleRoot.previewHwnd = quickAppRule.previewHwnd;
                }

                FluentMenuItem appHeader;
                appHeader.enabled = false;
                appHeader.iconGlyph = L"\uE737"; // App（カスタムアイコン未取得時のフォールバック）
                appHeader.customIcon = quickAppRule.appIcon;
                appHeader.label = TruncateRuleLabel(quickAppRule.displayName, 24);
                appRuleRoot.subItems.push_back(std::move(appHeader));
                appRuleRoot.subItems.push_back(sep);

                if (quickAppRule.alreadyRegistered) {
                    FluentMenuItem toggleItem;
                    toggleItem.commandId = kMenuCmdToggleTopAppRule;
                    toggleItem.checked = quickAppRule.ruleEnabled;
                    toggleItem.label = L"ルールを有効にする";
                    appRuleRoot.subItems.push_back(std::move(toggleItem));

                    FluentMenuItem editItem;
                    editItem.commandId = kMenuCmdOpenAppRuleDetails;
                    editItem.iconGlyph = L"\uE70F"; // Edit
                    editItem.label = L"詳細を編集...";
                    appRuleRoot.subItems.push_back(std::move(editItem));
                } else {
                    FluentMenuItem quickAddItem;
                    quickAddItem.commandId = kMenuCmdQuickAddAppRule;
                    quickAddItem.iconGlyph = L"\uE710"; // Add
                    quickAddItem.label = L"対象に追加";
                    appRuleRoot.subItems.push_back(std::move(quickAddItem));

                    FluentMenuItem detailsItem;
                    detailsItem.commandId = kMenuCmdOpenAppRuleDetails;
                    detailsItem.iconGlyph = L"\uE713"; // Settings
                    detailsItem.label = L"詳細を設定...";
                    appRuleRoot.subItems.push_back(std::move(detailsItem));
                }

                items.push_back(std::move(appRuleRoot));
            }

            // 3. リセット (100%)
            FluentMenuItem resetItem;
            resetItem.commandId = kMenuCmdReset;
            resetItem.iconGlyph = L"\uE72C"; // Refresh / Reset
            resetItem.label = L"リセット (100%)";
            resetItem.shortcutText = L"Ctrl+Alt+Shift+0";
            items.push_back(std::move(resetItem));

            // 4. オート ND
            FluentMenuItem autoNdItem;
            autoNdItem.commandId = kMenuCmdToggleAutoNd;
            autoNdItem.checked = autoNdEnabled;
            autoNdItem.label = (autoNdEnabled && !autoNdActive)
                ? L"オート ND（待機中）"
                : L"オート ND";
            items.push_back(std::move(autoNdItem));

            // 5. Windows 起動時に自動起動
            FluentMenuItem startupItem;
            startupItem.commandId = kMenuCmdToggleAutoStart;
            startupItem.checked = autoStartEnabled;
            startupItem.label = L"Windows 起動時に自動起動";
            items.push_back(std::move(startupItem));

            // 5. Shift 押下中のみ上級者項目をリアルタイム表示（UClock 方式）
            if (shiftDown) {
                items.push_back(sep);

                FluentMenuItem openIniItem;
                openIniItem.commandId = kMenuCmdOpenIni;
                openIniItem.iconGlyph = L"\uE8A5"; // Document
                openIniItem.label = L"設定ファイルを開く (NDGlass.ini)";
                items.push_back(std::move(openIniItem));

                FluentMenuItem reloadItem;
                reloadItem.commandId = kMenuCmdReloadIni;
                reloadItem.iconGlyph = L"\uE777"; // Sync / Reload
                reloadItem.label = L"設定を再読み込み";
                items.push_back(std::move(reloadItem));
            }

            items.push_back(sep);

            // 6. 終了
            FluentMenuItem exitItem;
            exitItem.commandId = kMenuCmdExit;
            exitItem.iconGlyph = L"\uE7E8"; // Power
            exitItem.label = L"NDGlass を終了";
            items.push_back(std::move(exitItem));

            return items;
        }
    );

    menuOpen_ = false;

    if (selectedCmd != 0) {
        PostMessageW(hwnd, WM_COMMAND, static_cast<WPARAM>(selectedCmd), 0);
    }
}

bool TrayIcon::ShowBalloonNotification(const std::wstring& title, const std::wstring& body, HICON appIcon) {
    if (!added_ || hwnd_ == nullptr) {
        return false;
    }

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = (appIcon != nullptr)
        ? (NIIF_USER | NIIF_LARGE_ICON)
        : NIIF_INFO;
    nid.hBalloonIcon = appIcon;

    wcsncpy_s(nid.szInfoTitle, ARRAYSIZE(nid.szInfoTitle), title.c_str(), _TRUNCATE);
    wcsncpy_s(nid.szInfo, ARRAYSIZE(nid.szInfo), body.c_str(), _TRUNCATE);
    return Shell_NotifyIconW(NIM_MODIFY, &nid) != FALSE;
}

namespace {

// 省エネ減光中（idleDimmed）にトレイアイコン右下へ三日月バッジを重ね描画する（案 1: 大きめ＋余裕位置）
void DrawIdleMoonBadge(Gdiplus::Graphics& g, float sizeF, bool isOriginal, bool useLightInk) {
    const float bx = sizeF * 0.67f;
    const float by = sizeF * 0.67f;
    const float haloR = sizeF * 0.33f;

    if (isOriginal) {
        Gdiplus::SolidBrush haloBrush(Gdiplus::Color(245, 14, 17, 26));
        g.FillEllipse(&haloBrush, bx - haloR, by - haloR, haloR * 2.0f, haloR * 2.0f);
    } else {
        // モノクロ系は右下を透過でくり抜いてから三日月を描き、Windows 11 標準バッジ風に馴染ませる
        const Gdiplus::CompositingMode prevMode = g.GetCompositingMode();
        g.SetCompositingMode(Gdiplus::CompositingModeSourceCopy);
        Gdiplus::SolidBrush clearBrush(Gdiplus::Color(0, 0, 0, 0));
        g.FillEllipse(&clearBrush, bx - haloR, by - haloR, haloR * 2.0f, haloR * 2.0f);
        g.SetCompositingMode(prevMode);
    }

    constexpr double kPi = 3.14159265358979323846;
    constexpr double kRadToDeg = 180.0 / kPi;
    const double R = static_cast<double>(sizeF * 0.285f);
    const double phiDeg = -32.0;
    const double phi = phiDeg * (kPi / 180.0);
    const double d = 0.52 * R;
    const double r = 0.75 * R;
    const double cutX = static_cast<double>(bx) + d * std::cos(phi);
    const double cutY = static_cast<double>(by) + d * std::sin(phi);
    const double alphaDeg = std::acos((R * R + d * d - r * r) / (2.0 * R * d)) * kRadToDeg;
    const double betaDeg = std::acos((r * r + d * d - R * R) / (2.0 * r * d)) * kRadToDeg;

    Gdiplus::GraphicsPath moonPath;
    moonPath.AddArc(
        static_cast<Gdiplus::REAL>(bx - R),
        static_cast<Gdiplus::REAL>(by - R),
        static_cast<Gdiplus::REAL>(R * 2.0),
        static_cast<Gdiplus::REAL>(R * 2.0),
        static_cast<Gdiplus::REAL>(phiDeg + alphaDeg),
        static_cast<Gdiplus::REAL>(360.0 - 2.0 * alphaDeg)
    );
    moonPath.AddArc(
        static_cast<Gdiplus::REAL>(cutX - r),
        static_cast<Gdiplus::REAL>(cutY - r),
        static_cast<Gdiplus::REAL>(r * 2.0),
        static_cast<Gdiplus::REAL>(r * 2.0),
        static_cast<Gdiplus::REAL>(phiDeg + 180.0 + betaDeg),
        static_cast<Gdiplus::REAL>(-2.0 * betaDeg)
    );
    moonPath.CloseFigure();

    const BYTE monoInk = useLightInk ? 255 : 24;
    const Gdiplus::Color moonColor = isOriginal
        ? Gdiplus::Color(255, 255, 217, 90)
        : Gdiplus::Color(255, monoInk, monoInk, monoInk);
    Gdiplus::SolidBrush moonBrush(moonColor);
    g.FillPath(&moonBrush, &moonPath);
}

} // namespace

HICON TrayIcon::CreateGaugeIcon(float displayPercent, bool enabled, TrayIconStyle style, bool darkTaskbar, bool idleDimmed) const {
    // システムの DPI に合わせた最適なトレイアイコンサイズを取得
    UINT dpi = GetDpiForSystem();
    if (dpi == 0) {
        dpi = 96;
    }
    int iconSize = GetSystemMetricsForDpi(SM_CXSMICON, dpi);
    iconSize = (std::max)(16, (std::min)(iconSize, 64));

    Gdiplus::Bitmap bitmap(iconSize, iconSize, PixelFormat32bppARGB);
    Gdiplus::Graphics graphics(&bitmap);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    graphics.Clear(Gdiplus::Color(0, 0, 0, 0));

    const float sizeF = static_cast<float>(iconSize);

    if (style != TrayIconStyle::Original) {
        // モノクロ（Windows 11 純正風・透過ベース＋単色リングゲージ）
        // システム: タスクバーテーマ連動 / ダーク: 暗い背景向けの白 / ライト: 明るい背景向けの黒
        const bool useLightInk = (style == TrayIconStyle::Dark) ||
            (style == TrayIconStyle::System && darkTaskbar);
        const BYTE ink = useLightInk ? 255 : 24;

        const float strokeWidth = (std::max)(1.9f, sizeF * 0.135f);
        const float outerPad = (std::max)(1.0f, sizeF * 0.08f);
        const float ringMargin = outerPad + strokeWidth * 0.5f;
        const float ringDiameter = sizeF - (ringMargin * 2.0f);

        if (!enabled) {
            // 一時 OFF 状態: 控えめな単色リング＋くっきり斜線
            Gdiplus::Pen offRingPen(
                Gdiplus::Color(useLightInk ? 135 : 120, ink, ink, ink),
                strokeWidth * 0.92f
            );
            graphics.DrawEllipse(&offRingPen, ringMargin, ringMargin, ringDiameter, ringDiameter);

            const float inset = sizeF * 0.24f;
            Gdiplus::Pen slashPen(
                Gdiplus::Color(useLightInk ? 235 : 225, ink, ink, ink),
                (std::max)(1.6f, strokeWidth * 0.85f)
            );
            slashPen.SetStartCap(Gdiplus::LineCapRound);
            slashPen.SetEndCap(Gdiplus::LineCapRound);
            graphics.DrawLine(&slashPen, inset, sizeF - inset, sizeF - inset, inset);
        } else {
            const float clamped = (std::max)(0.0f, (std::min)(displayPercent, 100.0f));
            const bool isFull = (clamped >= 99.8f);

            // 背景トラックリング（省エネ減光中は少し控えめにして三日月を際立たせる）
            if (!isFull) {
                const BYTE trackAlpha = static_cast<BYTE>(idleDimmed
                    ? (useLightInk ? 56 : 46)
                    : (useLightInk ? 72 : 60));
                Gdiplus::Pen trackPen(
                    Gdiplus::Color(trackAlpha, ink, ink, ink),
                    strokeWidth * 0.90f
                );
                graphics.DrawEllipse(&trackPen, ringMargin, ringMargin, ringDiameter, ringDiameter);
            }

            // 現在値の円弧ゲージ（省エネ減光中は約 75% に落として三日月を主役にする）
            const float sweepAngle = 360.0f * (clamped / 100.0f);
            const BYTE gaugeAlpha = static_cast<BYTE>(idleDimmed
                ? (useLightInk ? 185 : 178)
                : (useLightInk ? 245 : 235));
            Gdiplus::Pen gaugePen(
                Gdiplus::Color(gaugeAlpha, ink, ink, ink),
                strokeWidth
            );
            gaugePen.SetStartCap(Gdiplus::LineCapRound);
            gaugePen.SetEndCap(Gdiplus::LineCapRound);

            if (isFull) {
                graphics.DrawEllipse(&gaugePen, ringMargin, ringMargin, ringDiameter, ringDiameter);
            } else if (sweepAngle > 0.2f) {
                graphics.DrawArc(&gaugePen, ringMargin, ringMargin, ringDiameter, ringDiameter, -90.0f, sweepAngle);
            }

            if (idleDimmed) {
                DrawIdleMoonBadge(graphics, sizeF, false, useLightInk);
            }
        }

        HICON hIcon = nullptr;
        if (bitmap.GetHICON(&hIcon) != Gdiplus::Ok) {
            return nullptr;
        }
        return hIcon;
    }

    const float cx = sizeF * 0.5f;
    const float cy = sizeF * 0.5f;
    const float bgMargin = (std::max)(0.5f, sizeF * 0.035f);
    const float bgDiameter = sizeF - (bgMargin * 2.0f);

    const float strokeWidth = (std::max)(2.1f, sizeF * 0.145f);
    const float ringMargin = bgMargin + strokeWidth * 0.62f;
    const float ringDiameter = sizeF - (ringMargin * 2.0f);

    // 1. ベース円盤（白タスクバー／黒タスクバーどちらでも輪郭がはっきり見える黒アルマイト背景）
    {
        Gdiplus::SolidBrush bgBrush(Gdiplus::Color(240, 18, 20, 28));
        graphics.FillEllipse(&bgBrush, bgMargin, bgMargin, bgDiameter, bgDiameter);
    }

    // 2. 背景トラックリング
    {
        Gdiplus::Pen trackPen(Gdiplus::Color(idleDimmed ? 80 : 105, 118, 128, 146), strokeWidth);
        graphics.DrawEllipse(&trackPen, ringMargin, ringMargin, ringDiameter, ringDiameter);
    }

    if (!enabled) {
        // 一時 OFF 状態: 落ち着いたグレーのリング + くっきり斜線
        Gdiplus::Pen offRingPen(Gdiplus::Color(210, 152, 160, 176), strokeWidth);
        graphics.DrawEllipse(&offRingPen, ringMargin, ringMargin, ringDiameter, ringDiameter);

        const float inset = sizeF * 0.30f;
        Gdiplus::Pen slashPen(Gdiplus::Color(235, 195, 204, 220), (std::max)(1.6f, strokeWidth * 0.72f));
        slashPen.SetStartCap(Gdiplus::LineCapRound);
        slashPen.SetEndCap(Gdiplus::LineCapRound);
        graphics.DrawLine(&slashPen, inset, sizeF - inset, sizeF - inset, inset);
    } else {
        const float clamped = (std::max)(0.0f, (std::min)(displayPercent, 100.0f));
        const bool isFull = (clamped >= 99.8f);

        // 3. 中央のデフォルメ光学ガラス（漆黒ベース＋右上のパープル青系 1 点反射）
        const float glassR = (std::max)(2.0f, (ringDiameter - strokeWidth) * 0.48f);
        const Gdiplus::RectF glassRect(cx - glassR, cy - glassR, glassR * 2.0f, glassR * 2.0f);
        {
            Gdiplus::GraphicsPath glassPath;
            glassPath.AddEllipse(glassRect);
            const Gdiplus::GraphicsState state = graphics.Save();
            graphics.SetClip(&glassPath);

            Gdiplus::SolidBrush baseBrush(Gdiplus::Color(255, 8, 10, 16));
            graphics.FillEllipse(&baseBrush, glassRect);

            Gdiplus::LinearGradientBrush reflBrush(
                Gdiplus::PointF(cx + glassR, cy - glassR),
                Gdiplus::PointF(cx - glassR, cy + glassR),
                Gdiplus::Color(255, 0, 0, 0),
                Gdiplus::Color(0, 0, 0, 0)
            );
            const int boost = isFull ? 35 : 0;
            const BYTE r0 = static_cast<BYTE>((std::min)(255, 175 + boost));
            const BYTE g0 = static_cast<BYTE>((std::min)(255, 128 + boost));
            const Gdiplus::Color colors[4] = {
                Gdiplus::Color(idleDimmed ? 185 : 245, r0, g0, 255),
                Gdiplus::Color(idleDimmed ? 162 : 215, 126, 72, 240),
                Gdiplus::Color(0, 10, 14, 24),
                Gdiplus::Color(0, 10, 14, 24)
            };
            const Gdiplus::REAL positions[4] = { 0.0f, 0.25f, 0.52f, 1.0f };
            reflBrush.SetInterpolationColors(colors, positions, 4);
            graphics.FillEllipse(&reflBrush, glassRect);

            graphics.Restore(state);
        }

        // 4. 外周の明るさ割合ゲージアーク（省エネ減光中は約 75% に落として三日月を際立たせる）
        const float sweepAngle = 360.0f * (clamped / 100.0f);
        const Gdiplus::Color gaugeColor = idleDimmed
            ? Gdiplus::Color(190, 76, 212, 255)
            : (isFull
                ? Gdiplus::Color(245, 74, 202, 244)    // 100%: 落ち着きのある爽やかなシアン (#4ACAF4)
                : Gdiplus::Color(255, 76, 212, 255));  // 減光中: 鮮やかなシアン (#4CD4FF)

        Gdiplus::Pen gaugePen(gaugeColor, strokeWidth);
        gaugePen.SetStartCap(Gdiplus::LineCapRound);
        gaugePen.SetEndCap(Gdiplus::LineCapRound);

        if (isFull) {
            graphics.DrawEllipse(&gaugePen, ringMargin, ringMargin, ringDiameter, ringDiameter);
        } else if (sweepAngle > 0.2f) {
            graphics.DrawArc(&gaugePen, ringMargin, ringMargin, ringDiameter, ringDiameter, -90.0f, sweepAngle);
        }

        if (idleDimmed) {
            DrawIdleMoonBadge(graphics, sizeF, true, true);
        }
    }

    HICON hIcon = nullptr;
    if (bitmap.GetHICON(&hIcon) != Gdiplus::Ok) {
        return nullptr;
    }
    return hIcon;
}

void TrayIcon::BuildTooltipText(
    wchar_t* buffer,
    size_t bufferCount,
    int effectivePercent,
    bool enabled,
    int storedPercent,
    bool autoNdActive,
    bool fullscreenBypassed,
    const std::wstring& activeAppRule,
    bool idleDimmed
) const {
    const wchar_t* autoSuffix = autoNdActive ? L" [オートND]" : L"";
    if (!enabled) {
        std::swprintf(buffer, bufferCount, L"NDGlass: 一時OFF（記憶: %d%%）", storedPercent);
    } else if (fullscreenBypassed) {
        std::swprintf(buffer, bufferCount, L"NDGlass: 100%%（フルスクリーン一時解除中）");
    } else if (!activeAppRule.empty()) {
        const std::wstring shortRule = TruncateRuleLabel(activeAppRule);
        std::swprintf(buffer, bufferCount, L"NDGlass: %d%%（ルール: %ls）", effectivePercent, shortRule.c_str());
    } else if (idleDimmed) {
        std::swprintf(buffer, bufferCount, L"NDGlass: %d%%（省エネ減光中）", effectivePercent);
    } else if (effectivePercent >= 100) {
        std::swprintf(buffer, bufferCount, L"NDGlass: 100%%（減光なし）%s", autoSuffix);
    } else {
        std::swprintf(
            buffer,
            bufferCount,
            L"NDGlass: %d%%（%d%% 減光）%s",
            effectivePercent,
            100 - effectivePercent,
            autoSuffix
        );
    }
}

} // namespace ndglass
