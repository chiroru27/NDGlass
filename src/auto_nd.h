#pragma once

#include <windows.h>

#include "solar_calc.h"

#include <array>
#include <memory>
#include <string>
#include <vector>

// Windows Graphics Capture (WGC・Windows 11 枠なしモード) を用いた学習型オート ND
// ・DXGI Desktop Duplication を使わないため、Netflix 等の HDR/DRM 再生・全画面往復でも暗転しない
// ・オート ND が OFF または指定時間帯外のあいだは WGC セッションを完全解放して負荷ゼロを維持する
// ・レジストリ書き込み一切なし（学習結果は NDGlass.ini に保存）

namespace ndglass {

constexpr int kAutoNdScaleMax = 100;
constexpr int kMinAutoNdTargetApl = 10;
constexpr int kMaxAutoNdTargetApl = 95;
constexpr int kDefaultAutoNdTargetApl = 65;
constexpr int kDefaultAutoNdStartMinutes = 19 * 60; // 19:00
constexpr int kDefaultAutoNdEndMinutes = 7 * 60;    // 07:00
constexpr int kAutoNdTimeSlotCount = 8;             // 3 時間刻み (0, 3, 6, 9, 12, 15, 18, 21 時)
constexpr double kMaxAutoNdTimeOffset = 25.0;       // 時間帯ごとの最大補正幅 (-25 .. +25)

// WGC が取得する減光前の生輝度 (0..100) と現在の明るさ (%) から、実効画面光量 (0..100) を算出する
inline double ComputeEffectiveAutoNdApl(double rawP80, int effectiveGainPercent) {
    const double g = (effectiveGainPercent < 0)
        ? 0.0
        : ((effectiveGainPercent > 100) ? 100.0 : static_cast<double>(effectiveGainPercent));
    const double eff = rawP80 * (g / 100.0);
    return (eff < 0.0) ? 0.0 : ((eff > 100.0) ? 100.0 : eff);
}

// ライブゲージ上で「目標上限を超過している」と判定するしきい値
inline double ComputeAutoNdOverThreshold(int targetApl) {
    const double v = static_cast<double>(targetApl) + 2.5;
    return (v < 98.0) ? v : 98.0;
}

enum class AutoNdLiveState {
    Disabled,
    OutsideSchedule,
    PausedByDimmerOff,
    PausedByReset,
    PausedByFullscreen,
    PausedByAppRule,
    PausedByIdleDim,
    Running,
};

struct AutoNdSettings {
    bool enabled = false;
    bool learnFromWheel = true;
    bool learnTimeOfDay = true;
    bool slowBrighten = true;
    int targetApl = kDefaultAutoNdTargetApl;
    int learnedCount = 0;
    std::array<double, kAutoNdTimeSlotCount> timeOffsets{}; // 0, 3, 6, 9, 12, 15, 18, 21 時の補正値（春分・秋分基準）
    bool scheduleEnabled = false;
    int startMinutes = kDefaultAutoNdStartMinutes; // 0..1410 (30 分刻み)
    int endMinutes = kDefaultAutoNdEndMinutes;     // 0..1410 (30 分刻み)
    bool seasonalSolarEnabled = false;               // オフライン太陽計算で日の出・日の入りに季節追従するか
    int solarPresetIndex = kDefaultSolarPresetIndex; // 0..7: 日本主要都市 / 8: カスタム緯度・経度
    double solarLatitude = kDefaultSolarLatitude;    // カスタム緯度 (-66.0 .. +66.0)
    double solarLongitude = kDefaultSolarLongitude;  // カスタム経度 (-180.0 .. +180.0)
};

// 指定設定の当日の日の出・日の入り時刻を取得する（オフライン太陽計算）
SolarTimes GetAutoNdSolarTimesToday(const AutoNdSettings& settings);

// 指定時刻（0..1439 分）の時間帯オフセットを 8 点コサイン補間で算出する（learnTimeOfDay=false 時は 0.0）
double ComputeAutoNdTimeOffsetAtMinute(const AutoNdSettings& settings, int minuteOfDay);

// 現在時刻の時間帯オフセットを算出する
double GetCurrentAutoNdTimeOffset(const AutoNdSettings& settings);

// 現在時刻の実効目標上限（全体基準 + 時間帯補正、10..95 クランプ済み）を返す
int GetEffectiveAutoNdTargetApl(const AutoNdSettings& settings);

// 指定時刻（0..1439 分）がオート ND のスケジュール時間帯内かを判定する（スケジュール OFF 時は常に true）
bool IsMinuteWithinAutoNdSchedule(const AutoNdSettings& settings, int minuteOfDay);

struct AutoNdTickResult {
    bool requestGainChange = false;
    int nextGainPercent = 100;
    bool targetLearned = false;
    int learnedTargetApl = kDefaultAutoNdTargetApl;
    int learnedCount = 0;
    bool scheduleStateChanged = false;
};

// 最前面ウィンドウが Alt+Tab / タスクビュー / スタート等のシステムシェルオーバーレイか判定する
bool IsTransientShellOverlayWindow(HWND hwnd);

// 最前面ウィンドウがモニター全体を覆うフルスクリーン表示か判定する（デスクトップ・タスクバー・シェル UI 除外）
bool IsForegroundWindowFullscreen(HWND* outHwnd = nullptr);

// 最前面ウィンドウのアプリ自身が音声を出力中か WASAPI で判定する（Chrome 等の子プロセス対応）
bool IsForegroundAppPlayingAudio(HWND fgHwnd);

// システム全体で何らかの音声が再生中か WASAPI で軽量判定する（アイドルディミング例外用）
bool IsSystemPlayingAudio();

// IsSystemPlayingAudio() が内部キャッシュする COM オーディオ列挙子を安全に解放する（COM 終了前に呼ぶ）
void ShutdownSystemAudioCache();

// 省エネ減光で「音声再生中は暗くしない」が有効なときに要求する連続無音ホールド時間 (ms)
constexpr DWORD kIdleDimAudioSilenceHoldMs = 15000UL;

// 省エネ減光の連続無音ホールド状態
struct IdleDimAudioHoldState {
    bool silenceTracking = false;
    ULONGLONG silenceStartTick = 0;

