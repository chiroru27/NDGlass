// NDGlass: Windows 11 HDR 環境向け 無彩色可変 ND フィルター常駐アプリ

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <dwmapi.h>
#include <objidl.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <cwctype>
#include <string>

#include "config.h"
#include "dimmer.h"
#include "hook.h"
#include "resource_ids.h"
#include "settings_window.h"
#include "touchpad_watcher.h"
#include "tray.h"

namespace {

constexpr wchar_t kWindowClassName[] = L"NDGlassHiddenMessageWindow";
constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\NDGlass_SingleInstance_Mutex";

constexpr UINT_PTR kSaveConfigTimerId = 1;
constexpr UINT kSaveConfigDebounceMs = 500;
constexpr UINT_PTR kAnimTimerId = 2;
constexpr UINT kAnimTimerIntervalMs = 8;
constexpr UINT_PTR kSingleClickTimerId = 3;
constexpr UINT kDoubleClickDelayMs = 220; // UClock と同一の 220ms 保留判定

// 既存インスタンス制御・タッチパッド通知用のプライベートメッセージ
constexpr UINT WM_APP_TRAY_TOUCHPAD_WHEEL = WM_APP + 3;
constexpr UINT WM_APP_CMD_OPEN_SETTINGS = WM_APP + 10;
constexpr UINT WM_APP_CMD_RESET = WM_APP + 11;
constexpr UINT WM_APP_CMD_RELOAD = WM_APP + 12;
constexpr UINT WM_APP_CMD_EXIT = WM_APP + 13;

enum class CliCommand {
    None,
    OpenSettings,
    Reset,
    Reload,
    Exit,
};

struct AppState {
    HINSTANCE hInstance = nullptr;
    ndglass::Dimmer dimmer;
    ndglass::TrayIcon tray;
    ndglass::InputHook hook;
    ndglass::TouchpadWatcher touchpad;
    ndglass::SettingsWindow settingsWindow;
    ndglass::AppConfig config;
    UINT taskbarCreatedMsg = 0;
    int wheelDeltaAccum = 0;
    ULONGLONG lastTouchpadTick = 0;
    bool animTimerActive = false;
    bool pendingSingleClick = false;
    bool suppressNextLButtonUp = false;
    bool cleanedUp = false;
};

AppState* g_app = nullptr;

// コマンドライン引数を解析する
CliCommand ParseCommandLine() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return CliCommand::None;
    }

    CliCommand cmd = CliCommand::None;
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        for (wchar_t& ch : arg) {
            ch = static_cast<wchar_t>(std::towlower(ch));
        }
        if (arg == L"--settings") {
            cmd = CliCommand::OpenSettings;
            break;
        }
        if (arg == L"--reset") {
            cmd = CliCommand::Reset;
            break;
        }
        if (arg == L"--reload") {
            cmd = CliCommand::Reload;
            break;
        }
        if (arg == L"--exit" || arg == L"--unload") {
            cmd = CliCommand::Exit;
            break;
        }
    }

    LocalFree(argv);
    return cmd;
}

// アニメーション中のみ高頻度タイマーを起動し、停止時は確実に止めてアイドル負荷 0% を維持
void SyncAnimationTimer(HWND hwnd) {
    if (g_app == nullptr) {
        return;
    }
    if (g_app->dimmer.IsAnimating()) {
        if (!g_app->animTimerActive) {
            SetTimer(hwnd, kAnimTimerId, kAnimTimerIntervalMs, nullptr);
            g_app->animTimerActive = true;
        }
    } else if (g_app->animTimerActive) {
        KillTimer(hwnd, kAnimTimerId);
        g_app->animTimerActive = false;
    }
}

// 現在の状態を AppConfig へ反映し、INI へ即時保存する
void PersistConfigNow(HWND hwnd) {
    if (g_app == nullptr) {
        return;
    }
    KillTimer(hwnd, kSaveConfigTimerId);

    g_app->config.gainPercent = g_app->dimmer.GetGainPercent();
    g_app->config.enabled = g_app->dimmer.IsEnabled();
    g_app->config.lastNonFullGainPercent = g_app->dimmer.GetLastNonFullGainPercent();
    g_app->config.minGainPercent = g_app->dimmer.GetMinGainPercent();
    g_app->config.maxGainPercent = g_app->dimmer.GetMaxGainPercent();
    g_app->config.smoothTransition = g_app->dimmer.IsSmoothTransitionEnabled();
    ndglass::SaveConfig(g_app->config);
}

