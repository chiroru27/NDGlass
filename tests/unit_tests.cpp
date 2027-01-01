#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include "auto_nd.h"
#include "config.h"
#include "dimmer.h"
#include "fluent_menu.h"
#include "solar_calc.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>
#include <string>
#include <vector>

// auto_nd.cpp が参照するライブ Peek 状態のテスト用スタブ（GUI 依存を持たないため固定 false）
namespace ndglass {
bool IsFluentLivePeekActive() {
    return false;
}
} // namespace ndglass

namespace {

using namespace ndglass;

struct SuiteCounters {
    int checks = 0;
    int failures = 0;
};

SuiteCounters g_suite{};
int g_totalSuites = 0;
int g_failedSuites = 0;
int g_totalChecks = 0;

void RecordFailure(const char* expr, const char* file, int line, const std::string& detail = {}) {
    ++g_suite.failures;
    if (detail.empty()) {
        std::printf("  [FAIL] %s:%d: %s\n", file, line, expr);
    } else {
        std::printf("  [FAIL] %s:%d: %s (%s)\n", file, line, expr, detail.c_str());
    }
}

#define CHECK(expr)                                                   \
    do {                                                              \
        ++g_suite.checks;                                             \
        if (!(expr)) {                                                \
            RecordFailure(#expr, __FILE__, __LINE__);                 \
        }                                                             \
    } while (false)

#define CHECK_EQ(actual, expected)                                    \
    do {                                                              \
        ++g_suite.checks;                                             \
        const auto _a = (actual);                                     \
        const auto _e = (expected);                                   \
        if (!(_a == _e)) {                                            \
            RecordFailure(#actual " == " #expected, __FILE__, __LINE__); \
        }                                                             \
    } while (false)

#define CHECK_NEAR(actual, expected, eps)                             \
    do {                                                              \
        ++g_suite.checks;                                             \
        const double _a = static_cast<double>(actual);                \
        const double _e = static_cast<double>(expected);              \
        if (!std::isfinite(_a) || std::fabs(_a - _e) > (eps)) {       \
            char _buf[128]{};                                         \
            std::snprintf(_buf, sizeof(_buf), "actual=%.4f expected=%.4f eps=%.4f", _a, _e, static_cast<double>(eps)); \
            RecordFailure(#actual " ~= " #expected, __FILE__, __LINE__, _buf); \
        }                                                             \
    } while (false)

// テスト終了時に一時 INI ファイルを必ず削除する RAII ガード
class TempIniFile {
public:
    explicit TempIniFile(const wchar_t* tag) {
        wchar_t tempDir[MAX_PATH]{};
        GetTempPathW(ARRAYSIZE(tempDir), tempDir);
        wchar_t pathBuf[MAX_PATH]{};
        static int seq = 0;
        ++seq;
        std::swprintf(
            pathBuf,
            ARRAYSIZE(pathBuf),
            L"%sNDGlassTest_%lu_%d_%s.ini",
            tempDir,
            static_cast<unsigned long>(GetCurrentProcessId()),
            seq,
            tag
        );
        path_ = pathBuf;
        DeleteFileW(path_.c_str());
    }

    ~TempIniFile() {
        if (!path_.empty()) {
            DeleteFileW(path_.c_str());
        }
    }

    const std::wstring& Path() const { return path_; }

    bool WriteRawUtf16(const std::wstring& content) const {
        HANDLE h = CreateFileW(
            path_.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr
        );
        if (h == INVALID_HANDLE_VALUE) {
            return false;
        }
        // GetPrivateProfile* で UTF-16LE を正しく解釈させるため BOM を先頭に付与
        const wchar_t bom = 0xFEFF;
        DWORD written = 0;
        bool ok = (WriteFile(h, &bom, sizeof(bom), &written, nullptr) != FALSE);
        if (ok && !content.empty()) {
            const DWORD bytes = static_cast<DWORD>(content.size() * sizeof(wchar_t));
            ok = (WriteFile(h, content.data(), bytes, &written, nullptr) != FALSE);
        }
        CloseHandle(h);
        return ok;
    }

private:
    std::wstring path_;
};

// AppConfig の安全性不変条件を丸ごと検証するヘルパー
void VerifyConfigInvariants(const AppConfig& cfg) {
    CHECK(cfg.minGainPercent >= kHardMinGainPercent);
    CHECK(cfg.minGainPercent <= kMaxAllowedMinGainPercent);
    CHECK(cfg.maxGainPercent >= kMinAllowedMaxGainPercent);
    CHECK(cfg.maxGainPercent <= kHardMaxGainPercent);
    CHECK(cfg.minGainPercent < cfg.maxGainPercent);
    CHECK(cfg.gainPercent >= cfg.minGainPercent);
    CHECK(cfg.gainPercent <= kHardMaxGainPercent);
    CHECK(cfg.lastNonFullGainPercent >= cfg.minGainPercent);
    CHECK(cfg.lastNonFullGainPercent <= ComputeMaxToggleGainPercent(cfg.minGainPercent, cfg.maxGainPercent));
    CHECK(cfg.stepPercent >= 1 && cfg.stepPercent <= 25);
    CHECK(cfg.appRules.size() <= kMaxAppRules);
    for (const auto& r : cfg.appRules) {
        CHECK(!r.processName.empty());
        CHECK(r.brightnessPercent >= kMinAppRuleBrightnessPercent && r.brightnessPercent <= kHardMaxGainPercent);
    }
    CHECK(cfg.autoNd.targetApl >= kMinAutoNdTargetApl && cfg.autoNd.targetApl <= kMaxAutoNdTargetApl);
    CHECK(cfg.autoNd.learnedCount >= 0);
    for (double off : cfg.autoNd.timeOffsets) {
        CHECK(std::isfinite(off));
        CHECK(off >= -kMaxAutoNdTimeOffset && off <= kMaxAutoNdTimeOffset);
    }
    CHECK(cfg.autoNd.startMinutes >= 0 && cfg.autoNd.startMinutes <= 1410);
    CHECK(cfg.autoNd.endMinutes >= 0 && cfg.autoNd.endMinutes <= 1410);
    CHECK(cfg.autoNd.solarPresetIndex >= 0 && cfg.autoNd.solarPresetIndex <= kSolarPresetCustom);
    CHECK(std::isfinite(cfg.autoNd.solarLatitude));
    CHECK(cfg.autoNd.solarLatitude >= kMinSolarLatitude && cfg.autoNd.solarLatitude <= kMaxSolarLatitude);
    CHECK(std::isfinite(cfg.autoNd.solarLongitude));
    CHECK(cfg.autoNd.solarLongitude >= kMinSolarLongitude && cfg.autoNd.solarLongitude <= kMaxSolarLongitude);
    CHECK(cfg.idleDim.timeoutMinutes >= kMinIdleDimTimeoutMinutes && cfg.idleDim.timeoutMinutes <= kMaxIdleDimTimeoutMinutes);
    CHECK(cfg.idleDim.targetPercent >= kMinIdleDimTargetPercent && cfg.idleDim.targetPercent <= kMaxIdleDimTargetPercent);
}

// ============================================================================
// 【機能 1】全般・減光エンジン ＆ 安全設計
// ============================================================================
void TestFeature1_GeneralDimmerAndSafety() {
    // Initialize() を呼ばないことで実モニターへ一切触れず純粋に状態機械と安全境界を検証する
    Dimmer dimmer;

    // 1. 下限・上限の正規化と絶対下限 1%（0% 禁止）
    dimmer.ApplyState(0, true, 0, -50, 5, true, false);
    CHECK_EQ(dimmer.GetMinGainPercent(), kHardMinGainPercent);
    CHECK_EQ(dimmer.GetMaxGainPercent(), kMinAllowedMaxGainPercent);
    CHECK_EQ(dimmer.GetGainPercent(), kHardMinGainPercent);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), kHardMinGainPercent);

    // min >= max の矛盾指定でも必ず min < max へ正規化されること
    dimmer.SetLimits(95, 20, true);
    CHECK(dimmer.GetMinGainPercent() < dimmer.GetMaxGainPercent());
    CHECK_EQ(dimmer.GetMinGainPercent(), 19);
    CHECK_EQ(dimmer.GetMaxGainPercent(), 20);

    // 2. 通常ホイール (5%) と Shift 微調整 (1%)
    dimmer.ApplyState(70, true, 70, 20, 100, true, false);
    dimmer.AdjustBySteps(-1, 5);
    CHECK_EQ(dimmer.GetGainPercent(), 65);
    dimmer.AdjustBySteps(-1, 1); // Shift + 下スクロール
    CHECK_EQ(dimmer.GetGainPercent(), 64);
    dimmer.AdjustBySteps(1, 1);  // Shift + 上スクロール
    CHECK_EQ(dimmer.GetGainPercent(), 65);

    // 下限以下には下がらず、上限以上には上がらないこと
    dimmer.AdjustBySteps(-50, 5);
    CHECK_EQ(dimmer.GetGainPercent(), 20);
    dimmer.AdjustBySteps(50, 5);
    CHECK_EQ(dimmer.GetGainPercent(), 100);

    // 上限 < 100% の状態で 100% から下スクロールすると自然に上限以下へ入ること
    dimmer.ApplyState(100, true, 60, 20, 80, true, false);
    dimmer.AdjustBySteps(-1, 5);
    CHECK_EQ(dimmer.GetGainPercent(), 80);

    // 3. 左クリックトグルの記憶・復帰と ComputeMaxToggleGainPercent
    CHECK_EQ(ComputeMaxToggleGainPercent(20, 100), 95);
    CHECK_EQ(ComputeMaxToggleGainPercent(20, 80), 80);
    CHECK_EQ(ComputeMaxToggleGainPercent(95, 100), 95);

    dimmer.ApplyState(55, true, 55, 20, 100, true, false);
    dimmer.ToggleEnabled(); // 減光中 -> 一時 OFF (100%)
    CHECK(!dimmer.IsEnabled());
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 100);
    CHECK_EQ(dimmer.GetLastNonFullGainPercent(), 55);

    // 一時 OFF 中の上スクロールは 100% のまま維持されること
    dimmer.AdjustBySteps(1, 5);
    CHECK(!dimmer.IsEnabled());
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 100);

