#pragma once

#include "auto_nd.h"
#include "dimmer.h"

#include <string>

// 設定ファイル (INI) の永続化・レジストリ不使用のスタートアップ管理 (shell:startup)・テーマ読み取り

namespace ndglass {

enum class TrayIconStyle {
    Original = 0, // オリジナル（光学レンズ＋シアンゲージ）
    System = 1,   // システム（Windows タスクバーのテーマに連動したモノクロ）
    Light = 2,    // ライト（ライトテーマ向けの黒系モノクロ）
    Dark = 3,     // ダーク（ダークテーマ向けの白系モノクロ）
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
    AutoNdSettings autoNd;
};

// 自身の実行ファイル (.exe) のフルパスを取得する
std::wstring GetExecutablePath();

// 設定ファイル (NDGlass.ini) の保存先パスを取得する
std::wstring GetConfigFilePath();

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