    void Reset() {
        silenceTracking = false;
        silenceStartTick = 0;
    }
};

// 省エネ減光における音声再生中スキップ＋連続無音ホールドを評価する
// ・戻り値 true: 省エネ減光を発動または維持してよい
// ・戻り値 false: 音声再生中または連続無音ホールド未達のため待機（発動中なら解除）
bool EvaluateIdleDimAudioGate(
    bool skipWhenAudioPlaying,
    bool isAlreadyIdleDimmed,
    bool audioPlayingNow,
    ULONGLONG nowTick,
    DWORD silenceHoldMs,
    IdleDimAudioHoldState& state
);

// 最前面ウィンドウのアプリ情報（アプリ別ルール判定用・HWND キャッシュ付き）
struct ForegroundAppInfo {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    std::wstring processNameLower;
    std::wstring appIdLower; // PWA / Store アプリ識別用 AppUserModelID（通常アプリは空）
    bool isMaximizedOrFullscreen = false;
};
bool QueryForegroundAppInfo(ForegroundAppInfo& outInfo);
bool QueryAppInfoForWindow(HWND targetHwnd, ForegroundAppInfo& outInfo);

// 現在起動中のトップレベル可視ウィンドウのアプリ情報（通常アプリおよび Edge/Chrome PWA / Store アプリに対応）
struct RunningAppEntry {
    std::wstring processNameLower;
    std::wstring appIdLower;       // PWA / Store アプリの AppUserModelID（通常アプリは空）
    std::wstring suggestedDisplay; // 初期表示名（例: Prime Video / Netflix、通常アプリは空）
    std::wstring displayLabel;     // ドロップダウン表示名（例: Prime Video (msedge.exe) / chrome.exe）
    std::wstring exePath;
    HWND sampleHwnd = nullptr;
};

// 現在起動中のトップレベル可視ウィンドウのアプリ一覧を昇順・重複なしで取得する
std::vector<RunningAppEntry> EnumerateRunningWindowApps();

// トレイ右クリック時などに、タスクバーやシェル UI を除いた最前面ユーザーアプリを取得する
bool QueryTopUserAppEntry(RunningAppEntry& outEntry);

// プロセス名（小文字）に一致する起動中アプリの実行ファイルパスを検索する
std::wstring FindRunningAppExecutablePath(const std::wstring& processNameLower);

// プロセス名および任意の AppUserModelID に一致する起動中ウィンドウの HWND を検索する
HWND FindRunningAppWindow(const std::wstring& processNameLower, const std::wstring& appIdLower);

// 指定ウィンドウ固有のスモールアイコンを独立したコピーとして取得する（呼び出し側で DestroyIcon 必須）
HICON ExtractWindowSmallIconCopy(HWND hwnd);

class AutoNdController {
public:
    AutoNdController();
    ~AutoNdController();

    AutoNdController(const AutoNdController&) = delete;
    AutoNdController& operator=(const AutoNdController&) = delete;

    // 設定を適用する（OFF または時間帯外なら即座に WGC を解放する）
    void ApplySettings(const AutoNdSettings& settings);
    const AutoNdSettings& GetSettings() const { return settings_; }

    // 終了時に WGC / D3D11 リソースを確実に解放する
    void Shutdown();

    // ディスプレイ構成変更・スリープ復帰時に WGC を安全再初期化予約する
    void NotifyDisplayChange();