// 連続スクロール時のディスク書き込みを抑えるため、500ms 遅延で保存予約する
void ScheduleConfigSave(HWND hwnd) {
    SetTimer(hwnd, kSaveConfigTimerId, kSaveConfigDebounceMs, nullptr);
}

// トレイアイコンのゲージとツールチップを最新状態へ更新する
void SyncTrayVisual() {
    if (g_app == nullptr) {
        return;
    }
    g_app->tray.UpdateVisual(
        g_app->dimmer.GetEffectiveGainPercent(),
        g_app->dimmer.IsEnabled(),
        g_app->dimmer.GetLastNonFullGainPercent()
    );
}

// マウスホイール・タッチパッド共通のスクロール増減処理
void ApplyWheelDelta(HWND hwnd, int delta) {
    if (g_app == nullptr || g_app->settingsWindow.IsConfirming()) {
        return;
    }

    g_app->wheelDeltaAccum += delta;
    const int steps = g_app->wheelDeltaAccum / WHEEL_DELTA;
    if (steps != 0) {
        g_app->wheelDeltaAccum -= steps * WHEEL_DELTA;
        g_app->dimmer.AdjustBySteps(steps, g_app->config.stepPercent);
        SyncAnimationTimer(hwnd);
        SyncTrayVisual();
        ScheduleConfigSave(hwnd);
    }
}

// INI を再読み込みして即座に適用する
void ReloadConfigFromDisk(HWND hwnd) {
    if (g_app == nullptr) {
        return;
    }
    g_app->settingsWindow.CancelPendingConfirm(false);
    g_app->config = ndglass::LoadConfig();
    g_app->dimmer.ApplyState(
        g_app->config.gainPercent,
        g_app->config.enabled,
        g_app->config.lastNonFullGainPercent,
        g_app->config.minGainPercent,
        g_app->config.maxGainPercent,
        g_app->config.smoothTransition
    );
    SyncAnimationTimer(hwnd);
    g_app->settingsWindow.SyncValues(
        g_app->dimmer.GetMinGainPercent(),
        g_app->dimmer.GetMaxGainPercent(),
        g_app->config.stepPercent,
        g_app->config.smoothTransition,
        ndglass::IsAutoStartEnabled()
    );
    SyncTrayVisual();
    KillTimer(hwnd, kSaveConfigTimerId);
}

