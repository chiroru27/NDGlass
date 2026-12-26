#pragma once

#include <windows.h>

#include "config.h"

// タスクトレイアイコンの動的描画・ツールチップ・コンテキストメニュー管理

namespace ndglass {

constexpr UINT kTrayIconId = 1;
constexpr UINT WM_APP_TRAY_CALLBACK = WM_APP + 1;
constexpr UINT WM_APP_TRAY_WHEEL = WM_APP + 2;

// コンテキストメニューのコマンド ID
constexpr UINT kMenuCmdSettings = 1000;
constexpr UINT kMenuCmdReset = 1001;
constexpr UINT kMenuCmdToggleAutoNd = 1006;
constexpr UINT kMenuCmdToggleAutoStart = 1002;
constexpr UINT kMenuCmdOpenIni = 1003;
constexpr UINT kMenuCmdReloadIni = 1004;
constexpr UINT kMenuCmdExit = 1005;
constexpr UINT kMenuCmdQuickAddAppRule = 1007;
constexpr UINT kMenuCmdOpenAppRuleDetails = 1008;
constexpr UINT kMenuCmdToggleTopAppRule = 1009;

// 右クリックメニュー「アプリ別ルール」サブメニュー表示用の最前面アプリ情報
struct TrayQuickAppRuleInfo {
    bool available = false;
    bool alreadyRegistered = false;
    bool ruleEnabled = true;
    std::wstring displayName;
    HWND previewHwnd = nullptr; // DWM ライブサムネイル対象ウィンドウ
    HICON appIcon = nullptr;    // 本物のアプリアイコン（呼び出し側所有）
};

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    // タスクトレイへアイコンを登録する
    bool Create(
        HWND hwnd,
        int effectivePercent,
        bool enabled,
        int storedPercent,
        bool autoNdActive = false,
        bool fullscreenBypassed = false,
        float displayPercentOverride = -1.0f,
        const std::wstring& activeAppRule = {},
        bool idleDimmed = false
    );

    // タスクトレイからアイコンを削除し、リソースを解放する
    void Destroy();

    // Explorer.exe 再起動時 (TaskbarCreated) にトレイアイコンを再登録する
    bool Recreate();

    // 現在の明るさ・ON/OFF 状態に応じてアイコンとツールチップを差分更新する（変化なし時はスキップ）
    void UpdateVisual(
        int effectivePercent,
        bool enabled,
        int storedPercent,
        bool autoNdActive = false,
        bool fullscreenBypassed = false,
        float displayPercentOverride = -1.0f,
        const std::wstring& activeAppRule = {},
        bool idleDimmed = false
    );

    // アニメーション中の円弧ゲージ専用軽量更新（約 35fps 上限・NIF_ICON のみ送信）
    void UpdateGaugeIconAnimated(float displayPercent, bool enabled);

    // トレイアイコンのスタイルを変更し、表示中であれば即時再描画する
    void SetStyle(TrayIconStyle style);

    // システムテーマ変更時（WM_SETTINGCHANGE）にシステム連動スタイルを再描画する
    void RefreshTheme();

    // 右クリック時のコンテキストメニューを表示する（Shift 押下時は上級者項目を追加）
    void ShowContextMenu(
        HWND hwnd,
        int effectivePercent,
        bool enabled,
        int storedPercent,
        bool fullscreenBypassed,
        bool autoNdEnabled,
        bool autoNdActive,
        bool autoStartEnabled,
        bool shiftHeld,
        const std::wstring& activeAppRule = {},
        const TrayQuickAppRuleInfo& quickAppRule = {},
        bool idleDimmed = false
    );

    // Windows 通知センターへトレイ通知（NIF_INFO）を表示する（クリック時は NIN_BALLOONUSERCLICK が届く）
    bool ShowBalloonNotification(const std::wstring& title, const std::wstring& body, HICON appIcon = nullptr);

private:
    HICON CreateGaugeIcon(float displayPercent, bool enabled, TrayIconStyle style, bool darkTaskbar, bool idleDimmed) const;
    void ForceRedrawIcon();
    void BuildTooltipText(
        wchar_t* buffer,
        size_t bufferCount,
        int effectivePercent,
        bool enabled,
        int storedPercent,
        bool autoNdActive,
        bool fullscreenBypassed,
        const std::wstring& activeAppRule,
        bool idleDimmed
    ) const;

    HWND hwnd_ = nullptr;
    HICON currentIcon_ = nullptr;
    bool added_ = false;
    bool menuOpen_ = false;

    // TaskbarCreated での再作成および差分更新スキップ用に最新状態を保持
    int lastEffectivePercent_ = 100;
    bool lastEnabled_ = true;
    int lastStoredPercent_ = 70;
    bool lastAutoNdActive_ = false;
    bool lastFullscreenBypassed_ = false;
    std::wstring lastActiveAppRule_;
    bool lastIdleDimmed_ = false;
    float lastRenderedPercent_ = 100.0f;
    bool lastRenderedEnabled_ = true;
    bool lastRenderedIdleDimmed_ = false;
    TrayIconStyle style_ = TrayIconStyle::Original;
    TrayIconStyle lastRenderedStyle_ = TrayIconStyle::Original;
    bool lastRenderedDarkTaskbar_ = true;
    ULONGLONG lastAnimIconTick_ = 0;
};

} // namespace ndglass