    // 再度トグルすると記憶していた 55% へ復帰すること
    dimmer.ToggleEnabled();
    CHECK(dimmer.IsEnabled());
    CHECK_EQ(dimmer.GetGainPercent(), 55);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 55);

    // 4. 緊急解除 Reset() は上限設定や一時上書きを無視して無条件 100% へ戻すこと
    dimmer.ApplyState(40, true, 40, 20, 80, true, false);
    dimmer.SetAppRuleOverride(30);
    dimmer.SetIdleDim(5);
    dimmer.SetTemporaryBypass(false);
    dimmer.Reset(false);
    CHECK(dimmer.IsEnabled());
    CHECK(!dimmer.IsTemporaryBypassed());
    CHECK(!dimmer.IsAppRuleOverridden());
    CHECK(!dimmer.IsIdleDimmed());
    CHECK_EQ(dimmer.GetGainPercent(), 100);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 100);
    CHECK_EQ(dimmer.GetLastNonFullGainPercent(), 40);

    // 5. ランダム操作列ファジング（2,000 ステップで安全不変条件を常時検証）
    std::mt19937 rng(20261226);
    std::uniform_int_distribution<int> opDist(0, 9);
    std::uniform_int_distribution<int> valDist(-50, 150);
    std::uniform_int_distribution<int> stepDist(-10, 10);
    for (int i = 0; i < 2000; ++i) {
        switch (opDist(rng)) {
            case 0: dimmer.SetGainPercent(valDist(rng), false); break;
            case 1: dimmer.AdjustBySteps(stepDist(rng), (i % 2 == 0) ? 5 : 1); break;
            case 2: dimmer.ToggleEnabled(); break;
            case 3: dimmer.SetLimits(valDist(rng), valDist(rng), (i % 2 == 0)); break;
            case 4: dimmer.SetTemporaryBypass((i % 2) == 0); break;
            case 5: dimmer.SetAppRuleOverride(valDist(rng)); break;
            case 6: dimmer.ClearAppRuleOverride(); break;
            case 7: dimmer.SetIdleDim(valDist(rng)); break;
            case 8: dimmer.ClearIdleDim(); break;
            case 9: dimmer.Reset(false); break;
            default: break;
        }
        CHECK(dimmer.GetMinGainPercent() >= kHardMinGainPercent);
        CHECK(dimmer.GetMaxGainPercent() <= kHardMaxGainPercent);
        CHECK(dimmer.GetMinGainPercent() < dimmer.GetMaxGainPercent());
        const int eff = dimmer.GetEffectiveGainPercent();
        CHECK(eff >= kHardMinGainPercent && eff <= kHardMaxGainPercent);
    }
}

