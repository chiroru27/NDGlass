#include "dimmer.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <magnification.h>

#include <algorithm>
#include <cmath>

namespace ndglass {

namespace {

// 高精度タイマー (ミリ秒) を取得する
double NowMs() {
    static const double kFreqInvMs = []() {
        LARGE_INTEGER freq{};
        if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
            return 1000.0 / static_cast<double>(freq.QuadPart);
        }
        return 0.0;
    }();
    LARGE_INTEGER now{};
    if (kFreqInvMs > 0.0 && QueryPerformanceCounter(&now)) {
        return static_cast<double>(now.QuadPart) * kFreqInvMs;
    }
    return static_cast<double>(GetTickCount64());
}

// RGB 対角成分を同一係数でスケーリングする無彩色 5x5 行列を作成
MAGCOLOREFFECT CreateGainMatrix(float gain) {
    MAGCOLOREFFECT effect = {};
    effect.transform[0][0] = gain; // R
    effect.transform[1][1] = gain; // G
    effect.transform[2][2] = gain; // B
    effect.transform[3][3] = 1.0f; // A
    effect.transform[4][4] = 1.0f; // 斉次座標（固定）
    return effect;
}

// 下限と上限を常に安全かつ min < max に正規化する
void NormalizeLimits(int& minPercent, int& maxPercent) {
    minPercent = std::clamp(minPercent, kHardMinGainPercent, kMaxAllowedMinGainPercent);
    maxPercent = std::clamp(maxPercent, kMinAllowedMaxGainPercent, kHardMaxGainPercent);
    if (minPercent >= maxPercent) {
        if (maxPercent > kHardMinGainPercent) {
            minPercent = maxPercent - 1;
        } else {
            maxPercent = minPercent + 1;
        }
    }
}

} // namespace

Dimmer::~Dimmer() {
    Shutdown();
}

bool Dimmer::Initialize() {
    if (initialized_) {
        return true;
    }
    if (!MagInitialize()) {
        return false;
    }

    // 起動時のマウス軌跡設定を記憶しておき、終了時・100% 時に元へ戻せるようにする
    UINT currentTrails = 0;
    if (SystemParametersInfoW(SPI_GETMOUSETRAILS, 0, &currentTrails, 0) != FALSE) {
        originalMouseTrails_ = currentTrails;
        originalMouseTrailsCaptured_ = true;
    }

    currentAppliedGain_ = 1.0f;
    animStartGain_ = 1.0f;
    animTargetGain_ = 1.0f;
    animating_ = false;
    initialized_ = true;
    return true;
}

void Dimmer::Shutdown() {
    animating_ = false;
    temporaryBypass_ = false;
    appRuleOverridePercent_ = -1;
    idleDimPercent_ = -1;

    // ソフトウェアカーソル化していた場合は必ず元の設定へ復元する
    UpdateSoftwareCursor(false);

    if (!initialized_) {
        return;
    }

    // 終了前に必ず単位行列 (1.0) へ即時復元し、画面が暗いまま残る事故を防ぐ
    MAGCOLOREFFECT identity = CreateGainMatrix(1.0f);
    MagSetFullscreenColorEffect(&identity);
    MagUninitialize();

    currentAppliedGain_ = 1.0f;
    initialized_ = false;
}

void Dimmer::SetSmoothTransition(bool enable) {
    smoothTransition_ = enable;
    if (!smoothTransition_ && animating_) {
        animating_ = false;
        ApplyMatrixForGain(animTargetGain_, false);
    }
}

bool Dimmer::ApplyState(
    int gainPercent,
    bool enabled,
    int lastNonFullGainPercent,
    int minGainPercent,
    int maxGainPercent,
    bool smoothTransition,
    bool animate,
    double durationOverrideMs
) {
    NormalizeLimits(minGainPercent, maxGainPercent);
    minGainPercent_ = minGainPercent;
    maxGainPercent_ = maxGainPercent;
    smoothTransition_ = smoothTransition;

    gainPercent_ = std::clamp(gainPercent, minGainPercent_, kHardMaxGainPercent);
    if (gainPercent_ > maxGainPercent_ && gainPercent_ < kHardMaxGainPercent) {
        gainPercent_ = maxGainPercent_;
    }

    const int maxToggle = ComputeMaxToggleGainPercent(minGainPercent_, maxGainPercent_);
    lastNonFullGainPercent_ = std::clamp(lastNonFullGainPercent, minGainPercent_, maxToggle);
    enabled_ = enabled;
    temporaryBypass_ = false;
    appRuleOverridePercent_ = -1;
    idleDimPercent_ = -1;

    if (gainPercent_ < kHardMaxGainPercent) {
        lastNonFullGainPercent_ = gainPercent_;
    }

    return TransitionToPercent(GetEffectiveGainPercent(), animate, durationOverrideMs);
}

