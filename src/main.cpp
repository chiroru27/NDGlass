// NDGlass: Windows 11 HDR 環境向け 無彩色可変 ND フィルター常駐アプリ

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <dwmapi.h>
#include <objidl.h>
#include <roapi.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <string>

#include "auto_nd.h"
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
constexpr UINT_PTR kAutoNdTimerId = 4;
constexpr UINT kAutoNdTimerIntervalMs = 400;
constexpr UINT_PTR kFullscreenBypassTimerId = 5;
constexpr UINT kFullscreenBypassIntervalMs = 500;
constexpr UINT_PTR kAppRuleTimerId = 6;
constexpr UINT kAppRuleIntervalMs = 500;
constexpr UINT_PTR kIdleDimTimerId = 7;
constexpr UINT kIdleDimWaitIntervalMs = 1000;
constexpr UINT kIdleDimWakeIntervalMs = 200;
constexpr DWORD kIdleDimAudioCheckIntervalMs = 1000;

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
    ndglass::AutoNdController autoNd;
    ndglass::TrayIcon tray;
    ndglass::InputHook hook;
    ndglass::TouchpadWatcher touchpad;
    ndglass::SettingsWindow settingsWindow;
    ndglass::AppConfig config;
    UINT taskbarCreatedMsg = 0;
    int wheelDeltaAccum = 0;
    ULONGLONG lastTouchpadTick = 0;
    bool animTimerActive = false;
    bool autoNdTimerActive = false;
    bool fullscreenTimerActive = false;
    bool appRuleTimerActive = false;
    bool idleDimTimerActive = false;
    UINT idleDimTimerIntervalMs = 0;
    ndglass::IdleDimAudioHoldState idleDimAudioHold;
    ULONGLONG lastIdleAudioCheckTick = 0;
    bool lastIdleAudioPlaying = false;
    std::wstring activeAppRuleName;
    HWND activeAppRuleHwnd = nullptr;
    HWND suppressedAppRuleHwnd = nullptr;
    ndglass::RunningAppEntry lastContextMenuApp;
    ndglass::RunningAppEntry lastNotifiedAppRule;
    HICON balloonAppIcon = nullptr;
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

// オート ND が有効なときだけ 400ms タイマーを稼働し、OFF 時は完全停止する
void SyncAutoNdTimer(HWND hwnd) {
    if (g_app == nullptr) {
        return;
    }
    if (g_app->config.autoNd.enabled) {
        if (!g_app->autoNdTimerActive) {
            SetTimer(hwnd, kAutoNdTimerId, kAutoNdTimerIntervalMs, nullptr);
            g_app->autoNdTimerActive = true;
        }
    } else if (g_app->autoNdTimerActive) {
        KillTimer(hwnd, kAutoNdTimerId);
        g_app->autoNdTimerActive = false;
    }
}

// フルスクリーン自動 100% 一時解除が有効なときだけ 500ms 監視タイマーを稼働する
void SyncFullscreenBypassTimer(HWND hwnd) {
    if (g_app == nullptr) {
        return;
    }
    if (g_app->config.fullscreenBypass) {
        if (!g_app->fullscreenTimerActive) {
            SetTimer(hwnd, kFullscreenBypassTimerId, kFullscreenBypassIntervalMs, nullptr);
            g_app->fullscreenTimerActive = true;
        }
    } else {
        if (g_app->fullscreenTimerActive) {
            KillTimer(hwnd, kFullscreenBypassTimerId);
            g_app->fullscreenTimerActive = false;
        }
        g_app->autoNd.ResetFullscreenMediaLatch();
        if (g_app->dimmer.IsTemporaryBypassed()) {
            g_app->dimmer.SetTemporaryBypass(false, 300.0);
            SyncAnimationTimer(hwnd);
        }
    }
}

void SyncTrayVisual();

// アプリ別ルールが 1 件以上有効なときだけ 500ms 監視タイマーを稼働する
void SyncAppRuleTimer(HWND hwnd) {
    if (g_app == nullptr) {
        return;
    }
    bool hasEnabledRule = false;
    if (g_app->config.appRulesEnabled) {
        for (const auto& r : g_app->config.appRules) {
            if (r.enabled && !r.processName.empty()) {
                hasEnabledRule = true;
                break;
            }
        }
    }

    if (hasEnabledRule) {
        if (!g_app->appRuleTimerActive) {
            SetTimer(hwnd, kAppRuleTimerId, kAppRuleIntervalMs, nullptr);
            g_app->appRuleTimerActive = true;
        }
    } else {
        if (g_app->appRuleTimerActive) {
            KillTimer(hwnd, kAppRuleTimerId);
            g_app->appRuleTimerActive = false;
        }
        g_app->activeAppRuleName.clear();
        g_app->activeAppRuleHwnd = nullptr;
        g_app->suppressedAppRuleHwnd = nullptr;
        if (g_app->dimmer.IsAppRuleOverridden()) {
            g_app->dimmer.ClearAppRuleOverride(320.0);
            SyncAnimationTimer(hwnd);
            SyncTrayVisual();
        }
    }
}

// 省エネ（無操作時の自動ディミング）が有効なときだけ軽量監視タイマーを稼働する（OFF 時は完全停止）
void SyncIdleDimTimer(HWND hwnd) {
    if (g_app == nullptr) {
        return;
    }
    if (g_app->config.idleDim.enabled) {
        const UINT desiredMs = g_app->dimmer.IsIdleDimmed() ? kIdleDimWakeIntervalMs : kIdleDimWaitIntervalMs;
        if (!g_app->idleDimTimerActive || g_app->idleDimTimerIntervalMs != desiredMs) {
            SetTimer(hwnd, kIdleDimTimerId, desiredMs, nullptr);
            g_app->idleDimTimerActive = true;
            g_app->idleDimTimerIntervalMs = desiredMs;
        }
    } else {
        if (g_app->idleDimTimerActive) {
            KillTimer(hwnd, kIdleDimTimerId);
            g_app->idleDimTimerActive = false;
            g_app->idleDimTimerIntervalMs = 0;
        }
        g_app->idleDimAudioHold.Reset();
        g_app->lastIdleAudioCheckTick = 0;
        g_app->lastIdleAudioPlaying = false;
        if (g_app->dimmer.IsIdleDimmed()) {
            g_app->dimmer.ClearIdleDim(220.0);
            SyncAnimationTimer(hwnd);
            SyncTrayVisual();
        }
    }
}

