#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "auto_nd.h"
#include "config.h"
#include "update_checker.h"

// UClock と完全同一の設計・体験（角丸カード・左サイドバー伸び縮みバー・右ペインフェード＆スライドアップ・3段 About タブ）

namespace ndglass {

struct SettingsCallbacks {
    // 左つまみ（下限）を離した直後のプレビュー適用
    std::function<void(int previewPercent)> onPreviewMin;
    // プレビューキャンセル／タイムアウト時の画面復元
    std::function<void()> onRevertPreview;
    // 下限・上限の確定反映と保存
    std::function<void(int minPercent, int maxPercent)> onCommitLimits;
    // ホイール刻み幅の変更反映と保存
    std::function<void(int stepPercent)> onCommitStep;
    // スムーズアニメーション ON/OFF の反映と保存
    std::function<void(bool smoothTransition)> onCommitSmoothTransition;
    // フルスクリーン自動 100% 一時解除 ON/OFF の反映と保存
    std::function<void(bool fullscreenBypass)> onCommitFullscreenBypass;
    // Windows 起動時の自動起動 ON/OFF（shell:startup ショートカット）
    std::function<void(bool autoStart)> onCommitAutoStart;
    // トレイアイコンスタイルの変更反映と保存
    std::function<void(TrayIconStyle style)> onCommitTrayIconStyle;
    // アプリ別ルール（全体 ON/OFF とルール一覧）の反映と保存
    std::function<void(bool enabled, const std::vector<AppRule>& rules)> onCommitAppRules;
    // コンテキストメニューへのアプリ別ルール項目表示 ON/OFF の反映と保存
    std::function<void(bool showInContextMenu)> onCommitShowAppRuleInMenu;
    // オート ND 設定の反映と保存
    std::function<void(const AutoNdSettings& settings)> onCommitAutoNd;
    // 省エネ（無操作時自動ディミング）設定の反映と保存
    std::function<void(const IdleDimSettings& settings)> onCommitIdleDim;
    // 現在の画面光量を即座に目標上限として学習する
    std::function<bool(AutoNdSettings& outUpdated)> onLearnAutoNdNow;
    // オート ND の学習データをリセットする
    std::function<void(AutoNdSettings& outUpdated)> onResetAutoNdLearning;
    // オート ND タブ表示中のライブ光量表示用クエリ（減光後の実効光量と稼働状態）
    std::function<bool(double& outEffectiveApl, AutoNdLiveState& outState)> onQueryAutoNdLive;
    // オート ND タブを閉じた際のプレビュー用 WGC 解放通知
    std::function<void()> onEndAutoNdPreview;
    // 設定ファイル (NDGlass.ini) を開く
    std::function<void()> onOpenIniFile;
};

class SettingsWindow {
public:
    SettingsWindow() = default;
    ~SettingsWindow();

    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    // 設定ウィンドウを開く（すでに開いていれば前面へアクティブ化）
    void OpenOrActivate(
        HINSTANCE hInstance,
        int minGainPercent,
        int maxGainPercent,
        int stepPercent,
        bool smoothTransition,
        bool fullscreenBypass,
        bool autoStartEnabled,
        TrayIconStyle trayIconStyle,
        bool appRulesEnabled,
        bool showAppRuleInContextMenu,
        const std::vector<AppRule>& appRules,
        const AutoNdSettings& autoNdSettings,
        const IdleDimSettings& idleDimSettings,
        SettingsCallbacks callbacks
    );

    // 外部からの設定リロード時や自動学習時に表示を最新値へ同期する
    void SyncValues(
        int minGainPercent,
        int maxGainPercent,
        int stepPercent,
        bool smoothTransition,
        bool fullscreenBypass,
        bool autoStartEnabled,
        TrayIconStyle trayIconStyle,
        bool appRulesEnabled,
        bool showAppRuleInContextMenu,
        const std::vector<AppRule>& appRules,
        const AutoNdSettings& autoNdSettings,
        const IdleDimSettings& idleDimSettings
    );

    // 緊急解除ホットキーやアプリ終了時に、表示中の 5 秒確認ダイアログを安全キャンセルする
    void CancelPendingConfirm(bool causedByEmergencyReset);

    // 設定ウィンドウを閉じる
    void CloseIfOpen();

    // 「アプリ別ルール」タブへ切り替え、指定アプリを編集モードまたは入力済み新規追加状態で開く
    void OpenAppRuleTarget(const RunningAppEntry& target);