bool Dimmer::SetLimits(int minGainPercent, int maxGainPercent, bool clampCurrent) {
    NormalizeLimits(minGainPercent, maxGainPercent);
    minGainPercent_ = minGainPercent;
    maxGainPercent_ = maxGainPercent;

    const int maxToggle = ComputeMaxToggleGainPercent(minGainPercent_, maxGainPercent_);
    lastNonFullGainPercent_ = std::clamp(lastNonFullGainPercent_, minGainPercent_, maxToggle);

    if (clampCurrent && enabled_) {
        gainPercent_ = std::clamp(gainPercent_, minGainPercent_, maxGainPercent_);
        if (gainPercent_ < kHardMaxGainPercent) {
            lastNonFullGainPercent_ = gainPercent_;
        }
    }
    if (appRuleOverridePercent_ >= 0) {
        appRuleOverridePercent_ = std::clamp(appRuleOverridePercent_, minGainPercent_, kHardMaxGainPercent);
    }
    if (idleDimPercent_ >= 0) {
        idleDimPercent_ = std::clamp(idleDimPercent_, kHardMinGainPercent, kHardMaxGainPercent);
    }

    return TransitionToPercent(GetEffectiveGainPercent(), true);
}

bool Dimmer::SetGainPercent(int percent, bool animate, double durationOverrideMs, bool useEaseInOut) {
    const int clamped = std::clamp(percent, minGainPercent_, maxGainPercent_);
    gainPercent_ = clamped;
    enabled_ = true;
    temporaryBypass_ = false;
    appRuleOverridePercent_ = -1;
    idleDimPercent_ = -1;

    if (gainPercent_ < kHardMaxGainPercent) {
        lastNonFullGainPercent_ = gainPercent_;
    }

    return TransitionToPercent(gainPercent_, animate, durationOverrideMs, useEaseInOut);
}

bool Dimmer::PreviewPercent(int percent) {
    // 内部状態 (gainPercent_ 等) は書き換えずに画面だけ即時適用する（下限 5 秒確認用）
    animating_ = false;
    const int safePreview = std::clamp(percent, kHardMinGainPercent, kHardMaxGainPercent);
    const float gain = static_cast<float>(safePreview) / 100.0f;
    return ApplyMatrixForGain(gain, false);
}

int Dimmer::GetWheelBaseGainPercent() const {
    if (animating_ && animDurationMs_ >= 1000.0) {
        return std::clamp(
            static_cast<int>(std::lround(currentAppliedGain_ * 100.0f)),
            kHardMinGainPercent,
            kHardMaxGainPercent
        );
    }
    return GetEffectiveGainPercent();
}

bool Dimmer::AdjustBySteps(int steps, int stepPercent) {
    if (steps == 0) {
        return true;
    }

    const int safeStep = std::clamp(stepPercent, 1, 25);
    const int basePercent = GetWheelBaseGainPercent();

    // 一時 OFF（100% 表示中）に上スクロールしても何も変えず 100% を維持
    if (!enabled_ && steps > 0 && basePercent >= maxGainPercent_) {
        return true;
    }

    int targetPercent = basePercent + (steps * safeStep);
    if (steps < 0 && basePercent > maxGainPercent_) {
        // 100% リセット状態から上限 (<100%) 設定時に下スクロールした場合は上限以下へ自然に入る
        targetPercent = std::min(targetPercent, maxGainPercent_);
    }

    const int nextPercent = std::clamp(targetPercent, minGainPercent_, maxGainPercent_);
    return SetGainPercent(nextPercent, true);
}