// ============================================================================
// 【機能 2】オート ND（実効光量・しきい値・スケジュール・コントローラ状態）
// ============================================================================
void TestFeature2_AutoNdCore() {
    // 1. 実効画面光量 ComputeEffectiveAutoNdApl
    CHECK_NEAR(ComputeEffectiveAutoNdApl(100.0, 100), 100.0, 1e-6);
    CHECK_NEAR(ComputeEffectiveAutoNdApl(80.0, 50), 40.0, 1e-6);
    CHECK_NEAR(ComputeEffectiveAutoNdApl(80.0, 0), 0.0, 1e-6);
    CHECK_NEAR(ComputeEffectiveAutoNdApl(120.0, 120), 100.0, 1e-6);
    CHECK_NEAR(ComputeEffectiveAutoNdApl(-10.0, 50), 0.0, 1e-6);

    // 2. 超過しきい値 ComputeAutoNdOverThreshold
    CHECK_NEAR(ComputeAutoNdOverThreshold(65), 67.5, 1e-6);
    CHECK_NEAR(ComputeAutoNdOverThreshold(95), 97.5, 1e-6);
    CHECK_NEAR(ComputeAutoNdOverThreshold(96), 98.0, 1e-6);

    // 3. スケジュール判定（全 1,440 分総当たり）
    AutoNdSettings s{};
    // 3-a: スケジュール OFF は 24 時間すべて有効
    s.scheduleEnabled = false;
    s.startMinutes = 19 * 60;
    s.endMinutes = 7 * 60;
    for (int m = 0; m < 1440; ++m) {
        CHECK(IsMinuteWithinAutoNdSchedule(s, m));
    }

    // 3-b: 日またぎ夜間帯 (19:00 〜 07:00)
    s.scheduleEnabled = true;
    s.startMinutes = 19 * 60;
    s.endMinutes = 7 * 60;
    for (int m = 0; m < 1440; ++m) {
        const bool expected = (m >= 19 * 60) || (m < 7 * 60);
        CHECK_EQ(IsMinuteWithinAutoNdSchedule(s, m), expected);
    }

    // 3-c: 日中帯 (09:00 〜 17:30)
    s.startMinutes = 9 * 60;
    s.endMinutes = 17 * 60 + 30;
    for (int m = 0; m < 1440; ++m) {
        const bool expected = (m >= 9 * 60) && (m < 17 * 60 + 30);
        CHECK_EQ(IsMinuteWithinAutoNdSchedule(s, m), expected);
    }

    // 3-d: 開始 == 終了は 24 時間常時有効
    s.startMinutes = 12 * 60;
    s.endMinutes = 12 * 60;
    for (int m = 0; m < 1440; ++m) {
        CHECK(IsMinuteWithinAutoNdSchedule(s, m));
    }

    // 3-e: 負数や 1440 以上のラップ正規化
    s.startMinutes = 19 * 60;
    s.endMinutes = 7 * 60;
    CHECK(IsMinuteWithinAutoNdSchedule(s, -60));   // 23:00 相当 -> 有効
    CHECK(!IsMinuteWithinAutoNdSchedule(s, 1440 + 12 * 60)); // 12:00 相当 -> 無効

    // 4. AutoNdController の状態遷移（WGC 非起動）
    AutoNdController ctrl;
    AutoNdSettings cs{};
    cs.enabled = true;
    cs.scheduleEnabled = false;
    cs.targetApl = 58;
    cs.learnedCount = 42;
    cs.timeOffsets = { -10.0, -5.0, 0.0, 5.0, 10.0, 8.0, 2.0, -6.0 };
    ctrl.ApplySettings(cs);
    CHECK(ctrl.IsActivelyRunning());
    CHECK(!ctrl.IsEmergencyPaused());

    // 緊急解除で自動調光が一時停止し、手動減光で再開許可されること
    ctrl.NotifyEmergencyReset();
    CHECK(ctrl.IsEmergencyPaused());
    ctrl.NotifyManualAdjustment(100, 100); // 変化なしでは解除されない
    CHECK(ctrl.IsEmergencyPaused());
    ctrl.NotifyManualAdjustment(100, 75);  // 減光操作で解除される
    CHECK(!ctrl.IsEmergencyPaused());

    // トグル復帰でも緊急解除が解けること
    ctrl.NotifyEmergencyReset();
    CHECK(ctrl.IsEmergencyPaused());
    ctrl.NotifyResumeFromManualToggle(false); // OFF トグルでは維持
    CHECK(ctrl.IsEmergencyPaused());
    ctrl.NotifyResumeFromManualToggle(true);  // ON トグルで解除
    CHECK(!ctrl.IsEmergencyPaused());

    // 学習リセットで既定値・0 回・オフセット全 0 へ戻ること
    ctrl.ResetLearning();
    CHECK_EQ(ctrl.GetSettings().targetApl, kDefaultAutoNdTargetApl);
    CHECK_EQ(ctrl.GetSettings().learnedCount, 0);
    for (double off : ctrl.GetSettings().timeOffsets) {
        CHECK_NEAR(off, 0.0, 1e-6);
    }

    // OFF 設定で非アクティブになること
    cs.enabled = false;
    ctrl.ApplySettings(cs);
    CHECK(!ctrl.IsActivelyRunning());
    ctrl.Shutdown();
}

