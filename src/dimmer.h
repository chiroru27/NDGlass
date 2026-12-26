#pragma once

// 減光エンジン (Magnification API を用いた無彩色ゲイン制御 + ソフトウェアカーソル自動切替 + スムーズ補間)

namespace ndglass {

// 絶対安全境界: 完全 0% (真っ暗) は禁止し、ユーザー設定は 1% ～ 100% の範囲で許可する
constexpr int kHardMinGainPercent = 1;
constexpr int kHardMaxGainPercent = 100;
constexpr int kMaxAllowedMinGainPercent = 95;
constexpr int kMinAllowedMaxGainPercent = 10;

constexpr int kDefaultMinGainPercent = 20;
constexpr int kDefaultMaxGainPercent = 100;
constexpr int kDefaultStepPercent = 5;
constexpr int kDefaultToggleGainPercent = 70;

// トグル復帰時に許可する明るさ上限（上限が 100% でも最低 5% は減光した値へ復帰させる）
inline int ComputeMaxToggleGainPercent(int minGainPercent, int maxGainPercent) {
    const int cap = (maxGainPercent < (kHardMaxGainPercent - 5))
        ? maxGainPercent
        : (kHardMaxGainPercent - 5);
    return (minGainPercent > cap) ? minGainPercent : cap;
}

class Dimmer {
public:
    Dimmer() = default;
    ~Dimmer();

    Dimmer(const Dimmer&) = delete;
    Dimmer& operator=(const Dimmer&) = delete;

    // Magnification API の初期化
    bool Initialize();

    // 確実に 1.0 (通常表示) と元のカーソル設定へ即時復元してから終了する
    void Shutdown();

    // 起動時・再読み込み時の設定復元（smoothTransition 有効かつ animate=true ならなめらかに遷移）
    bool ApplyState(
        int gainPercent,
        bool enabled,
        int lastNonFullGainPercent,
        int minGainPercent,
        int maxGainPercent,
        bool smoothTransition,
        bool animate = false,
        double durationOverrideMs = 0.0
    );

    // スムーズアニメーションの ON/OFF を切り替える
    void SetSmoothTransition(bool enable);
    bool IsSmoothTransitionEnabled() const { return smoothTransition_; }

    // 上限・下限を更新する（clampCurrent=true なら現在の明るさも新範囲へ収めて適用）
    bool SetLimits(int minGainPercent, int maxGainPercent, bool clampCurrent = true);

    // 明るさ (%) を直接設定（現在の下限～上限の範囲へクランプし、フィルターを ON にする）
    bool SetGainPercent(int percent, bool animate = true, double durationOverrideMs = 0.0, bool useEaseInOut = false);

    // 内部状態を書き換えずに指定パーセントを即時一時プレビュー適用する（下限 5 秒確認用）
    bool PreviewPercent(int percent);

    // ホイール／タッチパッドのステップ数に応じて明るさを増減（正: 明るく / 負: 暗く）
    bool AdjustBySteps(int steps, int stepPercent);

    // 左クリック用: フィルターの ON/OFF 一時トグル
    bool ToggleEnabled();

    // フルスクリーン自動一時解除（内部設定を保ったまま 100% ⇔ 元の暗さを滑らかに往復する）
    bool SetTemporaryBypass(bool bypass, double durationMs = 360.0);
    bool IsTemporaryBypassed() const { return temporaryBypass_; }

    // アプリ別ルールによる一時明るさ上書き（-1 で解除、内部設定は変更せず滑らかに往復する）
    bool SetAppRuleOverride(int percent, double durationMs = 320.0);
    bool ClearAppRuleOverride(double durationMs = 320.0);
    bool IsAppRuleOverridden() const { return appRuleOverridePercent_ >= 0; }
    int GetAppRuleOverridePercent() const { return appRuleOverridePercent_; }

    // 無操作（アイドル）時の一時減光（-1 で解除、元の明るさより明るくならない・安全下限を厳守）
    bool SetIdleDim(int percent, double durationMs = 600.0);
    bool ClearIdleDim(double durationMs = 220.0);
    bool IsIdleDimmed() const { return idleDimPercent_ >= 0; }
    int GetIdleDimPercent() const { return idleDimPercent_; }

    // 緊急解除・リセット用: 上限設定に関わらず無条件で 100% へ戻す（緊急時は animate=false で即時 0ms）
    bool Reset(bool animate = false);

    // ディスプレイ構成変更・スリープ復帰・プレビューキャンセル時に現在のフィルターを即時再適用する
    bool Reapply();

    // アニメーションを 1 フレーム進める（継続中なら true、目標到達で完了したら false を返す）
    bool TickAnimation();
    bool IsAnimating() const { return animating_; }

    bool IsInitialized() const { return initialized_; }
    bool IsEnabled() const { return enabled_; }
    int GetGainPercent() const { return gainPercent_; }
    int GetLastNonFullGainPercent() const { return lastNonFullGainPercent_; }
    int GetMinGainPercent() const { return minGainPercent_; }
    int GetMaxGainPercent() const { return maxGainPercent_; }

    // 目標として設定されている実効明るさ (%) を返す（一時 OFF／フルスクリーン一時解除中は 100、アプリ別ルール・アイドル時はその指定値）
    int GetEffectiveGainPercent() const {
        if (!enabled_ || temporaryBypass_) {
            return kHardMaxGainPercent;
        }
        if (appRuleOverridePercent_ >= 0) {
            return appRuleOverridePercent_;
        }
        if (idleDimPercent_ >= 0) {
            return (idleDimPercent_ < gainPercent_) ? idleDimPercent_ : gainPercent_;
        }
        return gainPercent_;
    }

    // 補間アニメーション中の現在適用済み明るさ (%) を小数精度で返す（トレイ円弧アニメ用）
    float GetCurrentAppliedGainPercent() const { return currentAppliedGain_ * 100.0f; }

    // 手動スクロールの起点となる明るさ (%) を返す（1 秒以上のゆっくり補間中は現在表示値を起点にする）
    int GetWheelBaseGainPercent() const;

private:
    bool TransitionToPercent(int percent, bool animate, double durationOverrideMs = 0.0, bool useEaseInOut = false);
    bool ApplyMatrixForGain(float gain, bool keepSoftwareCursor);
    void UpdateSoftwareCursor(bool enable);

    bool initialized_ = false;
    bool enabled_ = true;
    bool temporaryBypass_ = false;
    int appRuleOverridePercent_ = -1;
    int idleDimPercent_ = -1;
    bool smoothTransition_ = true;
    int minGainPercent_ = kDefaultMinGainPercent;
    int maxGainPercent_ = kDefaultMaxGainPercent;
    int gainPercent_ = kHardMaxGainPercent;
    int lastNonFullGainPercent_ = kDefaultToggleGainPercent;

    // 連続イージング補間アニメーションの状態
    float currentAppliedGain_ = 1.0f;
    float animStartGain_ = 1.0f;
    float animTargetGain_ = 1.0f;
    double animStartTimeMs_ = 0.0;
    double animDurationMs_ = 160.0;
    bool animUseEaseInOut_ = false;
    bool animating_ = false;

    // 減光中のみソフトウェアカーソルへ自動切替するための状態管理（レジストリ不使用）
    bool softwareCursorActive_ = false;
    bool originalMouseTrailsCaptured_ = false;
    unsigned int originalMouseTrails_ = 0;
};

} // namespace ndglass