bool Dimmer::ToggleEnabled() {
    if (temporaryBypass_ || appRuleOverridePercent_ >= 0 || idleDimPercent_ >= 0) {
        // 一時解除・アプリ別ルール・アイドル減光中に手動トグルされた場合は、上書きを終えて元の暗さへ戻す
        temporaryBypass_ = false;
        appRuleOverridePercent_ = -1;
        idleDimPercent_ = -1;
        enabled_ = true;
        if (gainPercent_ >= kHardMaxGainPercent) {
            const int maxToggle = ComputeMaxToggleGainPercent(minGainPercent_, maxGainPercent_);
            gainPercent_ = std::clamp(lastNonFullGainPercent_, minGainPercent_, maxToggle);
        }
        return TransitionToPercent(gainPercent_, true);
    }

    if (enabled_ && gainPercent_ < kHardMaxGainPercent) {
        // 現在減光中 -> 前回の暗さを記憶したまま一時 OFF (100%)
        lastNonFullGainPercent_ = gainPercent_;
        enabled_ = false;
        return TransitionToPercent(kHardMaxGainPercent, true);
    }

    // 一時 OFF 中、または 100% 状態 -> 記憶している前回の暗さへ切り替え
    enabled_ = true;
    const int maxToggle = ComputeMaxToggleGainPercent(minGainPercent_, maxGainPercent_);
    gainPercent_ = std::clamp(lastNonFullGainPercent_, minGainPercent_, maxToggle);
    return TransitionToPercent(gainPercent_, true);
}

bool Dimmer::SetTemporaryBypass(bool bypass, double durationMs) {
    if (temporaryBypass_ == bypass) {
        return true;
    }
    temporaryBypass_ = bypass;
    return TransitionToPercent(GetEffectiveGainPercent(), true, durationMs);
}

bool Dimmer::SetAppRuleOverride(int percent, double durationMs) {
    const int safePercent = std::clamp(percent, minGainPercent_, kHardMaxGainPercent);
    if (appRuleOverridePercent_ == safePercent) {
        return true;
    }
    appRuleOverridePercent_ = safePercent;
    return TransitionToPercent(GetEffectiveGainPercent(), true, durationMs);
}

bool Dimmer::ClearAppRuleOverride(double durationMs) {
    if (appRuleOverridePercent_ < 0) {
        return true;
    }
    appRuleOverridePercent_ = -1;
    return TransitionToPercent(GetEffectiveGainPercent(), true, durationMs);
}

bool Dimmer::SetIdleDim(int percent, double durationMs) {
    // 省エネ減光は未操作時専用のため全般下限を下回れるが、絶対下限 1% は必ず守る
    const int safePercent = std::clamp(percent, kHardMinGainPercent, kHardMaxGainPercent);
    if (idleDimPercent_ == safePercent) {
        return true;
    }
    idleDimPercent_ = safePercent;
    return TransitionToPercent(GetEffectiveGainPercent(), true, durationMs);
}

bool Dimmer::ClearIdleDim(double durationMs) {
    if (idleDimPercent_ < 0) {
        return true;
    }
    idleDimPercent_ = -1;
    return TransitionToPercent(GetEffectiveGainPercent(), true, durationMs);
}

bool Dimmer::Reset(bool animate) {
    if (gainPercent_ < kHardMaxGainPercent) {
        lastNonFullGainPercent_ = gainPercent_;
    }
    // 緊急解除・リセットは上限設定に関わらず無条件で 100% (フィルター完全解除) へ戻す
    gainPercent_ = kHardMaxGainPercent;
    enabled_ = true;
    temporaryBypass_ = false;
    appRuleOverridePercent_ = -1;
    idleDimPercent_ = -1;
    return TransitionToPercent(kHardMaxGainPercent, animate);
}

bool Dimmer::Reapply() {
    if (!initialized_) {
        return false;
    }
    return TransitionToPercent(GetEffectiveGainPercent(), false);
}

bool Dimmer::TransitionToPercent(int percent, bool animate, double durationOverrideMs, bool useEaseInOut) {
    if (!initialized_) {
        return false;
    }

    const int safePercent = std::clamp(percent, kHardMinGainPercent, kHardMaxGainPercent);
    const float targetGain = static_cast<float>(safePercent) / 100.0f;

    // 即時適用（アニメーション OFF、緊急解除、差分微小時）
    if (!animate || !smoothTransition_ || std::fabs(targetGain - currentAppliedGain_) < 0.0005f) {
        animating_ = false;
        animUseEaseInOut_ = false;
        animStartGain_ = targetGain;
        animTargetGain_ = targetGain;
        return ApplyMatrixForGain(targetGain, false);
    }

    // 現在表示中のゲインからシームレスに新目標へ繋ぎ直す（連続スクロールでも引っかかりゼロ）
    animStartGain_ = currentAppliedGain_;
    animTargetGain_ = targetGain;
    animStartTimeMs_ = NowMs();
    animUseEaseInOut_ = useEaseInOut;

    if (durationOverrideMs > 0.0) {
        animDurationMs_ = std::clamp(durationOverrideMs, 80.0, 15000.0);
    } else {
        // 変化量に応じた自然な所要時間（5% 変化で約 140ms、大きなトグルで約 200ms）
        const double diff = static_cast<double>(std::fabs(animTargetGain_ - animStartGain_));
        animDurationMs_ = std::clamp(125.0 + diff * 260.0, 135.0, 210.0);
    }
    animating_ = true;

    // 減光開始時は先行してソフトウェアカーソルへ切り替えておく（フェード開始直後のカーソル光り防止）
    if (animTargetGain_ < 0.999f || currentAppliedGain_ < 0.999f) {
        UpdateSoftwareCursor(true);
    }

    return true;
}