// ============================================================================
// 【機能 3】光量タイムライン ＆ 日の出・日の入り連動
// ============================================================================
void TestFeature3_TimelineAndSolar() {
    const SolarCityPreset* presets = GetSolarCityPresets();
    CHECK(presets != nullptr);

    // 1. 東京の季節ごとの日の出・日の入り妥当性（JST = UTC+540）
    const SolarTimes tokyoWinter = ComputeSolarTimesForDate(2026, 12, 22, 35.681, 139.767, 540);
    const SolarTimes tokyoSummer = ComputeSolarTimesForDate(2026, 6, 21, 35.681, 139.767, 540);
    const SolarTimes tokyoEquinox = ComputeSolarTimesForDate(2026, 3, 20, 35.681, 139.767, 540);
    CHECK(tokyoWinter.valid && tokyoSummer.valid && tokyoEquinox.valid);

    // 東京の冬至: 日の出 06:40〜06:55 (400..415), 日の入り 16:25〜16:40 (985..1000)
    CHECK(tokyoWinter.sunriseMinutes >= 400 && tokyoWinter.sunriseMinutes <= 415);
    CHECK(tokyoWinter.sunsetMinutes >= 985 && tokyoWinter.sunsetMinutes <= 1000);
    // 東京の夏至: 日の出 04:20〜04:35 (260..275), 日の入り 18:55〜19:10 (1135..1150)
    CHECK(tokyoSummer.sunriseMinutes >= 260 && tokyoSummer.sunriseMinutes <= 275);
    CHECK(tokyoSummer.sunsetMinutes >= 1135 && tokyoSummer.sunsetMinutes <= 1150);
    // 夏至は冬至より昼の時間が 4 時間以上長い
    const int winterDayLen = tokyoWinter.sunsetMinutes - tokyoWinter.sunriseMinutes;
    const int summerDayLen = tokyoSummer.sunsetMinutes - tokyoSummer.sunriseMinutes;
    CHECK(summerDayLen - winterDayLen >= 240);

    // 2. 日本主要 8 都市 × 平年 365 日（2026）＆ うるう年 366 日（2024）総当たり
    constexpr int kDaysPerMonth[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    for (int year : { 2024, 2026 }) {
        const bool leap = (year % 4 == 0);
        for (int p = 0; p < kSolarPresetCount; ++p) {
            for (int m = 1; m <= 12; ++m) {
                const int days = (m == 2 && leap) ? 29 : kDaysPerMonth[m - 1];
                for (int d = 1; d <= days; ++d) {
                    const SolarTimes st = ComputeSolarTimesForDate(
                        year, m, d, presets[p].latitudeDeg, presets[p].longitudeDeg, 540
                    );
                    CHECK(st.valid);
                    CHECK(st.sunriseMinutes > 180 && st.sunriseMinutes < st.solarNoonMinutes);
                    CHECK(st.solarNoonMinutes < st.sunsetMinutes && st.sunsetMinutes < 1320);
                }
            }
        }
    }

    // 3. 座標解決のプリセット・カスタム・NaN クランプ
    double lat = 0.0;
    double lon = 0.0;
    ResolveSolarCoordinates(2, 0.0, 0.0, lat, lon); // 東京
    CHECK_NEAR(lat, presets[2].latitudeDeg, 1e-6);
    CHECK_NEAR(lon, presets[2].longitudeDeg, 1e-6);
    ResolveSolarCoordinates(kSolarPresetCustom, 999.0, -999.0, lat, lon);
    CHECK_NEAR(lat, kMaxSolarLatitude, 1e-6);
    CHECK_NEAR(lon, kMinSolarLongitude, 1e-6);
    ResolveSolarCoordinates(kSolarPresetCustom, std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), lat, lon);
    CHECK_NEAR(lat, kDefaultSolarLatitude, 1e-6);
    CHECK_NEAR(lon, kDefaultSolarLongitude, 1e-6);

    // 4. 実時刻 ⇔ 春分秋分基準時刻の往復写像（全 1,440 分総当たり）
    for (const SolarTimes& st : { tokyoWinter, tokyoSummer, tokyoEquinox }) {
        // 基準点（日の出=360, 南中=720, 日の入り=1080）の厳密一致
        CHECK_NEAR(MapRealMinuteToEquinoxMinute(static_cast<double>(st.sunriseMinutes), st), 360.0, 1e-4);
        CHECK_NEAR(MapRealMinuteToEquinoxMinute(static_cast<double>(st.solarNoonMinutes), st), 720.0, 1e-4);
        CHECK_NEAR(MapRealMinuteToEquinoxMinute(static_cast<double>(st.sunsetMinutes), st), 1080.0, 1e-4);
        for (int m = 0; m < 1440; ++m) {
            const double eq = MapRealMinuteToEquinoxMinute(static_cast<double>(m), st);
            CHECK(std::isfinite(eq) && eq >= 0.0 && eq < 1440.0);
            const double back = MapEquinoxMinuteToRealMinute(eq, st);
            double diff = std::fabs(back - static_cast<double>(m));
            if (diff > 720.0) {
                diff = 1440.0 - diff;
            }
            CHECK(diff < 1e-3);
        }
    }

    // 5. 8 区分コサイン補間の連続性・周期性・範囲保証
    AutoNdSettings ts{};
    ts.targetApl = 50;
    ts.learnTimeOfDay = true;
    ts.seasonalSolarEnabled = false;
    ts.timeOffsets = { -20.0, -10.0, 0.0, 15.0, 20.0, 12.0, -5.0, -18.0 };

    // 各 3 時間スロットちょうどで設定値と一致すること
    for (int slot = 0; slot < kAutoNdTimeSlotCount; ++slot) {
        CHECK_NEAR(ComputeAutoNdTimeOffsetAtMinute(ts, slot * 180), ts.timeOffsets[static_cast<size_t>(slot)], 1e-6);
    }

    // 全 1,440 分で連続かつ [-25, +25] 内に収まること
    double prev = ComputeAutoNdTimeOffsetAtMinute(ts, 1439);
    for (int m = 0; m < 1440; ++m) {
        const double cur = ComputeAutoNdTimeOffsetAtMinute(ts, m);
        CHECK(std::isfinite(cur));
        CHECK(cur >= -kMaxAutoNdTimeOffset && cur <= kMaxAutoNdTimeOffset);
        CHECK(std::fabs(cur - prev) <= 1.0); // 1 分あたり急変しないこと
        prev = cur;
    }

    // 時間帯学習 OFF 時は常に 0.0
    ts.learnTimeOfDay = false;
    for (int m = 0; m < 1440; m += 37) {
        CHECK_NEAR(ComputeAutoNdTimeOffsetAtMinute(ts, m), 0.0, 1e-6);
    }

    // 季節太陽連動 ON でも全 1,440 分で安全に計算でき、範囲内に収まること
    ts.learnTimeOfDay = true;
    ts.seasonalSolarEnabled = true;
    ts.solarPresetIndex = 2; // 東京
    for (int m = 0; m < 1440; m += 5) {
        const double cur = ComputeAutoNdTimeOffsetAtMinute(ts, m);
        CHECK(std::isfinite(cur));
        CHECK(cur >= -kMaxAutoNdTimeOffset && cur <= kMaxAutoNdTimeOffset);
    }

    // 6. ランダム異常座標・極地（白夜/極夜）ファジング 1,000 件
    std::mt19937 rng(130130);
    std::uniform_real_distribution<double> latDist(-90.0, 90.0);
    std::uniform_real_distribution<double> lonDist(-360.0, 360.0);
    std::uniform_int_distribution<int> monthDist(1, 12);
    std::uniform_int_distribution<int> dayDist(1, 28);
    std::uniform_int_distribution<int> tzDist(-720, 840);
    for (int i = 0; i < 1000; ++i) {
        const SolarTimes st = ComputeSolarTimesForDate(
            2026, monthDist(rng), dayDist(rng), latDist(rng), lonDist(rng), tzDist(rng)
        );
        if (st.valid) {
            CHECK(st.sunriseMinutes >= 0 && st.sunriseMinutes < 1440);
            CHECK(st.sunsetMinutes >= 0 && st.sunsetMinutes < 1440);
            CHECK(st.sunriseMinutes < st.sunsetMinutes);
        }
        // valid=false（白夜・極夜）でも写像関数は安全に恒等写像で動くこと
        const double eq = MapRealMinuteToEquinoxMinute(500.0, st);
        const double back = MapEquinoxMinuteToRealMinute(500.0, st);
        CHECK(std::isfinite(eq) && std::isfinite(back));
    }
}

