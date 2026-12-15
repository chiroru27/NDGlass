#pragma once

#include <windows.h>

// 低レベルマウスフック (WH_MOUSE_LL) によるトレイアイコン上ホイール監視 & 緊急解除ホットキー管理

namespace ndglass {

// グローバルホットキー ID (緊急解除: Ctrl + Alt + Shift + 0)
constexpr int kHotkeyEmergencyResetMain = 1;
constexpr int kHotkeyEmergencyResetNumpad = 2;

class InputHook {
public:
    InputHook() = default;
    ~InputHook();

    InputHook(const InputHook&) = delete;
    InputHook& operator=(const InputHook&) = delete;

    // マウスフックと緊急解除ホットキーを登録する
    bool Install(HWND targetHwnd, UINT trayIconId, UINT wheelMessageId);

    // マウスフックとホットキーを確実に解除する
    void Uninstall();

    bool IsMouseHookInstalled() const { return mouseHook_ != nullptr; }
    bool IsEmergencyHotkeyRegistered() const { return mainHotkeyRegistered_ || numpadHotkeyRegistered_; }

private:
    static LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam);

    HWND targetHwnd_ = nullptr;
    HHOOK mouseHook_ = nullptr;
    bool mainHotkeyRegistered_ = false;
    bool numpadHotkeyRegistered_ = false;
};

} // namespace ndglass