// 無操作時間を軽量検知し、条件を満たせば省エネ減光を発動・操作再開時は速やかに復帰する
void EvaluateIdleDimTick(HWND hwnd) {
    if (g_app == nullptr || g_app->settingsWindow.IsConfirming()) {
        return;
    }
    if (!g_app->config.idleDim.enabled) {
        SyncIdleDimTimer(hwnd);
        return;
    }

    LASTINPUTINFO lii{};
    lii.cbSize = sizeof(lii);
    if (GetLastInputInfo(&lii) == FALSE) {
        return;
    }
    const LONG signedIdleDiff = static_cast<LONG>(GetTickCount() - lii.dwTime);
    const DWORD idleMs = (signedIdleDiff > 0) ? static_cast<DWORD>(signedIdleDiff) : 0UL;
    const DWORD thresholdMs = static_cast<DWORD>(g_app->config.idleDim.timeoutMinutes) * 60000UL;

    // フィルター一時 OFF・フルスクリーン表示中・アプリ別ルール適用中は発動しない
    const bool blocked =
        !g_app->dimmer.IsEnabled() ||
        g_app->dimmer.IsTemporaryBypassed() ||
        g_app->dimmer.IsAppRuleOverridden() ||
        ndglass::IsForegroundWindowFullscreen();

    // 音声スキップ有効時は、設定時間ちょうどで反応できるよう 15 秒前から連続無音ホールドを計測する
    const DWORD precheckWindowMs = g_app->config.idleDim.skipWhenAudioPlaying
        ? (std::min)(thresholdMs, ndglass::kIdleDimAudioSilenceHoldMs)
        : 0UL;
    const DWORD precheckStartMs = (thresholdMs > precheckWindowMs) ? (thresholdMs - precheckWindowMs) : 0UL;

    if (blocked || idleMs < precheckStartMs) {
        g_app->idleDimAudioHold.Reset();
        g_app->lastIdleAudioCheckTick = 0;
        g_app->lastIdleAudioPlaying = false;
        if (g_app->dimmer.IsIdleDimmed()) {
            g_app->dimmer.ClearIdleDim(220.0);
            SyncIdleDimTimer(hwnd);
            SyncAnimationTimer(hwnd);
            SyncTrayVisual();
        }
        return;
    }

    // 音声再生中は暗くしない（CM 切れ目や会話の合間の瞬間無音で誤発動しないよう 15 秒連続無音を要求）
    // ・明暗アニメーション中は WASAPI 問い合わせと省エネ発動を見送って描画の滑らかさを最優先する
    //   （マウス・キーボード操作からの復帰検知は上のブロックで完了済みのため即応性は落ちない）
    if (g_app->dimmer.IsAnimating()) {
        return;
    }

    // ・省エネ中の 200ms 復帰監視でも音声チェック自体は 1,000ms 間隔へ間引く
    const ULONGLONG nowTick = GetTickCount64();
    bool audioPlaying = false;
    if (g_app->config.idleDim.skipWhenAudioPlaying) {
        const bool needAudioPoll =
            (g_app->lastIdleAudioCheckTick == 0 ||
             (nowTick - g_app->lastIdleAudioCheckTick) >= kIdleDimAudioCheckIntervalMs);
        if (needAudioPoll) {
            g_app->lastIdleAudioPlaying = ndglass::IsSystemPlayingAudio();
            g_app->lastIdleAudioCheckTick = nowTick;
        }
        audioPlaying = g_app->lastIdleAudioPlaying;
    } else {
        g_app->lastIdleAudioCheckTick = 0;
        g_app->lastIdleAudioPlaying = false;
    }

    const bool audioGateReady = ndglass::EvaluateIdleDimAudioGate(
        g_app->config.idleDim.skipWhenAudioPlaying,
        g_app->dimmer.IsIdleDimmed(),
        audioPlaying,
        nowTick,
        ndglass::kIdleDimAudioSilenceHoldMs,
        g_app->idleDimAudioHold
    );

    if (idleMs < thresholdMs || !audioGateReady) {
        if (g_app->dimmer.IsIdleDimmed()) {
            g_app->dimmer.ClearIdleDim(220.0);
            SyncIdleDimTimer(hwnd);
            SyncAnimationTimer(hwnd);
            SyncTrayVisual();
        }
        return;
    }

    // 省エネ減光は未操作時専用のため全般下限とは独立させ、絶対下限 1% のみでガードする
    const int desiredTarget = std::clamp(
        g_app->config.idleDim.targetPercent,
        ndglass::kHardMinGainPercent,
        ndglass::kHardMaxGainPercent
    );
    if (!g_app->dimmer.IsIdleDimmed() || g_app->dimmer.GetIdleDimPercent() != desiredTarget) {
        g_app->dimmer.SetIdleDim(desiredTarget, 600.0);
        SyncIdleDimTimer(hwnd);
        SyncAnimationTimer(hwnd);
        SyncTrayVisual();
    }
}