// ============================================================================
// 【機能 4】アプリ別ルール ＆ フルスクリーン一時解除
// ============================================================================
void TestFeature4_AppRulesAndFullscreenBypass() {
    // 1. プロセス名・表示名・AppUserModelID の正規化と禁止文字除去（引数付きショートカットパス対応含む）
    CHECK_EQ(NormalizeAppRuleProcessName(L"C:\\Program Files\\Google\\Chrome\\CHROME.EXE"), std::wstring(L"chrome.exe"));
    CHECK_EQ(NormalizeAppRuleProcessName(L"  Notepad.EXE \r\n"), std::wstring(L"notepad.exe"));
    CHECK_EQ(NormalizeAppRuleProcessName(L"bad|name\twith\nctrl.exe"), std::wstring(L"badnamewithctrl.exe"));
    CHECK_EQ(
        NormalizeAppRuleProcessName(L"\"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe\" --profile-directory=\"Profile 1\""),
        std::wstring(L"chrome.exe")
    );
    CHECK_EQ(
        NormalizeAppRuleProcessName(L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe --profile-directory=Default"),
        std::wstring(L"chrome.exe")
    );
    CHECK_EQ(
        NormalizeAppRuleProcessName(L"C:\\Apps\\My App.exe --dark /path/to/file"),
        std::wstring(L"my app.exe")
    );
    CHECK_EQ(NormalizeAppRuleProcessName(L"  \"C:\\Apps\\My App.exe\"  \r\n"), std::wstring(L"my app.exe"));
    CHECK_EQ(NormalizeAppRuleProcessName(L"\"\" --arg"), std::wstring(L""));
    CHECK_EQ(SanitizeAppRuleDisplayName(L"  Netflix|HDR\r\n "), std::wstring(L"NetflixHDR"));
    CHECK_EQ(NormalizeAppRuleAppId(L"  4DF9E0F8.Netflix_mcm4njqhnhss8!Netflix.App|x "), std::wstring(L"4df9e0f8.netflix_mcm4njqhnhss8!netflix.appx"));

    // 2. ルール照合ロジック FindMatchingAppRule
    std::vector<AppRule> rules;
    {
        AppRule rBrowser;
        rBrowser.processName = L"msedge.exe";
        rBrowser.trigger = AppRuleTrigger::ForegroundAlways;
        rBrowser.action = AppRuleAction::FixedBrightness;
        rBrowser.brightnessPercent = 70;
        rBrowser.enabled = true;
        rules.push_back(rBrowser);

        AppRule rPwa;
        rPwa.processName = L"msedge.exe";
        rPwa.appId = L"msedge._crx_primevideo";
        rPwa.displayName = L"Prime Video";
        rPwa.trigger = AppRuleTrigger::ForegroundMaximized;
        rPwa.action = AppRuleAction::Bypass100;
        rPwa.enabled = true;
        rules.push_back(rPwa);

        AppRule rDisabled;
        rDisabled.processName = L"notepad.exe";
        rDisabled.trigger = AppRuleTrigger::ForegroundAlways;
        rDisabled.action = AppRuleAction::Bypass100;
        rDisabled.enabled = false;
        rules.push_back(rDisabled);
    }

    // 通常 Edge は通常ルールに一致
    const AppRule* m1 = FindMatchingAppRule(rules, true, L"msedge.exe", L"", false);
    CHECK(m1 != nullptr && m1->appId.empty() && m1->brightnessPercent == 70);

    // 独立 PWA（Prime Video）が最大化のときは PWA 専用ルールへ厳密一致（通常 Edge に吸われない）
    const AppRule* m2 = FindMatchingAppRule(rules, true, L"msedge.exe", L"msedge._crx_primevideo", true);
    CHECK(m2 != nullptr && m2->appId == L"msedge._crx_primevideo" && m2->action == AppRuleAction::Bypass100);

    // 独立 PWA が非最大化のときは条件不成立（通常 Edge ルールへも誤爆しない）
    const AppRule* m3 = FindMatchingAppRule(rules, true, L"msedge.exe", L"msedge._crx_primevideo", false);
    CHECK(m3 == nullptr);

    // 未登録の別 PWA も通常 Edge ルールに誤爆しないこと
    const AppRule* m4 = FindMatchingAppRule(rules, true, L"msedge.exe", L"msedge._crx_youtube", true);
    CHECK(m4 == nullptr);

    // 無効ルールおよびマスター OFF では一致しないこと
    CHECK(FindMatchingAppRule(rules, true, L"notepad.exe", L"", true) == nullptr);
    CHECK(FindMatchingAppRule(rules, false, L"msedge.exe", L"", true) == nullptr);

    // 3. Dimmer におけるアプリ別ルール上書き＆フルスクリーン一時解除の優先順位
    Dimmer dimmer;
    dimmer.ApplyState(50, true, 50, 20, 100, true, false);

    // アプリ別ルールで 10% を指定しても全般下限 (20%) が優先されること
    dimmer.SetAppRuleOverride(10);
    CHECK(dimmer.IsAppRuleOverridden());
    CHECK_EQ(dimmer.GetAppRuleOverridePercent(), 20);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 20);

    // アプリ別ルール 85% 指定
    dimmer.SetAppRuleOverride(85);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 85);

    // フルスクリーン一時解除が重なると 100% が最優先されること
    dimmer.SetTemporaryBypass(true);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 100);

    // フルスクリーン終了するとアプリ別ルール (85%) へ戻ること
    dimmer.SetTemporaryBypass(false);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 85);

    // アプリ別ルール解除すると元の明るさ (50%) へ戻ること
    dimmer.ClearAppRuleOverride();
    CHECK(!dimmer.IsAppRuleOverridden());
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 50);
}