    // 現在時刻がスケジュール時間帯内か（スケジュール OFF 時は常に true）
    bool IsWithinScheduleNow() const;

    // オート ND が現在アクティブ稼働中か（enabled かつ時間帯内）
    bool IsActivelyRunning() const { return settings_.enabled && IsWithinScheduleNow(); }

    // 手動ホイール／タッチパッド操作を通知する（同じ画面では手動値を尊重し、自動学習を予約）
    void NotifyManualAdjustment(int prevEffectiveGain, int newEffectiveGain);

    // 緊急解除・リセット時に自動調光を一時停止する（再操作または設定変更まで再減光しない）
    void NotifyEmergencyReset();

    // INI 再読み込み時に一時停止・ラッチ状態をクリーンにリセットする
    void ResetRuntimeLocks();

    // トレイ左クリックでのトグル操作を通知する（減光再開時は緊急解除の一時停止を解除）
    void NotifyResumeFromManualToggle(bool dimmerEnabled);

    bool IsEmergencyPaused() const { return emergencyPaused_; }

    // 定期ティック（約 400ms 間隔でメインループから呼ぶ）
    AutoNdTickResult Tick(
        int currentEffectiveGain,
        bool dimmerEnabled,
        bool fullscreenBypassActive,
        int minGain,
        int maxGain
    );

    // 現在の減光後の実効画面光量を計測し、目標上限として手動学習する
    bool LearnCurrentScreenNow(int currentEffectiveGain, int& outTargetApl, int& outLearnedCount);

    // 学習データ（目標上限と学習回数）を既定値へリセットする
    void ResetLearning();

    // 直近で WGC が計測した減光前の生 P80 輝度 (0..100) を取得する
    double GetLastRawP80() const { return lastRawP80_; }
    bool HasValidSample() const { return hasValidSample_; }

    // 設定画面「オート ND」タブが開いているとき用のライブサンプリング（生 P80）と終了解放
    bool SampleOnceForPreview(double& outRawP80);
    void EndPreview();

    // フルスクリーン動画・ゲーム判定（F11 の静止 Web ページを除外し、動画・ゲームのみ一時解除）
    bool UpdateFullscreenMediaBypassState();
    void ResetFullscreenMediaLatch();
    // フルスクリーン一時解除中に手動操作された場合、同じ全画面中は再バイパスしない
    void SuppressFullscreenBypassForCurrentWindow();

private:
    bool EnsureWgcInitialized();
    void ReleaseWgc();
    bool MeasureCurrentP80(double& outP80, bool& outNewFrame, double* outChangedRatio = nullptr, double* outExactBlackRatio = nullptr);
    bool IsForegroundAppPlayingAudioCached(HWND fgHwnd);

    AutoNdSettings settings_;

    struct WgcImpl;
    struct AudioCache;
    std::unique_ptr<WgcImpl> wgc_;
    std::unique_ptr<AudioCache> audioCache_;
    ULONGLONG lastInitAttemptTick_ = 0;

    double lastRawP80_ = 0.0;
    double lastChangedRatio_ = 0.0;
    double lastExactBlackRatio_ = 0.0;
    unsigned long long sampleSeq_ = 0;
    ULONGLONG lastSampleTick_ = 0;
    bool hasValidSample_ = false;
    bool wasWithinSchedule_ = false;
    bool autoDimActive_ = false;
    bool emergencyPaused_ = false;

    // 手動操作後の猶予・同一画面アンカー・連続スクロール自動学習予約
    ULONGLONG manualPauseUntilTick_ = 0;
    bool manualAnchorActive_ = false;
    double manualAnchorRawP80_ = 0.0;
    ULONGLONG manualAnchorSetTick_ = 0;
    int manualAnchorDriftStreak_ = 0;
    ULONGLONG shellOverlayResumeTick_ = 0;
    bool pendingLearn_ = false;
    ULONGLONG pendingLearnAtTick_ = 0;
    int manualSessionStartGain_ = 100;
    bool hasManualSessionStart_ = false;

    // WGC 前フレーム保持（動画の連続ピクセル変化検知用）
    double prevGridLuma_[32 * 18]{};
    bool hasPrevGridLuma_ = false;

    // フルスクリーン動画・ゲーム判定ラッチ（全画面中の一時停止で暗く戻らないように維持）
    bool fullscreenMediaLatched_ = false;
    HWND fullscreenLatchedHwnd_ = nullptr;
    HWND fullscreenManualSuppressedHwnd_ = nullptr;
    int fullscreenMotionStreak_ = 0;
    int fullscreenBlackStreak_ = 0;
    unsigned long long lastFsConsumedSeq_ = 0;
    bool previewActive_ = false;
};

} // namespace ndglass