// 指定ウィンドウに対してアプリ別ルールを評価・適用する
void EvaluateAppRulesForWindow(HWND hwnd, HWND targetHwnd) {
    if (g_app == nullptr || g_app->settingsWindow.IsConfirming()) {
        return;
    }
    if (!g_app->dimmer.IsEnabled() || g_app->dimmer.IsTemporaryBypassed()) {
        return;
    }

    ndglass::ForegroundAppInfo info;
    const bool hasFg = ndglass::QueryAppInfoForWindow(targetHwnd, info);

    const ndglass::AppRule* matchedRule = hasFg
        ? ndglass::FindMatchingAppRule(
              g_app->config.appRules,
              g_app->config.appRulesEnabled,
              info.processNameLower,
              info.appIdLower,
              info.isMaximizedOrFullscreen)
        : nullptr;

    // 手動操作で一時抑制されたウィンドウから離れた、または条件を外れたら抑制を解除
    if (g_app->suppressedAppRuleHwnd != nullptr) {
        if (!hasFg || info.hwnd != g_app->suppressedAppRuleHwnd || matchedRule == nullptr) {
            g_app->suppressedAppRuleHwnd = nullptr;
        } else {
            return;
        }
    }

    if (matchedRule != nullptr) {
        const int targetPct = (matchedRule->action == ndglass::AppRuleAction::Bypass100)
            ? ndglass::kHardMaxGainPercent
            : matchedRule->brightnessPercent;
        const std::wstring displayRuleName = matchedRule->displayName.empty()
            ? matchedRule->processName
            : matchedRule->displayName;
        const bool nameChanged = (g_app->activeAppRuleName != displayRuleName);
        g_app->activeAppRuleName = displayRuleName;
        g_app->activeAppRuleHwnd = info.hwnd;

        const int clampedTarget = (std::max)(g_app->dimmer.GetMinGainPercent(), (std::min)(targetPct, ndglass::kHardMaxGainPercent));
        if (!g_app->dimmer.IsAppRuleOverridden() || g_app->dimmer.GetAppRuleOverridePercent() != clampedTarget) {
            g_app->dimmer.SetAppRuleOverride(clampedTarget, 320.0);
            SyncAnimationTimer(hwnd);
            SyncTrayVisual();
        } else if (nameChanged) {
            SyncTrayVisual();
        }
    } else if (!g_app->activeAppRuleName.empty() || g_app->dimmer.IsAppRuleOverridden()) {
        g_app->activeAppRuleName.clear();
        g_app->activeAppRuleHwnd = nullptr;
        g_app->dimmer.ClearAppRuleOverride(320.0);
        SyncAnimationTimer(hwnd);
        SyncTrayVisual();
    }
}

// 最前面ウィンドウに対してアプリ別ルールを評価・適用する
void EvaluateAppRulesTick(HWND hwnd) {
    if (g_app == nullptr || g_app->settingsWindow.IsConfirming()) {
        return;
    }
    // NDGlass 自身（設定画面・トレイメニュー）および Alt+Tab / タスクビュー等の一時シェル UI 表示中は
    // 直前の適用状態・手動抑制状態を維持してチラつきや意図しない解除を防ぐ
    HWND rawFg = GetForegroundWindow();
    if (rawFg != nullptr) {
        DWORD fgPid = 0;
        GetWindowThreadProcessId(rawFg, &fgPid);
        if (fgPid == GetCurrentProcessId() || ndglass::IsTransientShellOverlayWindow(rawFg)) {
            return;
        }
    }
    EvaluateAppRulesForWindow(hwnd, rawFg);
}

void SuppressActiveAppRuleIfNeeded() {
    if (g_app == nullptr) {
        return;
    }
    if (g_app->dimmer.IsAppRuleOverridden() || !g_app->activeAppRuleName.empty()) {
        g_app->suppressedAppRuleHwnd = g_app->activeAppRuleHwnd;
        g_app->activeAppRuleName.clear();
        g_app->activeAppRuleHwnd = nullptr;
    }
}

// 現在の状態を AppConfig へ反映し、INI へ即時保存する
void PersistConfigNow(HWND hwnd, bool forceWrite = false) {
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
    g_app->config.autoNd = g_app->autoNd.GetSettings();
    ndglass::SaveConfig(g_app->config, forceWrite);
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
    const float displayOverride = g_app->dimmer.IsAnimating()
        ? g_app->dimmer.GetCurrentAppliedGainPercent()
        : -1.0f;
    g_app->tray.UpdateVisual(
        g_app->dimmer.GetEffectiveGainPercent(),
        g_app->dimmer.IsEnabled(),
        g_app->dimmer.GetLastNonFullGainPercent(),
        g_app->autoNd.IsActivelyRunning(),
        g_app->dimmer.IsTemporaryBypassed(),
        displayOverride,
        g_app->activeAppRuleName,
        g_app->dimmer.IsIdleDimmed()
    );
}