// ============================================================================
// 【機能 5】省エネ（無操作時の自動減光）
// ============================================================================
void TestFeature5_PowerSaveIdleDim() {
    Dimmer dimmer;
    dimmer.ApplyState(60, true, 60, 20, 100, true, false);

    // 1. 全般下限 (20%) を下回って 1%〜50% で独立減光できること
    dimmer.SetIdleDim(5);
    CHECK(dimmer.IsIdleDimmed());
    CHECK_EQ(dimmer.GetIdleDimPercent(), 5);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 5);

    // 1% まで独立減光できるが、0% や負値は必ず絶対下限 1% で止まること
    dimmer.SetIdleDim(1);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 1);
    dimmer.SetIdleDim(0);
    CHECK_EQ(dimmer.GetIdleDimPercent(), kHardMinGainPercent);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), kHardMinGainPercent);
    dimmer.SetIdleDim(-25);
    CHECK_EQ(dimmer.GetIdleDimPercent(), kHardMinGainPercent);

    // 2. 現在の明るさより明るくならないこと（現在 15%・省エネ目標 30% -> 実効 15%）
    dimmer.ApplyState(15, true, 15, 10, 100, true, false);
    dimmer.SetIdleDim(30);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 15);

    // 3. 優先順位: 一時 OFF / フルスクリーン一時解除 / アプリ別ルール > 省エネ減光
    dimmer.ApplyState(60, true, 60, 20, 100, true, false);
    dimmer.SetIdleDim(10);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 10);

    dimmer.SetAppRuleOverride(80);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 80);
    dimmer.ClearAppRuleOverride();
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 10);

    dimmer.SetTemporaryBypass(true);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 100);
    dimmer.SetTemporaryBypass(false);
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 10);

    // 4. 操作再開（ClearIdleDim / 手動ホイール / トグル / リセット）で確実に復帰・解除されること
    dimmer.ClearIdleDim();
    CHECK(!dimmer.IsIdleDimmed());
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 60);

    dimmer.SetIdleDim(10);
    dimmer.AdjustBySteps(1, 5); // ホイール操作で解除
    CHECK(!dimmer.IsIdleDimmed());

    dimmer.ApplyState(60, true, 60, 20, 100, true, false);
    dimmer.SetIdleDim(10);
    dimmer.ToggleEnabled(); // トグル操作で解除して元の暗さ (60%) へ復帰
    CHECK(!dimmer.IsIdleDimmed());
    CHECK_EQ(dimmer.GetEffectiveGainPercent(), 60);

    // 5. INI における省エネ設定の境界値と異常値クランプ
    TempIniFile ini(L"powersave");
    AppConfig cfg{};
    cfg.idleDim.enabled = true;
    cfg.idleDim.timeoutMinutes = 999; // 上限 60 へ丸められるはず
    cfg.idleDim.targetPercent = 0;    // 下限 1 へ丸められるはず
    cfg.idleDim.skipWhenAudioPlaying = false;
    CHECK(SaveConfigToPath(ini.Path(), cfg));

    AppConfig loaded = LoadConfigFromPath(ini.Path());
    CHECK(loaded.idleDim.enabled);
    CHECK_EQ(loaded.idleDim.timeoutMinutes, kMaxIdleDimTimeoutMinutes);
    CHECK_EQ(loaded.idleDim.targetPercent, kMinIdleDimTargetPercent);
    CHECK(!loaded.idleDim.skipWhenAudioPlaying);

    cfg.idleDim.timeoutMinutes = -10; // 下限 1 へ
    cfg.idleDim.targetPercent = 80;   // 上限 50 へ
    CHECK(SaveConfigToPath(ini.Path(), cfg));
    loaded = LoadConfigFromPath(ini.Path());
    CHECK_EQ(loaded.idleDim.timeoutMinutes, kMinIdleDimTimeoutMinutes);
    CHECK_EQ(loaded.idleDim.targetPercent, kMaxIdleDimTargetPercent);

    // 6. 音声再生中スキップ＋15 秒連続無音ホールド（CM 切れ目・瞬間無音での誤発動防止）
    IdleDimAudioHoldState hold{};
    // 音声ありの間は常に待機（false）
    CHECK(!EvaluateIdleDimAudioGate(true, false, true, 10000, kIdleDimAudioSilenceHoldMs, hold));
    CHECK(!hold.silenceTracking);
    // 瞬間無音（0 秒〜14 秒）では発動しないこと
    CHECK(!EvaluateIdleDimAudioGate(true, false, false, 20000, kIdleDimAudioSilenceHoldMs, hold));
    CHECK(hold.silenceTracking);
    CHECK(!EvaluateIdleDimAudioGate(true, false, false, 34000, kIdleDimAudioSilenceHoldMs, hold));
    // 途中で音声が戻ったらホールドがリセットされること
    CHECK(!EvaluateIdleDimAudioGate(true, false, true, 34500, kIdleDimAudioSilenceHoldMs, hold));
    CHECK(!hold.silenceTracking);
    // 再度無音になってから 15 秒未満は発動せず、15 秒到達で初めて true になること
    CHECK(!EvaluateIdleDimAudioGate(true, false, false, 40000, kIdleDimAudioSilenceHoldMs, hold));
    CHECK(!EvaluateIdleDimAudioGate(true, false, false, 54999, kIdleDimAudioSilenceHoldMs, hold));
    CHECK(EvaluateIdleDimAudioGate(true, false, false, 55000, kIdleDimAudioSilenceHoldMs, hold));
    // すでに省エネ減光中かつ無音なら維持、音声が鳴ったら即解除（false）
    CHECK(EvaluateIdleDimAudioGate(true, true, false, 56000, kIdleDimAudioSilenceHoldMs, hold));
    CHECK(!EvaluateIdleDimAudioGate(true, true, true, 57000, kIdleDimAudioSilenceHoldMs, hold));
    // skipWhenAudioPlaying=false なら音声ありでも即許可（true）
    CHECK(EvaluateIdleDimAudioGate(false, false, true, 60000, kIdleDimAudioSilenceHoldMs, hold));
}

