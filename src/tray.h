#pragma once

#include <windows.h>

// タスクトレイアイコンの動的描画・ツールチップ・コンテキストメニュー管理

namespace ndglass {

constexpr UINT kTrayIconId = 1;
constexpr UINT WM_APP_TRAY_CALLBACK = WM_APP + 1;
constexpr UINT WM_APP_TRAY_WHEEL = WM_APP + 2;

// コンテキストメニューのコマンド ID
constexpr UINT kMenuCmdSettings = 1000;
constexpr UINT kMenuCmdReset = 1001;
constexpr UINT kMenuCmdToggleAutoStart = 1002;
constexpr UINT kMenuCmdOpenIni = 1003;
constexpr UINT kMenuCmdReloadIni = 1004;
constexpr UINT kMenuCmdExit = 1005;

class TrayIcon {
public:
    TrayIcon() = default;
    ~TrayIcon();

    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    // タスクトレイへアイコンを登録する
    bool Create(HWND hwnd, int effectivePercent, bool enabled, int storedPercent);

    // タスクトレイからアイコンを削除し、リソースを解放する
    void Destroy();

    // Explorer.exe 再起動時 (TaskbarCreated) にトレイアイコンを再登録する
    bool Recreate();

    // 現在の明るさ・ON/OFF 状態に応じてアイコンとツールチップをリアルタイム更新する
    void UpdateVisual(int effectivePercent, bool enabled, int storedPercent);

    // 右クリック時のコンテキストメニューを表示する（Shift 押下時は上級者項目を追加）
    void ShowContextMenu(
        HWND hwnd,
        int effectivePercent,
        bool enabled,
        int storedPercent,
        bool autoStartEnabled,
        bool shiftHeld
    );

private:
    HICON CreateGaugeIcon(int effectivePercent, bool enabled) const;
    void BuildTooltipText(wchar_t* buffer, size_t bufferCount, int effectivePercent, bool enabled, int storedPercent) const;

    HWND hwnd_ = nullptr;
    HICON currentIcon_ = nullptr;
    bool added_ = false;
    bool menuOpen_ = false;

    // TaskbarCreated での再作成用に最新状態を保持
    int lastEffectivePercent_ = 100;
    bool lastEnabled_ = true;
    int lastStoredPercent_ = 70;
};

} // namespace ndglass
