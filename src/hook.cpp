#include "hook.h"

#include <shellapi.h>

namespace ndglass {

namespace {

// WH_MOUSE_LL コールバックは static 関数のため、必要最小限の参照情報をモジュール内で保持
HWND g_hookTargetHwnd = nullptr;
UINT g_hookTrayIconId = 0;
UINT g_hookWheelMessageId = 0;

} // namespace

InputHook::~InputHook() {
    Uninstall();
}

bool InputHook::Install(HWND targetHwnd, UINT trayIconId, UINT wheelMessageId) {
    Uninstall();

    targetHwnd_ = targetHwnd;
    g_hookTargetHwnd = targetHwnd;
    g_hookTrayIconId = trayIconId;
    g_hookWheelMessageId = wheelMessageId;

    // 低レベルマウスフックを登録（トレイアイコン上でのホイール操作を検出）
    mouseHook_ = SetWindowsHookExW(WH_MOUSE_LL, LowLevelMouseProc, GetModuleHandleW(nullptr), 0);

    // 緊急解除グローバルホットキー登録: Ctrl + Alt + Shift + 0（メインキー・テンキー両対応）
    constexpr UINT kEmergencyModifiers = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT;
    mainHotkeyRegistered_ = (RegisterHotKey(targetHwnd_, kHotkeyEmergencyResetMain, kEmergencyModifiers, '0') != FALSE);
    numpadHotkeyRegistered_ = (RegisterHotKey(targetHwnd_, kHotkeyEmergencyResetNumpad, kEmergencyModifiers, VK_NUMPAD0) != FALSE);

    return mouseHook_ != nullptr;
}

void InputHook::Uninstall() {
    if (mouseHook_ != nullptr) {
        UnhookWindowsHookEx(mouseHook_);
        mouseHook_ = nullptr;
    }

    if (targetHwnd_ != nullptr) {
        if (mainHotkeyRegistered_) {
            UnregisterHotKey(targetHwnd_, kHotkeyEmergencyResetMain);
            mainHotkeyRegistered_ = false;
        }
        if (numpadHotkeyRegistered_) {
            UnregisterHotKey(targetHwnd_, kHotkeyEmergencyResetNumpad);
            numpadHotkeyRegistered_ = false;
        }
        targetHwnd_ = nullptr;
    }

    g_hookTargetHwnd = nullptr;
    g_hookTrayIconId = 0;
    g_hookWheelMessageId = 0;
}

LRESULT CALLBACK InputHook::LowLevelMouseProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && wParam == WM_MOUSEWHEEL && g_hookTargetHwnd != nullptr) {
        const auto* ms = reinterpret_cast<const MSLLHOOKSTRUCT*>(lParam);
        if (ms != nullptr) {
            NOTIFYICONIDENTIFIER nii = {};
            nii.cbSize = sizeof(nii);
            nii.hWnd = g_hookTargetHwnd;
            nii.uID = g_hookTrayIconId;

            RECT iconRect = {};
            if (SUCCEEDED(Shell_NotifyIconGetRect(&nii, &iconRect)) && PtInRect(&iconRect, ms->pt)) {
                // フック実行時点の Shift 押下状態を wParam へ載せて非同期通知（1% 微調整判定のズレを防止）
                const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
                PostMessageW(
                    g_hookTargetHwnd,
                    g_hookWheelMessageId,
                    shiftHeld ? 1 : 0,
                    static_cast<LPARAM>(ms->mouseData)
                );
                return 1;
            }
        }
    }

    return CallNextHookEx(nullptr, nCode, wParam, lParam);
}

} // namespace ndglass