// ============================================================================
// 【機能 6】軽量・ポータブル設計（INI 永続化・後方互換・壊れた INI ファジング）
// ============================================================================
void TestFeature6_PortableIniPersistenceAndFuzz() {
    // 1. 全 6 機能すべての設定項目を詰めたフルラウンドトリップ検証
    TempIniFile iniFull(L"full_roundtrip");
    AppConfig orig{};
    orig.minGainPercent = 12;
    orig.maxGainPercent = 92;
    orig.gainPercent = 64;
    orig.lastNonFullGainPercent = 64;
    orig.enabled = true;
    orig.stepPercent = 3;
    orig.smoothTransition = false;
    orig.fullscreenBypass = true;
    orig.trayIconStyle = TrayIconStyle::Dark;
    orig.appRulesEnabled = true;
    orig.showAppRuleInContextMenu = false;

    AppRule r1{};
    r1.processName = L"chrome.exe";
    r1.displayName = L"YouTube";
    r1.exePath = L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe";
    r1.trigger = AppRuleTrigger::ForegroundMaximized;
    r1.action = AppRuleAction::Bypass100;
    r1.brightnessPercent = 100;
    r1.enabled = true;
    orig.appRules.push_back(r1);

    AppRule r2{};
    r2.processName = L"msedge.exe";
    r2.appId = L"msedge._crx_netflix";
    r2.displayName = L"Netflix";
    r2.trigger = AppRuleTrigger::ForegroundAlways;
    r2.action = AppRuleAction::FixedBrightness;
    r2.brightnessPercent = 85;
    r2.enabled = false;
    orig.appRules.push_back(r2);

    orig.autoNd.enabled = true;
    orig.autoNd.learnFromWheel = false;
    orig.autoNd.learnTimeOfDay = true;
    orig.autoNd.slowBrighten = false;
    orig.autoNd.targetApl = 54;
    orig.autoNd.learnedCount = 123;
    orig.autoNd.timeOffsets = { -12.3, -4.5, 0.0, 6.7, 15.2, 8.1, -2.4, -9.8 };
    orig.autoNd.scheduleEnabled = true;
    orig.autoNd.startMinutes = 20 * 60;
    orig.autoNd.endMinutes = 6 * 60 + 30;
    orig.autoNd.seasonalSolarEnabled = true;
    orig.autoNd.solarPresetIndex = kSolarPresetCustom;
    orig.autoNd.solarLatitude = 38.268;
    orig.autoNd.solarLongitude = 140.869;

    orig.idleDim.enabled = true;
    orig.idleDim.timeoutMinutes = 10;
    orig.idleDim.targetPercent = 7;
    orig.idleDim.skipWhenAudioPlaying = false;

    CHECK(SaveConfigToPath(iniFull.Path(), orig));
    const AppConfig loaded = LoadConfigFromPath(iniFull.Path());
    VerifyConfigInvariants(loaded);

    CHECK_EQ(loaded.minGainPercent, orig.minGainPercent);
    CHECK_EQ(loaded.maxGainPercent, orig.maxGainPercent);
    CHECK_EQ(loaded.gainPercent, orig.gainPercent);
    CHECK_EQ(loaded.enabled, orig.enabled);
    CHECK_EQ(loaded.stepPercent, orig.stepPercent);
    CHECK_EQ(loaded.smoothTransition, orig.smoothTransition);
    CHECK_EQ(loaded.fullscreenBypass, orig.fullscreenBypass);
    CHECK_EQ(loaded.trayIconStyle, orig.trayIconStyle);
    CHECK_EQ(loaded.appRulesEnabled, orig.appRulesEnabled);
    CHECK_EQ(loaded.showAppRuleInContextMenu, orig.showAppRuleInContextMenu);
    CHECK_EQ(loaded.appRules.size(), static_cast<size_t>(2));
    if (loaded.appRules.size() == 2) {
        CHECK_EQ(loaded.appRules[0].processName, r1.processName);
        CHECK_EQ(loaded.appRules[0].displayName, r1.displayName);
        CHECK_EQ(loaded.appRules[0].action, r1.action);
        CHECK_EQ(loaded.appRules[1].appId, r2.appId);
        CHECK_EQ(loaded.appRules[1].brightnessPercent, r2.brightnessPercent);
        CHECK_EQ(loaded.appRules[1].enabled, r2.enabled);
    }
    CHECK_EQ(loaded.autoNd.enabled, orig.autoNd.enabled);
    CHECK_EQ(loaded.autoNd.learnFromWheel, orig.autoNd.learnFromWheel);
    CHECK_EQ(loaded.autoNd.learnTimeOfDay, orig.autoNd.learnTimeOfDay);
    CHECK_EQ(loaded.autoNd.slowBrighten, orig.autoNd.slowBrighten);
    CHECK_EQ(loaded.autoNd.targetApl, orig.autoNd.targetApl);
    CHECK_EQ(loaded.autoNd.learnedCount, orig.autoNd.learnedCount);
    for (size_t i = 0; i < kAutoNdTimeSlotCount; ++i) {
        CHECK_NEAR(loaded.autoNd.timeOffsets[i], orig.autoNd.timeOffsets[i], 0.11);
    }
    CHECK_EQ(loaded.autoNd.scheduleEnabled, orig.autoNd.scheduleEnabled);
    CHECK_EQ(loaded.autoNd.startMinutes, orig.autoNd.startMinutes);
    CHECK_EQ(loaded.autoNd.endMinutes, orig.autoNd.endMinutes);
    CHECK_EQ(loaded.autoNd.seasonalSolarEnabled, orig.autoNd.seasonalSolarEnabled);
    CHECK_EQ(loaded.autoNd.solarPresetIndex, orig.autoNd.solarPresetIndex);
    CHECK_NEAR(loaded.autoNd.solarLatitude, orig.autoNd.solarLatitude, 0.002);
    CHECK_NEAR(loaded.autoNd.solarLongitude, orig.autoNd.solarLongitude, 0.002);
    CHECK_EQ(loaded.idleDim.enabled, orig.idleDim.enabled);
    CHECK_EQ(loaded.idleDim.timeoutMinutes, orig.idleDim.timeoutMinutes);
    CHECK_EQ(loaded.idleDim.targetPercent, orig.idleDim.targetPercent);
    CHECK_EQ(loaded.idleDim.skipWhenAudioPlaying, orig.idleDim.skipWhenAudioPlaying);

    // 2. 異常値・旧形式カンマ区切りオフセットの後方互換読み込み
    TempIniFile iniLegacy(L"legacy_malformed");
    const std::wstring legacyText =
        L"[Settings]\r\n"
        L"MinGainPercent=-999\r\n"
        L"MaxGainPercent=5\r\n"
        L"GainPercent=0\r\n"
        L"StepPercent=999\r\n"
        L"TrayIconStyle=unknown_style\r\n"
        L"AutoNdTargetApl=999\r\n"
        L"AutoNdLearnedCount=-50\r\n"
        L"AutoNdTimeOffsets=-30.0,-10.5,0,5.2,99.9,abc,1.0,-2.5\r\n"
        L"AutoNdSolarPresetIndex=99\r\n"
        L"AutoNdSolarLatitude=NaN\r\n"
        L"AutoNdSolarLongitude=9999\r\n"
        L"IdleDimTimeoutMinutes=0\r\n"
        L"IdleDimTargetPercent=0\r\n"
        L"[AppRules]\r\n"
        L"Count=9999\r\n"
        L"Rule0=chrome.exe|0|0|100|1\r\n"
        L"Rule1=|||broken|||\r\n";
    CHECK(iniLegacy.WriteRawUtf16(legacyText));
    const AppConfig safeLegacy = LoadConfigFromPath(iniLegacy.Path());
    VerifyConfigInvariants(safeLegacy);
    CHECK_EQ(safeLegacy.trayIconStyle, TrayIconStyle::Original);
    CHECK_NEAR(safeLegacy.autoNd.timeOffsets[0], -kMaxAutoNdTimeOffset, 1e-6);
    CHECK_NEAR(safeLegacy.autoNd.timeOffsets[1], -10.5, 1e-6);
    CHECK_NEAR(safeLegacy.autoNd.timeOffsets[4], kMaxAutoNdTimeOffset, 1e-6);
    CHECK_NEAR(safeLegacy.autoNd.timeOffsets[5], 0.0, 1e-6);
    CHECK_EQ(safeLegacy.appRules.size(), static_cast<size_t>(1));

    // 3. ランダムに壊した INI テキスト 500 件のファジングテスト
    TempIniFile iniFuzz(L"fuzz");
    std::mt19937 rng(987654321);
    const wchar_t* keys[] = {
        L"MinGainPercent", L"MaxGainPercent", L"GainPercent", L"Enabled",
        L"LastNonFullGainPercent", L"StepPercent", L"TrayIconStyle",
        L"AutoNdTargetApl", L"AutoNdLearnedCount", L"AutoNdTimeOffsets",
        L"AutoNdStartMinutes", L"AutoNdEndMinutes", L"AutoNdSolarPresetIndex",
        L"AutoNdSolarLatitude", L"AutoNdSolarLongitude",
        L"IdleDimTimeoutMinutes", L"IdleDimTargetPercent"
    };
    const wchar_t* weirdVals[] = {
        L"", L"0", L"-1", L"-999999", L"999999", L"NaN", L"inf", L"-inf",
        L"abc", L"12.34.56", L"|||||||", L",,,", L"system", L"dark", L"light",
        L"50", L"1", L"100", L"   -25.5 | 30.9 | ??? | 0.0 "
    };
    std::uniform_int_distribution<size_t> keyDist(0, ARRAYSIZE(keys) - 1);
    std::uniform_int_distribution<size_t> valDist(0, ARRAYSIZE(weirdVals) - 1);
    std::uniform_int_distribution<int> lineCountDist(1, 20);

    for (int iter = 0; iter < 500; ++iter) {
        std::wstring content = L"[Settings]\r\n";
        const int lines = lineCountDist(rng);
        for (int l = 0; l < lines; ++l) {
            content += keys[keyDist(rng)];
            content += L"=";
            content += weirdVals[valDist(rng)];
            content += L"\r\n";
        }
        content += L"[AppRules]\r\nCount=";
        content += weirdVals[valDist(rng)];
        content += L"\r\nRule0=";
        content += weirdVals[valDist(rng)];
        content += L"|";
        content += weirdVals[valDist(rng)];
        content += L"\r\n";

        CHECK(iniFuzz.WriteRawUtf16(content));
        const AppConfig fuzzed = LoadConfigFromPath(iniFuzz.Path());
        VerifyConfigInvariants(fuzzed);
    }
}

