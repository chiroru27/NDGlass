#pragma once

#include "auto_nd.h"
#include "dimmer.h"

#include <string>
#include <vector>

// 設定ファイル (INI) の永続化・レジストリ不使用のスタートアップ管理 (shell:startup)・テーマ読み取り

namespace ndglass {

enum class TrayIconStyle {
    Original = 0, // オリジナル（光学レンズ＋シアンゲージ）
    System = 1,   // システム（Windows タスクバーのテーマに連動したモノクロ）
    Light = 2,    // ライト（ライトテーマ向けの黒系モノクロ）
    Dark = 3,     // ダーク（ダークテーマ向けの白系モノクロ）
};

enum class AppRuleTrigger {
    ForegroundMaximized = 0, // 前面＋最大化（フルスクリーン含む）
    ForegroundAlways = 1,    // 前面にあるとき
};

enum class AppRuleAction {
    Bypass100 = 0,       // 一時解除（100%）
    FixedBrightness = 1, // 指定の明るさ（10% ～ 100%）
};

constexpr size_t kMaxAppRules = 64;
constexpr int kMinAppRuleBrightnessPercent = 10;

constexpr int kDefaultIdleDimTimeoutMinutes = 5;
constexpr int kDefaultIdleDimTargetPercent = 30;
constexpr int kMinIdleDimTimeoutMinutes = 1;
constexpr int kMaxIdleDimTimeoutMinutes = 60;
constexpr int kMinIdleDimTargetPercent = 1;
constexpr int kMaxIdleDimTargetPercent = 50;

struct IdleDimSettings {
    bool enabled = false;
    int timeoutMinutes = kDefaultIdleDimTimeoutMinutes; // 無操作開始までの分数 (1..60)
    int targetPercent = kDefaultIdleDimTargetPercent;   // 省エネ時の目標明るさ (1..50%)
    bool skipWhenAudioPlaying = true;                   // 音声再生中は暗くしない
};

struct AppRule {
    std::wstring processName; // 小文字正規化済みの実行ファイル名（例: chrome.exe, msedge.exe）
    std::wstring appId;       // PWA / Store アプリ識別用の小文字 AppUserModelID（通常アプリは空）
    std::wstring displayName; // 一覧・トレイに表示する任意の名前（空なら processName を表示）
    std::wstring exePath;     // アイコン表示用の実行ファイルフルパス（任意・空可）
    AppRuleTrigger trigger = AppRuleTrigger::ForegroundMaximized;
    AppRuleAction action = AppRuleAction::Bypass100;
    int brightnessPercent = 100;
    bool enabled = true;
};

struct AppConfig {
    int gainPercent = kHardMaxGainPercent;
    bool enabled = true;
    int lastNonFullGainPercent = kDefaultToggleGainPercent;
    int minGainPercent = kDefaultMinGainPercent;
    int maxGainPercent = kDefaultMaxGainPercent;
    int stepPercent = kDefaultStepPercent;
    bool smoothTransition = true;
    bool fullscreenBypass = false;
    TrayIconStyle trayIconStyle = TrayIconStyle::Original;
    bool appRulesEnabled = true;
    bool showAppRuleInContextMenu = true;
    std::vector<AppRule> appRules;
    AutoNdSettings autoNd;
    IdleDimSettings idleDim;
};

// プロセス名（またはパス）を小文字の実行ファイル名へ正規化する（不正文字・区切り文字を除去）
std::wstring NormalizeAppRuleProcessName(const std::wstring& raw);

// 表示名を正規化する（前後空白・区切り文字・不可視制御文字を除去）
std::wstring SanitizeAppRuleDisplayName(const std::wstring& raw);

// AppUserModelID を小文字正規化する（区切り文字・制御文字を除去）
std::wstring NormalizeAppRuleAppId(const std::wstring& raw);

// 対象ウィンドウ情報に一致するアプリ別ルールを検索する（AppUserModelID 優先・未一致時は nullptr）
const AppRule* FindMatchingAppRule(
    const std::vector<AppRule>& rules,
    bool appRulesEnabled,
    const std::wstring& processNameLower,
    const std::wstring& appIdLower,
    bool isMaximizedOrFullscreen
);

// 自身の実行ファイル (.exe) のフルパスを取得する
std::wstring GetExecutablePath();

// 設定ファイル (NDGlass.ini) の保存先パスを取得する
std::wstring GetConfigFilePath();

// 指定パスの INI から設定を読み込む（未作成や異常値は安全な範囲へ補正）
AppConfig LoadConfigFromPath(const std::wstring& path);

// 指定パスの INI へ設定を保存する（安全な範囲へ補正して即時書き込み）
bool SaveConfigToPath(const std::wstring& path, const AppConfig& config);

// INI から設定を読み込む（未作成や異常値は安全な範囲へ補正）
AppConfig LoadConfig();

// INI へ設定を保存する（forceWrite=false かつ前回保存値と完全一致かつファイル存在時は書き込みをスキップ）
bool SaveConfig(const AppConfig& config, bool forceWrite = false);

// Windows 起動時の自動起動 (shell:startup の NDGlass.lnk) の登録状態を取得する（レジストリ不使用）
bool IsAutoStartEnabled();

// Windows 起動時の自動起動 (shell:startup の NDGlass.lnk) を登録・解除する（レジストリ不使用）
bool SetAutoStartEnabled(bool enable);

// Windows のアプリテーマがダークモードかを読み取り専用で判定する (AppsUseLightTheme)
bool IsSystemDarkMode();

// Windows のタスクバー／システム UI がダークモードかを読み取り専用で判定する (SystemUsesLightTheme)
bool IsSystemTaskbarDarkMode();

} // namespace ndglass