// マウスホイール・タッチパッド共通のスクロール増減処理（Shift 押下時は 1% 刻み微調整）
void ApplyWheelDelta(HWND hwnd, int delta, bool fineStep) {
    if (g_app == nullptr || g_app->settingsWindow.IsConfirming()) {
        return;
    }

    g_app->wheelDeltaAccum += delta;
    const int steps = g_app->wheelDeltaAccum / WHEEL_DELTA;
    if (steps != 0) {
        g_app->wheelDeltaAccum -= steps * WHEEL_DELTA;
        if (g_app->dimmer.IsTemporaryBypassed()) {
            g_app->autoNd.SuppressFullscreenBypassForCurrentWindow();
        }
        SuppressActiveAppRuleIfNeeded();
        const int prevGain = g_app->dimmer.GetWheelBaseGainPercent();
        const int stepPercent = fineStep ? 1 : g_app->config.stepPercent;
        g_app->dimmer.AdjustBySteps(steps, stepPercent);
        const int newGain = g_app->dimmer.GetEffectiveGainPercent();
        g_app->autoNd.NotifyManualAdjustment(prevGain, newGain);
        SyncIdleDimTimer(hwnd);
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
        g_app->config.smoothTransition,
        true
    );
    g_app->autoNd.ResetRuntimeLocks();
    g_app->autoNd.ApplySettings(g_app->config.autoNd);
    g_app->tray.SetStyle(g_app->config.trayIconStyle);
    g_app->activeAppRuleName.clear();
    g_app->activeAppRuleHwnd = nullptr;
    g_app->suppressedAppRuleHwnd = nullptr;
    SyncAutoNdTimer(hwnd);
    SyncFullscreenBypassTimer(hwnd);
    SyncAppRuleTimer(hwnd);
    SyncIdleDimTimer(hwnd);
    EvaluateAppRulesTick(hwnd);
    SyncAnimationTimer(hwnd);
    g_app->settingsWindow.SyncValues(
        g_app->dimmer.GetMinGainPercent(),
        g_app->dimmer.GetMaxGainPercent(),
        g_app->config.stepPercent,
        g_app->config.smoothTransition,
        g_app->config.fullscreenBypass,
        ndglass::IsAutoStartEnabled(),
        g_app->config.trayIconStyle,
        g_app->config.appRulesEnabled,
        g_app->config.showAppRuleInContextMenu,
        g_app->config.appRules,
        g_app->autoNd.GetSettings(),
        g_app->config.idleDim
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
            if (g_app->activeAppRuleHwnd != nullptr) {
                EvaluateAppRulesForWindow(mainHwnd, g_app->activeAppRuleHwnd);
            }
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
            SyncTrayVisual();
            PersistConfigNow(mainHwnd);
        }
    };
    callbacks.onCommitFullscreenBypass = [mainHwnd](bool fullscreenBypass) {
        if (g_app != nullptr) {
            g_app->config.fullscreenBypass = fullscreenBypass;
            SyncFullscreenBypassTimer(mainHwnd);
            SyncTrayVisual();
            PersistConfigNow(mainHwnd);
        }
    };
    callbacks.onCommitAutoStart = [](bool autoStart) {
        ndglass::SetAutoStartEnabled(autoStart);
    };
    callbacks.onCommitTrayIconStyle = [mainHwnd](ndglass::TrayIconStyle style) {
        if (g_app != nullptr) {
            g_app->config.trayIconStyle = style;
            g_app->tray.SetStyle(style);
            PersistConfigNow(mainHwnd);
        }
    };
    callbacks.onCommitAppRules = [mainHwnd](bool enabled, const std::vector<ndglass::AppRule>& rules) {
        if (g_app != nullptr) {
            g_app->config.appRulesEnabled = enabled;
            g_app->config.appRules = rules;
            g_app->suppressedAppRuleHwnd = nullptr;
            SyncAppRuleTimer(mainHwnd);
            // 設定画面が最前面にある場合も、適用中だったウィンドウを対象に即時再評価・解除する
            if (g_app->activeAppRuleHwnd != nullptr || g_app->dimmer.IsAppRuleOverridden()) {
                EvaluateAppRulesForWindow(mainHwnd, g_app->activeAppRuleHwnd);
            } else {
                EvaluateAppRulesTick(mainHwnd);
            }
            PersistConfigNow(mainHwnd);
        }
    };
    callbacks.onCommitShowAppRuleInMenu = [mainHwnd](bool showInContextMenu) {
        if (g_app != nullptr) {
            g_app->config.showAppRuleInContextMenu = showInContextMenu;
            PersistConfigNow(mainHwnd);
        }
    };
    callbacks.onCommitAutoNd = [mainHwnd](const ndglass::AutoNdSettings& autoNdSettings) {
        if (g_app != nullptr) {
            g_app->config.autoNd = autoNdSettings;
            g_app->autoNd.ApplySettings(autoNdSettings);
            SyncAutoNdTimer(mainHwnd);
            SyncTrayVisual();
            PersistConfigNow(mainHwnd);
        }
    };
    callbacks.onCommitIdleDim = [mainHwnd](const ndglass::IdleDimSettings& idleDimSettings) {
        if (g_app != nullptr) {
            g_app->config.idleDim = idleDimSettings;
            SyncIdleDimTimer(mainHwnd);
            EvaluateIdleDimTick(mainHwnd);
            ScheduleConfigSave(mainHwnd);
        }
    };
    callbacks.onLearnAutoNdNow = [mainHwnd](ndglass::AutoNdSettings& outUpdated) -> bool {
        if (g_app == nullptr) {
            return false;
        }
        int newTarget = 0;
        int newCount = 0;
        if (!g_app->autoNd.LearnCurrentScreenNow(g_app->dimmer.GetEffectiveGainPercent(), newTarget, newCount)) {
            return false;
        }
        outUpdated = g_app->autoNd.GetSettings();
        g_app->config.autoNd = outUpdated;
        PersistConfigNow(mainHwnd);
        return true;
    };
    callbacks.onResetAutoNdLearning = [mainHwnd](ndglass::AutoNdSettings& outUpdated) {
        if (g_app != nullptr) {
            g_app->autoNd.ResetLearning();
            outUpdated = g_app->autoNd.GetSettings();
            g_app->config.autoNd = outUpdated;
            PersistConfigNow(mainHwnd);
        }
    };
    callbacks.onQueryAutoNdLive = [](double& outEffectiveApl, ndglass::AutoNdLiveState& outState) -> bool {
        if (g_app == nullptr) {
            outState = ndglass::AutoNdLiveState::Disabled;
            return false;
        }
        if (!g_app->config.autoNd.enabled) {
            outState = ndglass::AutoNdLiveState::Disabled;
        } else if (!g_app->autoNd.IsWithinScheduleNow()) {
            outState = ndglass::AutoNdLiveState::OutsideSchedule;
        } else if (!g_app->dimmer.IsEnabled()) {
            outState = ndglass::AutoNdLiveState::PausedByDimmerOff;
        } else if (g_app->autoNd.IsEmergencyPaused()) {
            outState = ndglass::AutoNdLiveState::PausedByReset;
        } else if (g_app->dimmer.IsTemporaryBypassed()) {
            outState = ndglass::AutoNdLiveState::PausedByFullscreen;
        } else if (g_app->dimmer.IsAppRuleOverridden()) {
            outState = ndglass::AutoNdLiveState::PausedByAppRule;
        } else if (g_app->dimmer.IsIdleDimmed()) {
            outState = ndglass::AutoNdLiveState::PausedByIdleDim;
        } else {
            outState = ndglass::AutoNdLiveState::Running;
        }

        double rawP80 = 0.0;
        bool hasSample = false;
        if (outState == ndglass::AutoNdLiveState::Running && g_app->autoNd.HasValidSample()) {
            rawP80 = g_app->autoNd.GetLastRawP80();
            hasSample = true;
        } else {
            hasSample = g_app->autoNd.SampleOnceForPreview(rawP80);
        }
        if (hasSample) {
            const int liveGain = static_cast<int>(std::lround(g_app->dimmer.GetCurrentAppliedGainPercent()));
            outEffectiveApl = ndglass::ComputeEffectiveAutoNdApl(rawP80, liveGain);
        }
        return hasSample;
    };
    callbacks.onEndAutoNdPreview = []() {
        if (g_app != nullptr) {
            g_app->autoNd.EndPreview();
        }
    };
    callbacks.onOpenIniFile = [mainHwnd]() {
        PersistConfigNow(mainHwnd, true);
        const std::wstring iniPath = ndglass::GetConfigFilePath();
        ShellExecuteW(nullptr, L"open", iniPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };

    g_app->settingsWindow.OpenOrActivate(
        g_app->hInstance,
        g_app->dimmer.GetMinGainPercent(),
        g_app->dimmer.GetMaxGainPercent(),
        g_app->config.stepPercent,
        g_app->dimmer.IsSmoothTransitionEnabled(),
        g_app->config.fullscreenBypass,
        ndglass::IsAutoStartEnabled(),
        g_app->config.trayIconStyle,
        g_app->config.appRulesEnabled,
        g_app->config.showAppRuleInContextMenu,
        g_app->config.appRules,
        g_app->autoNd.GetSettings(),
        g_app->config.idleDim,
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
    if (g_app->autoNdTimerActive) {
        KillTimer(hwnd, kAutoNdTimerId);
        g_app->autoNdTimerActive = false;
    }
    if (g_app->fullscreenTimerActive) {
        KillTimer(hwnd, kFullscreenBypassTimerId);
        g_app->fullscreenTimerActive = false;
    }
    if (g_app->appRuleTimerActive) {
        KillTimer(hwnd, kAppRuleTimerId);
        g_app->appRuleTimerActive = false;
    }
    if (g_app->idleDimTimerActive) {
        KillTimer(hwnd, kIdleDimTimerId);
        g_app->idleDimTimerActive = false;
        g_app->idleDimTimerIntervalMs = 0;
    }
    KillTimer(hwnd, kSingleClickTimerId);
    g_app->pendingSingleClick = false;
    g_app->suppressNextLButtonUp = false;

    g_app->settingsWindow.CloseIfOpen();
    PersistConfigNow(hwnd);
    g_app->autoNd.Shutdown();
    ndglass::ShutdownSystemAudioCache();
    g_app->touchpad.Stop();
    g_app->hook.Uninstall();
    g_app->tray.Destroy();
    if (g_app->balloonAppIcon != nullptr) {
        DestroyIcon(g_app->balloonAppIcon);
        g_app->balloonAppIcon = nullptr;
    }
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
            const bool fineStep = (wParam != 0);
            ApplyWheelDelta(hwnd, static_cast<int>(delta), fineStep);
            return 0;
        }

        case WM_APP_TRAY_TOUCHPAD_WHEEL: {
            if (g_app == nullptr) {
                return 0;
            }
            g_app->lastTouchpadTick = GetTickCount64();
            const int delta = static_cast<int>(static_cast<INT_PTR>(lParam));
            const bool fineStep = (wParam != 0);
            ApplyWheelDelta(hwnd, delta, fineStep);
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

                    ndglass::TrayQuickAppRuleInfo quickInfo{};
                    HICON menuAppIcon = nullptr;
                    g_app->lastContextMenuApp = ndglass::RunningAppEntry{};
                    if (g_app->config.showAppRuleInContextMenu &&
                        ndglass::QueryTopUserAppEntry(g_app->lastContextMenuApp) &&
                        !g_app->lastContextMenuApp.processNameLower.empty()) {
                        quickInfo.available = true;
                        quickInfo.previewHwnd = g_app->lastContextMenuApp.sampleHwnd;
                        quickInfo.displayName = !g_app->lastContextMenuApp.suggestedDisplay.empty()
                            ? g_app->lastContextMenuApp.suggestedDisplay
                            : g_app->lastContextMenuApp.processNameLower;
                        for (const auto& rule : g_app->config.appRules) {
                            if (rule.processName == g_app->lastContextMenuApp.processNameLower &&
                                rule.appId == g_app->lastContextMenuApp.appIdLower) {
                                quickInfo.alreadyRegistered = true;
                                quickInfo.ruleEnabled = rule.enabled;
                                if (!rule.displayName.empty()) {
                                    quickInfo.displayName = rule.displayName;
                                }
                                break;
                            }
                        }

                        // 最前面アプリの本物のスモールアイコンを取得（ウィンドウ優先 → 実行ファイルフォールバック）
                        if (g_app->lastContextMenuApp.sampleHwnd != nullptr) {
                            menuAppIcon = ndglass::ExtractWindowSmallIconCopy(g_app->lastContextMenuApp.sampleHwnd);
                        }
                        if (menuAppIcon == nullptr && !g_app->lastContextMenuApp.exePath.empty()) {
                            SHFILEINFOW sfi{};
                            if (SHGetFileInfoW(g_app->lastContextMenuApp.exePath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_SMALLICON) != 0) {
                                menuAppIcon = sfi.hIcon;
                            }
                        }
                        quickInfo.appIcon = menuAppIcon;
                    }

                    g_app->tray.ShowContextMenu(
                        hwnd,
                        g_app->dimmer.GetEffectiveGainPercent(),
                        g_app->dimmer.IsEnabled(),
                        g_app->dimmer.GetLastNonFullGainPercent(),
                        g_app->dimmer.IsTemporaryBypassed(),
                        g_app->config.autoNd.enabled,
                        g_app->autoNd.IsActivelyRunning(),
                        ndglass::IsAutoStartEnabled(),
                        shiftHeld,
                        g_app->activeAppRuleName,
                        quickInfo,
                        g_app->dimmer.IsIdleDimmed()
                    );
                    if (menuAppIcon != nullptr) {
                        DestroyIcon(menuAppIcon);
                    }
                    break;
                }

                case NIN_BALLOONUSERCLICK: {
                    if (!g_app->settingsWindow.IsConfirming() &&
                        !g_app->lastNotifiedAppRule.processNameLower.empty()) {
                        OpenSettingsDialog(hwnd);
                        g_app->settingsWindow.OpenAppRuleTarget(g_app->lastNotifiedAppRule);
                    }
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

                case ndglass::kMenuCmdQuickAddAppRule: {
                    const ndglass::RunningAppEntry target = g_app->lastContextMenuApp;
                    if (target.processNameLower.empty()) {
                        break;
                    }
                    bool exists = false;
                    for (const auto& r : g_app->config.appRules) {
                        if (r.processName == target.processNameLower && r.appId == target.appIdLower) {
                            exists = true;
                            break;
                        }
                    }
                    if (exists || g_app->config.appRules.size() >= ndglass::kMaxAppRules) {
                        OpenSettingsDialog(hwnd);
                        g_app->settingsWindow.OpenAppRuleTarget(target);
                        break;
                    }

                    ndglass::AppRule newRule;
                    newRule.processName = target.processNameLower;
                    newRule.appId = target.appIdLower;
                    newRule.displayName = target.suggestedDisplay;
                    newRule.exePath = target.exePath;
                    newRule.trigger = ndglass::AppRuleTrigger::ForegroundMaximized;
                    newRule.action = ndglass::AppRuleAction::Bypass100;
                    newRule.brightnessPercent = ndglass::kHardMaxGainPercent;
                    newRule.enabled = true;

                    g_app->config.appRulesEnabled = true;
                    g_app->config.appRules.push_back(newRule);
                    g_app->suppressedAppRuleHwnd = nullptr;
                    SyncAppRuleTimer(hwnd);
                    EvaluateAppRulesForWindow(hwnd, target.sampleHwnd);
                    PersistConfigNow(hwnd);

                    if (g_app->settingsWindow.IsOpen()) {
                        g_app->settingsWindow.SyncValues(
                            g_app->dimmer.GetMinGainPercent(),
                            g_app->dimmer.GetMaxGainPercent(),
                            g_app->config.stepPercent,
                            g_app->dimmer.IsSmoothTransitionEnabled(),
                            g_app->config.fullscreenBypass,
                            ndglass::IsAutoStartEnabled(),
                            g_app->config.trayIconStyle,
                            g_app->config.appRulesEnabled,
                            g_app->config.showAppRuleInContextMenu,
                            g_app->config.appRules,
                            g_app->autoNd.GetSettings(),
                            g_app->config.idleDim
                        );
                    }

                    g_app->lastNotifiedAppRule = target;
                    const std::wstring appLabel = !newRule.displayName.empty()
                        ? newRule.displayName
                        : newRule.processName;
                    if (g_app->balloonAppIcon == nullptr) {
                        g_app->balloonAppIcon = static_cast<HICON>(LoadImageW(
                            g_app->hInstance,
                            MAKEINTRESOURCEW(IDI_APP_ICON),
                            IMAGE_ICON,
                            GetSystemMetrics(SM_CXICON),
                            GetSystemMetrics(SM_CYICON),
                            LR_DEFAULTCOLOR
                        ));
                    }
                    g_app->tray.ShowBalloonNotification(
                        L"NDGlass",
                        L"一時解除対象として " + appLabel + L" が追加されました。",
                        g_app->balloonAppIcon
                    );
                    break;
                }

                case ndglass::kMenuCmdToggleTopAppRule: {
                    const ndglass::RunningAppEntry target = g_app->lastContextMenuApp;
                    if (target.processNameLower.empty()) {
                        break;
                    }
                    bool changed = false;
                    for (auto& r : g_app->config.appRules) {
                        if (r.processName == target.processNameLower && r.appId == target.appIdLower) {
                            r.enabled = !r.enabled;
                            changed = true;
                            break;
                        }
                    }
                    if (changed) {
                        g_app->suppressedAppRuleHwnd = nullptr;
                        SyncAppRuleTimer(hwnd);
                        EvaluateAppRulesForWindow(hwnd, target.sampleHwnd);
                        PersistConfigNow(hwnd);
                        if (g_app->settingsWindow.IsOpen()) {
                            g_app->settingsWindow.SyncValues(
                                g_app->dimmer.GetMinGainPercent(),
                                g_app->dimmer.GetMaxGainPercent(),
                                g_app->config.stepPercent,
                                g_app->dimmer.IsSmoothTransitionEnabled(),
                                g_app->config.fullscreenBypass,
                                ndglass::IsAutoStartEnabled(),
                                g_app->config.trayIconStyle,
                                g_app->config.appRulesEnabled,
                                g_app->config.showAppRuleInContextMenu,
                                g_app->config.appRules,
                                g_app->autoNd.GetSettings(),
                                g_app->config.idleDim
                            );
                        }
                    }
                    break;
                }

                case ndglass::kMenuCmdOpenAppRuleDetails: {
                    if (!g_app->settingsWindow.IsConfirming()) {
                        OpenSettingsDialog(hwnd);
                        if (!g_app->lastContextMenuApp.processNameLower.empty()) {
                            g_app->settingsWindow.OpenAppRuleTarget(g_app->lastContextMenuApp);
                        }
                    }
                    break;
                }

                case ndglass::kMenuCmdReset:
                    g_app->settingsWindow.CancelPendingConfirm(true);
                    SuppressActiveAppRuleIfNeeded();
                    g_app->dimmer.Reset(true);
                    g_app->autoNd.NotifyEmergencyReset();
                    SyncAnimationTimer(hwnd);
                    SyncTrayVisual();
                    PersistConfigNow(hwnd);
                    break;

                case ndglass::kMenuCmdToggleAutoNd: {
                    g_app->config.autoNd.enabled = !g_app->config.autoNd.enabled;
                    g_app->autoNd.ApplySettings(g_app->config.autoNd);
                    SyncAutoNdTimer(hwnd);
                    SyncTrayVisual();
                    PersistConfigNow(hwnd);
                    g_app->settingsWindow.SyncValues(
                        g_app->dimmer.GetMinGainPercent(),
                        g_app->dimmer.GetMaxGainPercent(),
                        g_app->config.stepPercent,
                        g_app->dimmer.IsSmoothTransitionEnabled(),
                        g_app->config.fullscreenBypass,
                        ndglass::IsAutoStartEnabled(),
                        g_app->config.trayIconStyle,
                        g_app->config.appRulesEnabled,
                        g_app->config.showAppRuleInContextMenu,
                        g_app->config.appRules,
                        g_app->autoNd.GetSettings(),
                        g_app->config.idleDim
                    );
                    break;
                }

                case ndglass::kMenuCmdToggleAutoStart: {
                    const bool next = !ndglass::IsAutoStartEnabled();
                    ndglass::SetAutoStartEnabled(next);
                    g_app->settingsWindow.SyncValues(
                        g_app->dimmer.GetMinGainPercent(),
                        g_app->dimmer.GetMaxGainPercent(),
                        g_app->config.stepPercent,
                        g_app->dimmer.IsSmoothTransitionEnabled(),
                        g_app->config.fullscreenBypass,
                        next,
                        g_app->config.trayIconStyle,
                        g_app->config.appRulesEnabled,
                        g_app->config.showAppRuleInContextMenu,
                        g_app->config.appRules,
                        g_app->autoNd.GetSettings(),
                        g_app->config.idleDim
                    );
                    break;
                }

                case ndglass::kMenuCmdOpenIni: {
                    PersistConfigNow(hwnd, true);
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
                SuppressActiveAppRuleIfNeeded();
                g_app->dimmer.Reset(false);
                g_app->autoNd.NotifyEmergencyReset();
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
                SuppressActiveAppRuleIfNeeded();
                g_app->dimmer.Reset(false);
                g_app->autoNd.NotifyEmergencyReset();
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
                if (g_app->dimmer.TickAnimation()) {
                    // 画面の補間に同期してトレイ円弧ゲージも滑らかに伸縮させる（約 35fps 間引き）
                    g_app->tray.UpdateGaugeIconAnimated(
                        g_app->dimmer.GetCurrentAppliedGainPercent(),
                        g_app->dimmer.IsEnabled()
                    );
                } else {
                    SyncAnimationTimer(hwnd);
                    SyncTrayVisual();
                }
            } else if (wParam == kSingleClickTimerId && g_app != nullptr) {
                KillTimer(hwnd, kSingleClickTimerId);
                if (g_app->pendingSingleClick) {
                    g_app->pendingSingleClick = false;
                    if (!g_app->settingsWindow.IsConfirming()) {
                        // 左シングルクリック確定: フィルター ON/OFF 一時トグル（スムーズ遷移）
                        if (g_app->dimmer.IsTemporaryBypassed()) {
                            g_app->autoNd.SuppressFullscreenBypassForCurrentWindow();
                        }
                        SuppressActiveAppRuleIfNeeded();
                        g_app->dimmer.ToggleEnabled();
                        g_app->autoNd.NotifyResumeFromManualToggle(g_app->dimmer.IsEnabled());
                        SyncAnimationTimer(hwnd);
                        SyncTrayVisual();
                        ScheduleConfigSave(hwnd);
                    }
                }
            } else if (wParam == kAutoNdTimerId && g_app != nullptr) {
                if (!g_app->settingsWindow.IsConfirming()) {
                    const int prevEffectiveGain = g_app->dimmer.GetEffectiveGainPercent();
                    const ndglass::AutoNdTickResult res = g_app->autoNd.Tick(
                        prevEffectiveGain,
                        g_app->dimmer.IsEnabled(),
                        g_app->dimmer.IsTemporaryBypassed() || g_app->dimmer.IsAppRuleOverridden() || g_app->dimmer.IsIdleDimmed(),
                        g_app->dimmer.GetMinGainPercent(),
                        g_app->dimmer.GetMaxGainPercent()
                    );
                    if (res.requestGainChange) {
                        // 下げるときはスッと (520ms / Ease-Out)、上げるときはオプション有効ならじわっと (10000ms / Ease-In-Out) 補間
                        // 自動調光ごとの頻繁なディスク書き込みは避け、終了時・手動操作時・学習時に保存する
                        const bool slowUp = (res.nextGainPercent > prevEffectiveGain) && g_app->config.autoNd.slowBrighten;
                        g_app->dimmer.SetGainPercent(res.nextGainPercent, true, slowUp ? 10000.0 : 520.0, slowUp);
                        SyncAnimationTimer(hwnd);
                        SyncTrayVisual();
                    } else if (res.scheduleStateChanged) {
                        SyncTrayVisual();
                    }
                    if (res.targetLearned) {
                        g_app->config.autoNd = g_app->autoNd.GetSettings();
                        PersistConfigNow(hwnd);
                        if (g_app->settingsWindow.IsOpen()) {
                            g_app->settingsWindow.SyncValues(
                                g_app->dimmer.GetMinGainPercent(),
                                g_app->dimmer.GetMaxGainPercent(),
                                g_app->config.stepPercent,
                                g_app->dimmer.IsSmoothTransitionEnabled(),
                                g_app->config.fullscreenBypass,
                                ndglass::IsAutoStartEnabled(),
                                g_app->config.trayIconStyle,
                                g_app->config.appRulesEnabled,
                                g_app->config.showAppRuleInContextMenu,
                                g_app->config.appRules,
                                g_app->autoNd.GetSettings(),
                                g_app->config.idleDim
                            );
                        }
                    }
                }
            } else if (wParam == kFullscreenBypassTimerId && g_app != nullptr) {
                if (g_app->config.fullscreenBypass && !g_app->settingsWindow.IsConfirming()) {
                    const bool fsMedia = g_app->autoNd.UpdateFullscreenMediaBypassState();
                    if (fsMedia != g_app->dimmer.IsTemporaryBypassed()) {
                        g_app->dimmer.SetTemporaryBypass(fsMedia, 360.0);
                        SyncAnimationTimer(hwnd);
                        SyncTrayVisual();
                    }
                }
            } else if (wParam == kAppRuleTimerId && g_app != nullptr) {
                EvaluateAppRulesTick(hwnd);
            } else if (wParam == kIdleDimTimerId && g_app != nullptr) {
                EvaluateIdleDimTick(hwnd);
            }
            return 0;
        }

        case WM_SETTINGCHANGE: {
            // Windows のライト／ダークテーマ変更時にシステム連動トレイアイコンを即時再描画する
            if (g_app != nullptr) {
                const wchar_t* area = reinterpret_cast<const wchar_t*>(lParam);
                if (area == nullptr || _wcsicmp(area, L"ImmersiveColorSet") == 0) {
                    g_app->tray.RefreshTheme();
                }
            }
            return 0;
        }

        case WM_DISPLAYCHANGE: {
            if (g_app != nullptr) {
                g_app->autoNd.NotifyDisplayChange();
                if (!g_app->settingsWindow.IsConfirming()) {
                    g_app->dimmer.Reapply();
                    SyncAnimationTimer(hwnd);
                    SyncTrayVisual();
                }
            }
            return 0;
        }

        case WM_POWERBROADCAST: {
            // スリープ復帰後にフィルターが解除されるのを防ぐ
            if (g_app != nullptr &&
                (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND)) {
                g_app->autoNd.NotifyDisplayChange();
                if (!g_app->settingsWindow.IsConfirming()) {
                    g_app->dimmer.Reapply();
                    SyncAnimationTimer(hwnd);
                }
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

    // WinRT / COM STA を起動時に 1 回だけ初期化（WGC およびシェルショートカット用）
    struct ScopedWinRt {
        bool initialized = false;
        ScopedWinRt() {
            const HRESULT hr = RoInitialize(RO_INIT_SINGLETHREADED);
            initialized = (hr == S_OK || hr == S_FALSE);
        }
        ~ScopedWinRt() {
            if (initialized) {
                RoUninitialize();
            }
        }
        ScopedWinRt(const ScopedWinRt&) = delete;
        ScopedWinRt& operator=(const ScopedWinRt&) = delete;
    };
    ScopedWinRt winRtGuard;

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

    // 2. 前回設定を読み込み、安全範囲にクランプして適用（アニメーション ON 時は約 360ms で自然に馴染ませる）
    app.config = ndglass::LoadConfig();
    app.dimmer.ApplyState(
        app.config.gainPercent,
        app.config.enabled,
        app.config.lastNonFullGainPercent,
        app.config.minGainPercent,
        app.config.maxGainPercent,
        app.config.smoothTransition,
        true,
        360.0
    );
    SyncAnimationTimer(hwnd);
    app.autoNd.ApplySettings(app.config.autoNd);
    SyncAutoNdTimer(hwnd);
    SyncFullscreenBypassTimer(hwnd);
    SyncAppRuleTimer(hwnd);
    SyncIdleDimTimer(hwnd);

    // 3. タスクトレイアイコンを登録（起動アニメーション開始時は現在補間値から滑らかに追従）
    app.tray.SetStyle(app.config.trayIconStyle);
    if (!app.tray.Create(
            hwnd,
            app.dimmer.GetEffectiveGainPercent(),
            app.dimmer.IsEnabled(),
            app.dimmer.GetLastNonFullGainPercent(),
            app.autoNd.IsActivelyRunning(),
            app.dimmer.IsTemporaryBypassed(),
            app.dimmer.IsAnimating() ? app.dimmer.GetCurrentAppliedGainPercent() : -1.0f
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
            const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            PostMessageW(hwnd, WM_APP_TRAY_TOUCHPAD_WHEEL, shiftHeld ? 1 : 0, static_cast<LPARAM>(delta));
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