void RunSuite(const char* name, void (*fn)()) {
    ++g_totalSuites;
    g_suite = {};
    const auto t0 = std::chrono::steady_clock::now();
    fn();
    const auto t1 = std::chrono::steady_clock::now();
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    g_totalChecks += g_suite.checks;
    if (g_suite.failures == 0) {
        std::printf("[PASS] %s (%d checks, %lld ms)\n", name, g_suite.checks, static_cast<long long>(elapsedMs));
    } else {
        ++g_failedSuites;
        std::printf("[FAIL] %s (%d failures / %d checks, %lld ms)\n",
            name, g_suite.failures, g_suite.checks, static_cast<long long>(elapsedMs));
    }
}

} // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);
    std::printf("=== NDGlass 6機能フル対応 自動テスト ===\n");

    RunSuite("1. 全般・減光エンジン & 安全設計（境界値 + 2,000回ファジング）", TestFeature1_GeneralDimmerAndSafety);
    RunSuite("2. オート ND（実効光量・スケジュール全1,440分・状態遷移）", TestFeature2_AutoNdCore);
    RunSuite("3. 光量タイムライン & 日の出・日の入り連動（8都市x平年/うるう年 + 往復写像 + 1,000回ファジング）", TestFeature3_TimelineAndSolar);
    RunSuite("4. アプリ別ルール & フルスクリーン一時解除（正規化・PWA分離・優先順位）", TestFeature4_AppRulesAndFullscreenBypass);
    RunSuite("5. 省エネ（全般下限独立・1%ガード・非増光保証・優先順位・INI境界）", TestFeature5_PowerSaveIdleDim);
    RunSuite("6. ポータブル設計（全設定ラウンドトリップ・後方互換・壊れたINI 500回ファジング）", TestFeature6_PortableIniPersistenceAndFuzz);

    std::printf("----------------------------------------\n");
    std::printf("結果: %d / %d スイート合格 (合計 %d チェック)\n",
        g_totalSuites - g_failedSuites, g_totalSuites, g_totalChecks);

    return (g_failedSuites == 0) ? 0 : 1;
}
