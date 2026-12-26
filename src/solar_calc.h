#pragma once

#include <windows.h>

#include <cstddef>

// 外部通信・位置情報 API を一切使わず、日付と緯度・経度から当日の日の出・日の入りを算出するモジュール（NOAA 計算式）

namespace ndglass {

struct SolarCityPreset {
    const wchar_t* name;
    double latitudeDeg;
    double longitudeDeg;
};

constexpr int kSolarPresetCount = 8;      // 日本の主要都市プリセット数
constexpr int kSolarPresetCustom = 8;     // カスタム緯度・経度インデックス
constexpr int kDefaultSolarPresetIndex = 2; // 既定: 東京
constexpr double kDefaultSolarLatitude = 35.681;
constexpr double kDefaultSolarLongitude = 139.767;
constexpr double kMinSolarLatitude = -66.0;
constexpr double kMaxSolarLatitude = 66.0;
constexpr double kMinSolarLongitude = -180.0;
constexpr double kMaxSolarLongitude = 180.0;

// 日本の主要都市プリセット一覧を取得する
const SolarCityPreset* GetSolarCityPresets();

// プリセットインデックスとカスタム緯度・経度から有効な座標を解決する
void ResolveSolarCoordinates(
    int presetIndex,
    double customLatitude,
    double customLongitude,
    double& outLatitude,
    double& outLongitude
);

struct SolarTimes {
    bool valid = false;
    int sunriseMinutes = 360;    // 00:00 からの経過分（例: 06:49 -> 409）
    int solarNoonMinutes = 720;  // 南中時刻（分）
    int sunsetMinutes = 1080;    // 日の入り時刻（分、例: 16:33 -> 993）
};

// 指定されたローカル日付・タイムゾーンオフセット（UTC からの分数、日本は +540）で日の出・日の入りを計算する
SolarTimes ComputeSolarTimesForDate(
    int year,
    int month,
    int day,
    double latitudeDeg,
    double longitudeDeg,
    int tzOffsetMinutes
);

// 当日のローカル日付・タイムゾーンにおける日の出・日の入りを計算する（軽量キャッシュ付き）
SolarTimes ComputeTodaySolarTimes(double latitudeDeg, double longitudeDeg);

// 実時刻（0..1440 分）を、春分・秋分基準（日の出 06:00 / 南中 12:00 / 日の入り 18:00）へ滑らかに写像する
double MapRealMinuteToEquinoxMinute(double realMinute, const SolarTimes& solar);

// 春分・秋分基準時刻（0..1440 分）を、当日の実時刻（0..1440 分）へ逆写像する
double MapEquinoxMinuteToRealMinute(double equinoxMinute, const SolarTimes& solar);

} // namespace ndglass