bool Dimmer::TickAnimation() {
    if (!initialized_ || !animating_) {
        animating_ = false;
        return false;
    }

    const double elapsed = NowMs() - animStartTimeMs_;
    const double t = std::clamp(elapsed / animDurationMs_, 0.0, 1.0);

    if (t >= 1.0) {
        animating_ = false;
        ApplyMatrixForGain(animTargetGain_, false);
        return false;
    }

    double eased = 0.0;
    if (animUseEaseInOut_) {
        // Ease-In-Out Cubic: 出だしも終わりもゆっくりな S 字カーブ（オート ND のじんわり増光用）
        if (t < 0.5) {
            eased = 4.0 * t * t * t;
        } else {
            const double u = -2.0 * t + 2.0;
            eased = 1.0 - (u * u * u) * 0.5;
        }
    } else {
        // Ease-Out Cubic: 回し始めはスッと反応し、目標値へ滑らかに収束する
        const double inv = 1.0 - t;
        eased = 1.0 - (inv * inv * inv);
    }
    const float nextGain = animStartGain_ + static_cast<float>((animTargetGain_ - animStartGain_) * eased);

    // 長時間 S 字補間の始端・終端など変化量が極小 (0.04% 未満) のフレームは API 呼び出しを省く
    if (std::fabs(nextGain - currentAppliedGain_) >= 0.0004f) {
        // 100% へ戻る途中でも完了まではソフトウェアカーソルを維持する
        ApplyMatrixForGain(nextGain, true);
    }
    return true;
}

bool Dimmer::ApplyMatrixForGain(float gain, bool keepSoftwareCursor) {
    if (!initialized_) {
        return false;
    }

    // フェイルセーフ: ここで最終的にも絶対下限 0.01 (0% 禁止) を強制保証する
    constexpr float kHardMinFloat = static_cast<float>(kHardMinGainPercent) / 100.0f;
    const float safeGain = std::clamp(gain, kHardMinFloat, 1.0f);
    MAGCOLOREFFECT effect = CreateGainMatrix(safeGain);
    const bool ok = (MagSetFullscreenColorEffect(&effect) != FALSE);
    currentAppliedGain_ = safeGain;

    // 減光中またはアニメーション中はソフトウェアカーソルを維持し、100% 到達時に元のカーソルへ戻す
    const bool needSoftwareCursor = keepSoftwareCursor || (safeGain < 0.999f);
    UpdateSoftwareCursor(needSoftwareCursor);
    return ok;
}

void Dimmer::UpdateSoftwareCursor(bool enable) {
    // もともと OS 側でマウス軌跡 (値 > 1) を有効にしている場合はユーザー設定を尊重して触らない
    if (originalMouseTrailsCaptured_ && originalMouseTrails_ > 1) {
        return;
    }

    if (enable) {
        if (!softwareCursorActive_) {
            // レジストリへは書き込まず (fWinIni=0)、メモリ上のみ -1 を設定して残像なしソフトウェアカーソル化
            if (SystemParametersInfoW(SPI_SETMOUSETRAILS, static_cast<UINT>(-1), nullptr, 0) != FALSE) {
                softwareCursorActive_ = true;
            }
        }
    } else {
        if (softwareCursorActive_) {
            const UINT restoreValue = originalMouseTrailsCaptured_ ? originalMouseTrails_ : 0;
            SystemParametersInfoW(SPI_SETMOUSETRAILS, restoreValue, nullptr, 0);
            softwareCursorActive_ = false;
        }
    }
}

} // namespace ndglass