// 設定ウィンドウを開く（スライダー・チェックボックスのコールバックを接続）
void OpenSettingsDialog(HWND mainHwnd) {
    if (g_app == nullptr) {
        return;
    }

    ndglass::SettingsCallbacks callbacks;
    callbacks.onPreviewMin = [mainHwnd](int previewPercent) {
        if (g_app != nullptr) {
            g_app->dimmer.PreviewPercent(previewPercent);
            SyncAnimationTimer(mainHwnd);
        }
    };
    callbacks.onRevertPreview = [mainHwnd]() {
        if (g_app != nullptr) {
            g_app->dimmer.Reapply();
            SyncAnimationTimer(mainHwnd);
            SyncTrayVisual();
        }
    };
    callbacks.onCommitLimits = [mainHwnd](int minPercent, int maxPercent) {
        if (g_app != nullptr) {
            g_app->dimmer.SetLimits(minPercent, maxPercent, true);
            SyncAnimationTimer(mainHwnd);
            SyncTrayVisual();
            PersistConfigNow(mainHwnd);
        }
    };
    callbacks.onCommitStep = [mainHwnd](int stepPercent) {
        if (g_app != nullptr) {
            g_app->config.stepPercent = stepPercent;
            PersistConfigNow(mainHwnd);
        }
    };
    callbacks.onCommitSmoothTransition = [mainHwnd](bool smoothTransition) {
        if (g_app != nullptr) {
            g_app->config.smoothTransition = smoothTransition;
            g_app->dimmer.SetSmoothTransition(smoothTransition);
            SyncAnimationTimer(mainHwnd);
            PersistConfigNow(mainHwnd);
        }
    };
    callbacks.onCommitAutoStart = [](bool autoStart) {
        ndglass::SetAutoStartEnabled(autoStart);
    };
    callbacks.onOpenIniFile = [mainHwnd]() {
        PersistConfigNow(mainHwnd);
        const std::wstring iniPath = ndglass::GetConfigFilePath();
        ShellExecuteW(nullptr, L"open", iniPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };

    g_app->settingsWindow.OpenOrActivate(
        g_app->hInstance,
        g_app->dimmer.GetMinGainPercent(),
        g_app->dimmer.GetMaxGainPercent(),
        g_app->config.stepPercent,
        g_app->dimmer.IsSmoothTransitionEnabled(),
        ndglass::IsAutoStartEnabled(),
        std::move(callbacks)
    );
}

// 終了・ログオフ・シャットダウン時の確実なクリーンアップ
void CleanupApp(HWND hwnd) {
    if (g_app == nullptr || g_app->cleanedUp) {
        return;
    }
    g_app->cleanedUp = true;

    if (g_app->animTimerActive) {
        KillTimer(hwnd, kAnimTimerId);
        g_app->animTimerActive = false;
    }
    KillTimer(hwnd, kSingleClickTimerId);
    g_app->pendingSingleClick = false;
    g_app->suppressNextLButtonUp = false;

    g_app->settingsWindow.CloseIfOpen();
    PersistConfigNow(hwnd);
    g_app->touchpad.Stop();
    g_app->hook.Uninstall();
    g_app->tray.Destroy();
    // 必ず 1.0 (通常表示) と元のカーソル設定へ即時復元してから MagUninitialize() を実行
    g_app->dimmer.Shutdown();
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    // Explorer.exe 再起動時にトレイアイコンを自動復元する
    if (g_app != nullptr && g_app->taskbarCreatedMsg != 0 && msg == g_app->taskbarCreatedMsg) {
        g_app->tray.Recreate();
        return 0;
    }

    switch (msg) {
        case ndglass::WM_APP_TRAY_WHEEL: {
            if (g_app == nullptr) {
                return 0;
            }
            // タッチパッド Raw Input 直後の合成 WM_MOUSEWHEEL による二重反応を防止
            if ((GetTickCount64() - g_app->lastTouchpadTick) < 120) {
                return 0;
            }
            const short delta = static_cast<short>(HIWORD(static_cast<DWORD>(lParam)));
            ApplyWheelDelta(hwnd, static_cast<int>(delta));
            return 0;
        }

        case WM_APP_TRAY_TOUCHPAD_WHEEL: {
            if (g_app == nullptr) {
                return 0;
            }
            g_app->lastTouchpadTick = GetTickCount64();
            const int delta = static_cast<int>(static_cast<INT_PTR>(lParam));
            ApplyWheelDelta(hwnd, delta);
            return 0;
        }

        case ndglass::WM_APP_TRAY_CALLBACK: {
            if (g_app == nullptr) {
                return 0;
            }
            switch (LOWORD(lParam)) {
                case WM_LBUTTONUP:
                    if (g_app->suppressNextLButtonUp) {
                        // ダブルクリック直後の 2 回目のボタン離しを無視し、誤トグルを防止
                        g_app->suppressNextLButtonUp = false;
                        break;
                    }
                    if (!g_app->settingsWindow.IsConfirming()) {
                        // UClock と同様に 220ms 保留し、ダブルクリックが来なければトグルを実行
                        g_app->pendingSingleClick = true;
                        SetTimer(hwnd, kSingleClickTimerId, kDoubleClickDelayMs, nullptr);
                    }
                    break;

                case WM_LBUTTONDBLCLK:
                    KillTimer(hwnd, kSingleClickTimerId);
                    g_app->pendingSingleClick = false;
                    g_app->suppressNextLButtonUp = true;
                    if (!g_app->settingsWindow.IsConfirming()) {
                        OpenSettingsDialog(hwnd);
                    }
                    break;

                case WM_RBUTTONUP:
                case WM_CONTEXTMENU: {
                    KillTimer(hwnd, kSingleClickTimerId);
                    g_app->pendingSingleClick = false;
                    const bool shiftHeld = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
                    g_app->tray.ShowContextMenu(
                        hwnd,
                        g_app->dimmer.GetEffectiveGainPercent(),
                        g_app->dimmer.IsEnabled(),
                        g_app->dimmer.GetLastNonFullGainPercent(),
                        ndglass::IsAutoStartEnabled(),
                        shiftHeld
                    );
                    break;
                }

                default:
                    break;
            }
            return 0;
        }

        case WM_COMMAND: {
            if (g_app == nullptr) {
                return 0;
            }
            switch (LOWORD(wParam)) {
                case ndglass::kMenuCmdSettings:
                    OpenSettingsDialog(hwnd);
                    break;

                case ndglass::kMenuCmdReset:
                    g_app->settingsWindow.CancelPendingConfirm(true);
                    g_app->dimmer.Reset(true);
                    SyncAnimationTimer(hwnd);
                    SyncTrayVisual();
                    PersistConfigNow(hwnd);
                    break;

                case ndglass::kMenuCmdToggleAutoStart: {
                    const bool next = !ndglass::IsAutoStartEnabled();
                    ndglass::SetAutoStartEnabled(next);
                    g_app->settingsWindow.SyncValues(
                        g_app->dimmer.GetMinGainPercent(),
                        g_app->dimmer.GetMaxGainPercent(),
                        g_app->config.stepPercent,
                        g_app->dimmer.IsSmoothTransitionEnabled(),
                        next
                    );
                    break;
                }

                case ndglass::kMenuCmdOpenIni: {
                    PersistConfigNow(hwnd);
                    const std::wstring iniPath = ndglass::GetConfigFilePath();
                    ShellExecuteW(nullptr, L"open", iniPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    break;
                }

                case ndglass::kMenuCmdReloadIni:
                    ReloadConfigFromDisk(hwnd);
                    break;

                case ndglass::kMenuCmdExit:
                    DestroyWindow(hwnd);
                    break;

                default:
                    break;
            }
            return 0;
        }

        case WM_APP_CMD_OPEN_SETTINGS:
            OpenSettingsDialog(hwnd);
            return 0;

        case WM_APP_CMD_RESET:
            if (g_app != nullptr) {
                g_app->settingsWindow.CancelPendingConfirm(true);
                g_app->dimmer.Reset(false);
                SyncAnimationTimer(hwnd);
                SyncTrayVisual();
                PersistConfigNow(hwnd);
            }
            return 0;

        case WM_APP_CMD_RELOAD:
            ReloadConfigFromDisk(hwnd);
            return 0;

        case WM_APP_CMD_EXIT:
            DestroyWindow(hwnd);
            return 0;

        case WM_HOTKEY: {
            if (g_app == nullptr) {
                return 0;
            }
            // フェイルセーフ: 緊急解除ホットキー (Ctrl + Alt + Shift + 0) は常に即時 (0ms) 復帰
            if (wParam == ndglass::kHotkeyEmergencyResetMain || wParam == ndglass::kHotkeyEmergencyResetNumpad) {
                g_app->settingsWindow.CancelPendingConfirm(true);
                g_app->dimmer.Reset(false);
                SyncAnimationTimer(hwnd);
                SyncTrayVisual();
                PersistConfigNow(hwnd);
            }
            return 0;
        }

        case WM_TIMER: {
            if (wParam == kSaveConfigTimerId) {
                PersistConfigNow(hwnd);
            } else if (wParam == kAnimTimerId && g_app != nullptr) {
                if (!g_app->dimmer.TickAnimation()) {
                    SyncAnimationTimer(hwnd);
                }
            } else if (wParam == kSingleClickTimerId && g_app != nullptr) {
                KillTimer(hwnd, kSingleClickTimerId);
                if (g_app->pendingSingleClick) {
                    g_app->pendingSingleClick = false;
                    if (!g_app->settingsWindow.IsConfirming()) {
                        // 左シングルクリック確定: フィルター ON/OFF 一時トグル（スムーズ遷移）
                        g_app->dimmer.ToggleEnabled();
                        SyncAnimationTimer(hwnd);
                        SyncTrayVisual();
                        ScheduleConfigSave(hwnd);
                    }
                }
            }
            return 0;
        }

        case WM_DISPLAYCHANGE: {
            if (g_app != nullptr && !g_app->settingsWindow.IsConfirming()) {
                g_app->dimmer.Reapply();
                SyncAnimationTimer(hwnd);
                SyncTrayVisual();
            }
            return 0;
        }

        case WM_POWERBROADCAST: {
            // スリープ復帰後にフィルターが解除されるのを防ぐ
            if (g_app != nullptr &&
                !g_app->settingsWindow.IsConfirming() &&
                (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND)) {
                g_app->dimmer.Reapply();
                SyncAnimationTimer(hwnd);
            }
            return TRUE;
        }

        case WM_QUERYENDSESSION: {
            // ログオフ・シャットダウン要求を妨げない
            return TRUE;
        }

        case WM_ENDSESSION: {
            // ログオフ・シャットダウン確定時に必ず 1.0 へ即時復元して終了する
            if (wParam != FALSE) {
                CleanupApp(hwnd);
            }
            return 0;
        }

        case WM_CLOSE: {
            DestroyWindow(hwnd);
            return 0;
        }

        case WM_DESTROY: {
            CleanupApp(hwnd);
            PostQuitMessage(0);
            return 0;
        }

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    // Per-Monitor DPI Aware v2 を有効化（高 DPI 環境でのトレイ座標ズレ防止）
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const CliCommand cliCmd = ParseCommandLine();

    // 二重起動防止 & 既存インスタンスへのコマンド転送
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName);
    if (mutex == nullptr) {
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existingHwnd = FindWindowW(kWindowClassName, nullptr);
        if (existingHwnd != nullptr) {
            switch (cliCmd) {
                case CliCommand::Reset:
                    PostMessageW(existingHwnd, WM_APP_CMD_RESET, 0, 0);
                    break;
                case CliCommand::Reload:
                    PostMessageW(existingHwnd, WM_APP_CMD_RELOAD, 0, 0);
                    break;
                case CliCommand::Exit:
                    PostMessageW(existingHwnd, WM_APP_CMD_EXIT, 0, 0);
                    break;
                case CliCommand::OpenSettings:
                case CliCommand::None:
                    // UClock と同様: 起動中に再実行した場合は設定ウィンドウを開く
                    PostMessageW(existingHwnd, WM_APP_CMD_OPEN_SETTINGS, 0, 0);
                    break;
            }
        }
        CloseHandle(mutex);
        return 0;
    }

    // 未起動時に --exit / --reload / --reset のみ指定された場合は常駐せず静かに終了
    if (cliCmd == CliCommand::Exit || cliCmd == CliCommand::Reload || cliCmd == CliCommand::Reset) {
        CloseHandle(mutex);
        return 0;
    }

    // GDI+ はアプリ起動時に RAII ガードで 1 回だけ初期化し、早期終了時も確実に解放する
    struct ScopedGdiplus {
        ULONG_PTR token = 0;
        bool initialized = false;
        ScopedGdiplus() {
            Gdiplus::GdiplusStartupInput input;
            initialized = (Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
        }
        ~ScopedGdiplus() {
            if (initialized) {
                Gdiplus::GdiplusShutdown(token);
            }
        }
        ScopedGdiplus(const ScopedGdiplus&) = delete;
        ScopedGdiplus& operator=(const ScopedGdiplus&) = delete;
    };
    ScopedGdiplus gdiplusGuard;

    // 非表示トップレベルウィンドウの登録
    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    wc.lpszClassName = kWindowClassName;
    if (RegisterClassExW(&wc) == 0) {
        CloseHandle(mutex);
        return 1;
    }

    AppState app;
    app.hInstance = hInstance;
    g_app = &app;
    app.taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");

    HWND hwnd = CreateWindowExW(
        0,
        kWindowClassName,
        L"NDGlass",
        WS_OVERLAPPED,
        0,
        0,
        0,
        0,
        nullptr,
        nullptr,
        hInstance,
        nullptr
    );
    if (hwnd == nullptr) {
        g_app = nullptr;
        CloseHandle(mutex);
        return 1;
    }

    // 1. Magnification API 初期化
    if (!app.dimmer.Initialize()) {
        MessageBoxW(
            nullptr,
            L"Magnification API の初期化に失敗しました。\nNDGlass を終了します。",
            L"NDGlass エラー",
            MB_OK | MB_ICONERROR
        );
        DestroyWindow(hwnd);
        g_app = nullptr;
        CloseHandle(mutex);
        return 1;
    }

    // 2. 前回設定を読み込み、安全範囲にクランプして適用
    app.config = ndglass::LoadConfig();
    app.dimmer.ApplyState(
        app.config.gainPercent,
        app.config.enabled,
        app.config.lastNonFullGainPercent,
        app.config.minGainPercent,
        app.config.maxGainPercent,
        app.config.smoothTransition
    );

    // 3. タスクトレイアイコンを登録
    if (!app.tray.Create(
            hwnd,
            app.dimmer.GetEffectiveGainPercent(),
            app.dimmer.IsEnabled(),
            app.dimmer.GetLastNonFullGainPercent()
        )) {
        CleanupApp(hwnd);
        DestroyWindow(hwnd);
        g_app = nullptr;
        CloseHandle(mutex);
        return 1;
    }

    // 4. ホイール監視フックと緊急解除ホットキーを登録
    if (!app.hook.Install(hwnd, ndglass::kTrayIconId, ndglass::WM_APP_TRAY_WHEEL)) {
        MessageBoxW(
            nullptr,
            L"マウスフックの登録に失敗しました。トレイアイコン上のホイール操作が動作しません。",
            L"NDGlass 警告",
            MB_OK | MB_ICONWARNING
        );
    }

    // 5. 高精度タッチパッド 2 本指スクロール監視を開始（UClock と同等の Raw Input 方式）
    app.touchpad.Start(
        hInstance,
        [hwnd]() -> bool {
            POINT pt{};
            if (!GetCursorPos(&pt)) {
                return false;
            }
            NOTIFYICONIDENTIFIER nii{};
            nii.cbSize = sizeof(nii);
            nii.hWnd = hwnd;
            nii.uID = ndglass::kTrayIconId;
            RECT rc{};
            return SUCCEEDED(Shell_NotifyIconGetRect(&nii, &rc)) && (PtInRect(&rc, pt) != FALSE);
        },
        [hwnd](int delta) {
            PostMessageW(hwnd, WM_APP_TRAY_TOUCHPAD_WHEEL, 0, static_cast<LPARAM>(delta));
        }
    );

    // --settings 指定で起動した場合は初回から設定ウィンドウを表示
    if (cliCmd == CliCommand::OpenSettings) {
        PostMessageW(hwnd, WM_APP_CMD_OPEN_SETTINGS, 0, 0);
    }

    // メッセージループ（設定画面アニメーション中は UClock と同じ DwmFlush VSync 同期で駆動）
    MSG msg = {};
    bool running = true;
    while (running) {
        if (app.settingsWindow.IsAnimating()) {
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    running = false;
                    break;
                }
                HWND settingsHwnd = app.settingsWindow.GetHwnd();
                if (settingsHwnd == nullptr || app.settingsWindow.IsConfirming() ||
                    !IsDialogMessageW(settingsHwnd, &msg)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            }
            if (!running) {
                break;
            }
            if (app.settingsWindow.IsAnimating()) {
                // モニタの垂直同期 (VSync) に合わせて 1 フレームずつ両アニメを同期進行する
                if (FAILED(DwmFlush())) {
                    Sleep(8);
                }
                if (app.settingsWindow.IsAnimating()) {
                    app.settingsWindow.StepAllAnimations();
                }
            }
        } else {
            const BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
            if (gm <= 0) {
                break;
            }
            HWND settingsHwnd = app.settingsWindow.GetHwnd();
            if (settingsHwnd == nullptr || app.settingsWindow.IsConfirming() ||
                !IsDialogMessageW(settingsHwnd, &msg)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
    }

    // 二重保証クリーンアップ
    CleanupApp(hwnd);
    g_app = nullptr;
    CloseHandle(mutex);
    return static_cast<int>(msg.wParam);
}