    bool IsOpen() const { return hwnd_ != nullptr && IsWindow(hwnd_) != FALSE; }
    bool IsConfirming() const { return confirmInProgress_; }
    HWND GetHwnd() const { return hwnd_; }
    bool IsAnimating() const { return IsOpen() && (navAnimating_ || paneFading_ || timelineAnimating_); }
    void StepAllAnimations();

private:
    enum class DragTarget {
        None,
        MinThumb,
        MaxThumb,
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK SidebarProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK PaneFadeOverlayProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK RangeSliderProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK AutoNdSliderProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK TimelineChartProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    static LRESULT CALLBACK AppRuleListProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleSidebarMessage(HWND sidebarHwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandlePaneFadeMessage(HWND fadeHwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleRangeSliderMessage(HWND sliderHwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleAutoNdSliderMessage(HWND sliderHwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleTimelineChartMessage(HWND chartHwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleAppRuleListMessage(HWND listHwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateControls(HWND hwnd);
    void CreateAutoNdTabControls(HWND hwnd, int pageX, int pageY, int pageW);
    void CreateTimelineTabControls(HWND hwnd, int pageX, int pageY, int pageW);
    void CreateAppRulesTabControls(HWND hwnd, int pageX, int pageY, int pageW);
    void CreatePowerSaveTabControls(HWND hwnd, int pageX, int pageY, int pageW);
    void SetActiveTabControlsVisible(bool visible);
    void SwitchTab(int tabIndex, bool animate = true);
    void StartSidebarBarAnimation(int newTab, bool animate);
    void StepSidebarAnimation(double nowMs);
    void StepRightPaneAnimation(double nowMs);
    void SyncTimelineAnimationTarget(bool animate);
    void StepTimelineAnimation(double nowMs);
    void RefreshTimelineClockIfNeeded();
    bool CaptureRightPaneSnapshot();
    void FinishRightPaneTransition();

    int GetSidebarItemTopY(int tabIndex) const;
    void UpdateLabels();
    void UpdateAutoNdTargetDisplay();
    void ApplyAutoNdSliderTarget(int desiredEffective);
    void UpdateAutoNdUi();
    void UpdateTimelineUi();
    void CommitSolarCoordsFromInputs();
    void ExportTimelineProfile();
    void ImportTimelineProfile();
    void UpdatePowerSaveUi();
    void CommitPowerSaveFromControls(bool normalizeText = true);
    void RefreshAppRulesList();
    void RefreshRunningAppsDropdown();
    void HandleAppRuleProcSelectionChanged();
    void BeginEditAppRule(int index);
    void CancelEditAppRule(bool clearFields = true);
    void LoadSelectedAppRuleIntoEditor(int index);
    bool HasAppRuleProcInput() const;
    void UpdateAppRuleEditorControls();
    void CommitAppRuleFromEditor();
    void DeleteSelectedAppRule();
    HICON GetOrLoadAppRuleIcon(const AppRule& rule);
    void ClearAppRuleIconCache();
    void RefreshAutoNdLiveMeter();
    void SyncAutoNdLiveTimer();
    void PaintMainBackground(HWND hwnd, HDC hdc) const;
    void PaintSidebar(HWND sidebarHwnd, HDC hdc);
    void PaintRangeSlider(HWND sliderHwnd, HDC hdc);
    void PaintAutoNdSlider(HWND sliderHwnd, HDC hdc);
    void PaintTimelineChart(HWND chartHwnd, HDC hdc);
    void PaintAppRuleList(HWND listHwnd, HDC hdc);

    int RangeXToPercent(HWND sliderHwnd, int x) const;
    float RangePercentToX(int width, int percent) const;
    DragTarget HitTestRangeThumb(HWND sliderHwnd, int x, int y) const;
    float AutoNdAplToX(int width, double apl) const;
    int AutoNdXToApl(HWND sliderHwnd, int x) const;
    bool HitTestAutoNdThumb(HWND sliderHwnd, int x, int y) const;
    int HitTestTimelineNode(HWND chartHwnd, int x, int y) const;
    double TimelineYToOffset(HWND chartHwnd, int y) const;
    int HitTestSidebar(HWND sidebarHwnd, int y) const;

    void HandleMinSliderReleased(int candidateMin);
    void HandleResetDefaults();

    // 更新確認・ダウンロード制御（すべて手動操作時のみ・バックグラウンド実行）
    void StartUpdateCheck();
    void StartUpdateDownload();
    void StopWorkerThreads();
    void UpdateAboutUiState();

    int Scale(int logicalPx) const;

    HWND hwnd_ = nullptr;
    HINSTANCE hInstance_ = nullptr;
    UINT dpi_ = 96;

    // フォント・ブラシ・アイコンリソース
    HFONT uiFont_ = nullptr;
    HFONT boldFont_ = nullptr;
    HFONT helpFont_ = nullptr;
    HFONT titleFont_ = nullptr;
    HFONT linkFont_ = nullptr;
    HFONT fluentIconFont_ = nullptr;
    HBRUSH pageBgBrush_ = nullptr;
    COLORREF pageBgColor_ = RGB(250, 250, 250);
    HICON bigAppIcon_ = nullptr;

    // サイドバー & 角丸カード領域（UClock と完全同一のアニメーション状態）
    HWND sidebarHwnd_ = nullptr;
    RECT contentPaneRect_{};
    int activeTab_ = 0; // 0: 全般, 1: オート ND, 2: NDGlass について
    int sidebarHover_ = -1;
    bool navIndicatorInit_ = false;
    bool navAnimating_ = false;
    double navStartTop_ = 0.0;
    double navStartBottom_ = 0.0;
    double navTargetTop_ = 0.0;
    double navTargetBottom_ = 0.0;
    double navCurTop_ = 0.0;
    double navCurBottom_ = 0.0;
    double navAnimStartMs_ = 0.0;
    double navAnimDurationMs_ = 380.0;
    HBITMAP navBackBmp_ = nullptr;
    int navBackW_ = 0;
    int navBackH_ = 0;

    // 右ペイン切替フェード＆スライドアップ用オーバーレイ（UClock と完全同一）
    HWND paneFadeHwnd_ = nullptr;
    bool paneFading_ = false;
    double paneFadeStartMs_ = 0.0;
    BYTE paneFadeAlpha_ = 0;
    int paneSlideOffsetY_ = 0;
    HBITMAP paneSnapBmp_ = nullptr;
    int paneSnapW_ = 0;
    int paneSnapH_ = 0;
    HBITMAP paneBackBmp_ = nullptr;
    int paneBackW_ = 0;
    int paneBackH_ = 0;
    HBITMAP rangeBackBmp_ = nullptr;
    int rangeBackW_ = 0;
    int rangeBackH_ = 0;
    HBITMAP autoNdBackBmp_ = nullptr;
    int autoNdBackW_ = 0;
    int autoNdBackH_ = 0;
    HBITMAP timelineBackBmp_ = nullptr;
    int timelineBackW_ = 0;
    int timelineBackH_ = 0;
    HBITMAP appRuleListBackBmp_ = nullptr;
    int appRuleListBackW_ = 0;
    int appRuleListBackH_ = 0;

    // タブ 0: 全般
    std::vector<HWND> generalControls_;
    HWND grpRange_ = nullptr;
    HWND lblRangeValue_ = nullptr;
    HWND rangeSlider_ = nullptr;
    HWND lblRangeHint_ = nullptr;

    HWND grpBehavior_ = nullptr;
    HWND lblStepTitle_ = nullptr;
    HWND lblStepValue_ = nullptr;
    HWND sliderStep_ = nullptr;
    HWND chkSmooth_ = nullptr;
    HWND chkFullscreenBypass_ = nullptr;
    HWND chkAutoStart_ = nullptr;
    HWND grpStyle_ = nullptr;
    HWND lblTrayStyle_ = nullptr;
    HWND cmbTrayStyle_ = nullptr;

    // タブ 1: オート ND（自動調光・統合ライブスライダー・時間帯指定）
    std::vector<HWND> autoNdControls_;
    HWND grpAutoNdMain_ = nullptr;
    HWND chkAutoNdEnabled_ = nullptr;
    HWND chkAutoNdLearn_ = nullptr;
    HWND chkAutoNdLearnTime_ = nullptr;
    HWND chkAutoNdSlowBrighten_ = nullptr;
    HWND chkAutoNdSched_ = nullptr;
    HWND cmbAutoNdStart_ = nullptr;
    HWND lblAutoNdTilde_ = nullptr;
    HWND cmbAutoNdEnd_ = nullptr;

    HWND grpAutoNdLive_ = nullptr;
    HWND lblAutoNdCurrent_ = nullptr;
    HWND lblAutoNdTargetValue_ = nullptr;
    HWND autoNdSlider_ = nullptr;
    HWND lblAutoNdLiveStatus_ = nullptr;
    HWND btnAutoNdLearnNow_ = nullptr;
    HWND btnAutoNdResetLearn_ = nullptr;
    HWND lblAutoNdHint_ = nullptr;

    // タブ 2: タイムライン（24 時間 EQ 学習カーブ・季節追従・エクスポート／インポート）
    std::vector<HWND> timelineControls_;
    HWND grpTimelineChart_ = nullptr;
    HWND lblTimelineHeader_ = nullptr;
    HWND timelineChart_ = nullptr;
    HWND lblTimelineHint_ = nullptr;
    HWND grpTimelineSolar_ = nullptr;
    HWND chkTimelineSolar_ = nullptr;
    HWND lblTimelineSolarTimes_ = nullptr;
    HWND lblTimelineSolarCity_ = nullptr;
    HWND cmbTimelineSolarCity_ = nullptr;
    HWND lblTimelineSolarLat_ = nullptr;
    HWND edtTimelineSolarLat_ = nullptr;
    HWND lblTimelineSolarLon_ = nullptr;
    HWND edtTimelineSolarLon_ = nullptr;
    HWND grpTimelineSummary_ = nullptr;
    HWND lblTimelineStats_ = nullptr;
    HWND btnTimelineExport_ = nullptr;
    HWND btnTimelineImport_ = nullptr;
    HWND btnTimelineResetCurve_ = nullptr;

    // タブ 3: アプリ別ルール
    std::vector<HWND> appRuleControls_;
    HWND chkAppRulesEnabled_ = nullptr;
    HWND chkShowAppRuleInMenu_ = nullptr;
    HWND grpAppRuleList_ = nullptr;
    HWND listAppRules_ = nullptr;
    HWND grpAppRuleEdit_ = nullptr;
    HWND lblAppRuleProc_ = nullptr;
    HWND cmbAppRuleProc_ = nullptr;
    HWND lblAppRuleTitle_ = nullptr;
    HWND edtAppRuleTitle_ = nullptr;
    HWND lblAppRuleTrigger_ = nullptr;
    HWND cmbAppRuleTrigger_ = nullptr;
    HWND lblAppRuleAction_ = nullptr;
    HWND cmbAppRuleAction_ = nullptr;
    HWND cmbAppRuleBrightness_ = nullptr;
    HWND btnAppRuleSave_ = nullptr;
    HWND btnAppRuleDelete_ = nullptr;
    HWND lblAppRuleHint_ = nullptr;

    // タブ 4: 省エネ（無操作時の自動減光）
    std::vector<HWND> powerSaveControls_;
    HWND grpIdleDim_ = nullptr;
    HWND chkIdleDimEnabled_ = nullptr;
    HWND lblIdleDimTimeout_ = nullptr;
    HWND cmbIdleDimTimeout_ = nullptr;
    HWND lblIdleDimBrightness_ = nullptr;
    HWND edtIdleDimBrightness_ = nullptr;
    HWND udIdleDimBrightness_ = nullptr;
    HWND lblIdleDimPercent_ = nullptr;
    HWND chkIdleDimSkipAudio_ = nullptr;
    HWND lblIdleDimHint_ = nullptr;

    // タブ 5: NDGlass について（UClock と同一の 3 段構成）
    std::vector<HWND> aboutControls_;
    HWND picAboutIcon_ = nullptr;
    HWND lblAboutTitle_ = nullptr;
    HWND lblAboutVer_ = nullptr;
    HWND lblAboutDesc_ = nullptr;
    HWND lblLinkGitHub_ = nullptr;

    HWND grpUpdate_ = nullptr;
    HWND btnCheckUpdate_ = nullptr;
    HWND btnDownloadUpdate_ = nullptr;
    HWND btnOpenReleases_ = nullptr;
    HWND lblUpdateStatus_ = nullptr;

    HWND grpIniFile_ = nullptr;
    HWND btnOpenIni_ = nullptr;
    HWND lblIniHint_ = nullptr;

    // 下部共通バー
    HWND btnResetDefaults_ = nullptr;
    HWND btnClose_ = nullptr;
    HWND lblCopyright_ = nullptr;

    // 設定状態
    int confirmedMin_ = 20;
    int displayMin_ = 20;
    int currentMax_ = 100;
    int currentStep_ = 5;
    bool currentSmooth_ = true;
    bool currentFullscreenBypass_ = false;
    bool currentAutoStart_ = false;
    TrayIconStyle currentTrayStyle_ = TrayIconStyle::Original;
    bool currentAppRulesEnabled_ = true;
    bool currentShowAppRuleInMenu_ = true;
    std::vector<AppRule> currentAppRules_;
    AutoNdSettings currentAutoNd_;
    IdleDimSettings currentIdleDim_;
    double liveAutoNdApl_ = 0.0;
    bool liveAutoNdHasSample_ = false;
    AutoNdLiveState liveAutoNdState_ = AutoNdLiveState::Disabled;
    std::wstring lastLiveCurrentText_;
    std::wstring lastLiveTargetText_;
    std::wstring lastLiveStatusText_;
    double lastLiveRenderedApl_ = -1.0;
    int lastLiveRenderedTarget_ = -1;
    bool lastLiveRenderedHasSample_ = false;
    bool autoNdLiveTimerActive_ = false;
    bool timelineClockTimerActive_ = false;
    bool suppressControlEvents_ = false;

    DragTarget dragTarget_ = DragTarget::None;
    DragTarget hoverTarget_ = DragTarget::None;
    bool autoNdDragging_ = false;
    bool autoNdHoverThumb_ = false;
    int autoNdDragOrigTarget_ = kDefaultAutoNdTargetApl;
    std::array<double, kAutoNdTimeSlotCount> autoNdDragOrigOffsets_{};
    int timelineDragSlot_ = -1;
    int timelineHoverSlot_ = -1;
    double timelineDragOrigOffset_ = 0.0;
    bool timelineMouseTracking_ = false;
    struct TimelineVisualState {
        double targetApl = static_cast<double>(kDefaultAutoNdTargetApl);
        std::array<double, kAutoNdTimeSlotCount> timeOffsets{};
        double sunriseMin = 360.0;
        double noonMin = 720.0;
        double sunsetMin = 1080.0;
        double solarAlpha = 0.0;
        double nowMin = 0.0;
        bool learnTimeOfDay = true;
        bool scheduleEnabled = false;
        int startMinutes = kDefaultAutoNdStartMinutes;
        int endMinutes = kDefaultAutoNdEndMinutes;
    };
    bool timelineAnimInit_ = false;
    bool timelineAnimating_ = false;
    TimelineVisualState timelineAnimStart_{};
    TimelineVisualState timelineAnimCur_{};
    TimelineVisualState timelineAnimTarget_{};
    double timelineAnimStartMs_ = 0.0;
    double timelineAnimDurationMs_ = 280.0;
    int64_t lastTimelineClockKey_ = -1;
    int appRuleSelectedIndex_ = -1;
    int appRuleHoverIndex_ = -1;
    int appRuleEditingIndex_ = -1;
    bool appRuleHoverEditIcon_ = false;
    int appRuleScrollOffset_ = 0;
    bool appRuleScrollHovered_ = false;
    bool appRuleScrollDragging_ = false;
    float appRuleScrollDragGrabY_ = 0.0f;
    bool appRuleMouseTracking_ = false;
    std::unordered_map<std::wstring, HICON> appRuleIconCache_;
    std::unordered_map<std::wstring, std::wstring> runningAppPathMap_;
    std::vector<RunningAppEntry> runningAppsCache_;
    std::wstring pendingEditAppId_;
    bool sidebarMouseTracking_ = false;
    bool rangeMouseTracking_ = false;
    bool autoNdMouseTracking_ = false;

    bool confirmInProgress_ = false;
    HWND activeConfirmHwnd_ = nullptr;

    // 更新確認・ダウンロード状態
    bool checkingUpdate_ = false;
    bool downloadingUpdate_ = false;
    UpdateCheckResult lastUpdateResult_;
    std::wstring lastDownloadSavedPath_;
    UpdateCancelContext updateCancel_;
    std::mutex workerMutex_;
    std::thread checkThread_;
    std::thread downloadThread_;
    std::wstring pendingDownloadError_;
    int pendingDownloadPercent_ = 0;
    uint64_t pendingDownloadReceived_ = 0;
    uint64_t pendingDownloadTotal_ = 0;

    SettingsCallbacks callbacks_;
};

} // namespace ndglass
