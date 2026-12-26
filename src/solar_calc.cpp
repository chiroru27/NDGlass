#include "solar_calc.h"

#include <algorithm>
#include <cmath>

namespace ndglass {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDegToRad = kPi / 180.0;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kOfficialZenithDeg = 90.833; // 大気差・太陽視半径込みの標準日の出／日の入り天頂角

constexpr SolarCityPreset kCityPresets[kSolarPresetCount] = {
    { L"札幌",   43.064, 141.347 },
    { L"仙台",   38.268, 140.869 },
    { L"東京",   35.681, 139.767 },
    { L"名古屋", 35.181, 136.906 },
    { L"大阪",   34.694, 135.502 },
    { L"広島",   34.385, 132.455 },
    { L"福岡",   33.590, 130.402 },
    { L"那覇",   26.212, 127.679 },
};

bool IsLeapYear(int year) {
    return ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
}

int DayOfYear(int year, int month, int day) {
    static constexpr int kCumDays[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    const int m = std::clamp(month, 1, 12);
    const int d = std::clamp(day, 1, 31);
    int n = kCumDays[m - 1] + d;
    if (m > 2 && IsLeapYear(year)) {
        n += 1;
    }
    return n;
}

// NOAA 簡易計算式で指定時刻近辺の均時差（分）と太陽赤緯（rad）を求める
void ComputeSolarDeclAndEqTime(int dayOfYear, int daysInYear, double approxLocalHour, double& outEqTimeMin, double& outDeclRad) {
    const double gamma = (2.0 * kPi / static_cast<double>(daysInYear)) *
                         (static_cast<double>(dayOfYear - 1) + (approxLocalHour - 12.0) / 24.0);
    outEqTimeMin = 229.18 * (0.000075
        + 0.001868 * std::cos(gamma)
        - 0.032077 * std::sin(gamma)
        - 0.014615 * std::cos(2.0 * gamma)
        - 0.040849 * std::sin(2.0 * gamma));
    outDeclRad = 0.006918
        - 0.399912 * std::cos(gamma)
        + 0.070257 * std::sin(gamma)
        - 0.006758 * std::cos(2.0 * gamma)
        + 0.000907 * std::sin(2.0 * gamma)
        - 0.002697 * std::cos(3.0 * gamma)
        + 0.001480 * std::sin(3.0 * gamma);
}

double ComputeEventLocalMinutes(int dayOfYear, int daysInYear, double approxLocalHour, double latDeg, double lonDeg, int tzOffsetMinutes, bool isSunrise) {
    double eqTime = 0.0;
    double declRad = 0.0;
    ComputeSolarDeclAndEqTime(dayOfYear, daysInYear, approxLocalHour, eqTime, declRad);

    const double latRad = latDeg * kDegToRad;
    const double denom = std::cos(latRad) * std::cos(declRad);
    double cosHa = 0.0;
    if (std::fabs(denom) > 1e-9) {
        cosHa = (std::cos(kOfficialZenithDeg * kDegToRad) / denom) - (std::tan(latRad) * std::tan(declRad));
    }
    cosHa = std::clamp(cosHa, -1.0, 1.0);
    const double haDeg = std::acos(cosHa) * kRadToDeg;

    const double solarNoonUtcMin = 720.0 - 4.0 * lonDeg - eqTime;
    const double eventUtcMin = isSunrise
        ? (solarNoonUtcMin - 4.0 * haDeg)
        : (solarNoonUtcMin + 4.0 * haDeg);
    return eventUtcMin + static_cast<double>(tzOffsetMinutes);
}

int GetCurrentLocalTzOffsetMinutes() {
    TIME_ZONE_INFORMATION tzi{};
    const DWORD id = GetTimeZoneInformation(&tzi);
    LONG totalBias = tzi.Bias;
    if (id == TIME_ZONE_ID_DAYLIGHT) {
        totalBias += tzi.DaylightBias;
    } else if (id == TIME_ZONE_ID_STANDARD) {
        totalBias += tzi.StandardBias;
    }
    // Windows の Bias は UTC = Local + Bias なので符号反転で UTC+分 を得る（日本は +540）
    return static_cast<int>(-totalBias);
}

void GetSafeAnchors(const SolarTimes& solar, double& sr, double& noon, double& ss) {
    if (!solar.valid) {
        sr = 360.0;
        noon = 720.0;
        ss = 1080.0;
        return;
    }
    sr = std::clamp(static_cast<double>(solar.sunriseMinutes), 120.0, 600.0);
    ss = std::clamp(static_cast<double>(solar.sunsetMinutes), 840.0, 1320.0);
    if (ss - sr < 180.0) {
        sr = 360.0;
        ss = 1080.0;
    }
    noon = std::clamp(static_cast<double>(solar.solarNoonMinutes), sr + 60.0, ss - 60.0);
}

} // namespace

const SolarCityPreset* GetSolarCityPresets() {
    return kCityPresets;
}

void ResolveSolarCoordinates(
    int presetIndex,
    double customLatitude,
    double customLongitude,
    double& outLatitude,
    double& outLongitude
) {
    if (presetIndex >= 0 && presetIndex < kSolarPresetCount) {
        outLatitude = kCityPresets[presetIndex].latitudeDeg;
        outLongitude = kCityPresets[presetIndex].longitudeDeg;
        return;
    }
    const double lat = std::isfinite(customLatitude) ? customLatitude : kDefaultSolarLatitude;
    const double lon = std::isfinite(customLongitude) ? customLongitude : kDefaultSolarLongitude;
    outLatitude = std::clamp(lat, kMinSolarLatitude, kMaxSolarLatitude);
    outLongitude = std::clamp(lon, kMinSolarLongitude, kMaxSolarLongitude);
}

SolarTimes ComputeSolarTimesForDate(
    int year,
    int month,
    int day,
    double latitudeDeg,
    double longitudeDeg,
    int tzOffsetMinutes
) {
    const double safeLat = std::clamp(std::isfinite(latitudeDeg) ? latitudeDeg : kDefaultSolarLatitude, kMinSolarLatitude, kMaxSolarLatitude);
    const double safeLon = std::clamp(std::isfinite(longitudeDeg) ? longitudeDeg : kDefaultSolarLongitude, kMinSolarLongitude, kMaxSolarLongitude);
    const int daysInYear = IsLeapYear(year) ? 366 : 365;
    const int n = DayOfYear(year, month, day);

    // 日の出 (06:00 近辺) と日の入り (18:00 近辺) でそれぞれ 1 回ずつ精緻計算する
    const double srMin = ComputeEventLocalMinutes(n, daysInYear, 6.0, safeLat, safeLon, tzOffsetMinutes, true);
    const double ssMin = ComputeEventLocalMinutes(n, daysInYear, 18.0, safeLat, safeLon, tzOffsetMinutes, false);
    const double noonMin = 0.5 * (srMin + ssMin);

    SolarTimes out{};
    out.valid = true;
    out.sunriseMinutes = std::clamp(static_cast<int>(std::lround(srMin)), 120, 600);
    out.sunsetMinutes = std::clamp(static_cast<int>(std::lround(ssMin)), 840, 1320);
    out.solarNoonMinutes = std::clamp(static_cast<int>(std::lround(noonMin)), out.sunriseMinutes + 60, out.sunsetMinutes - 60);
    return out;
}

SolarTimes ComputeTodaySolarTimes(double latitudeDeg, double longitudeDeg) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const int tzMin = GetCurrentLocalTzOffsetMinutes();
    const int latKey = static_cast<int>(std::lround(latitudeDeg * 1000.0));
    const int lonKey = static_cast<int>(std::lround(longitudeDeg * 1000.0));

    static bool hasCache = false;
    static int cYear = 0;
    static int cMonth = 0;
    static int cDay = 0;
    static int cLat = 0;
    static int cLon = 0;
    static int cTz = 0;
    static SolarTimes cResult{};

    if (hasCache &&
        cYear == st.wYear && cMonth == st.wMonth && cDay == st.wDay &&
        cLat == latKey && cLon == lonKey && cTz == tzMin) {
        return cResult;
    }

    cResult = ComputeSolarTimesForDate(st.wYear, st.wMonth, st.wDay, latitudeDeg, longitudeDeg, tzMin);
    cYear = st.wYear;
    cMonth = st.wMonth;
    cDay = st.wDay;
    cLat = latKey;
    cLon = lonKey;
    cTz = tzMin;
    hasCache = true;
    return cResult;
}

double MapRealMinuteToEquinoxMinute(double realMinute, const SolarTimes& solar) {
    double m = std::fmod(realMinute, 1440.0);
    if (m < 0.0) {
        m += 1440.0;
    }
    double sr = 360.0;
    double noon = 720.0;
    double ss = 1080.0;
    GetSafeAnchors(solar, sr, noon, ss);

    if (m <= sr) {
        return (m / sr) * 360.0;
    }
    if (m <= noon) {
        return 360.0 + ((m - sr) / (noon - sr)) * 360.0;
    }
    if (m <= ss) {
        return 720.0 + ((m - noon) / (ss - noon)) * 360.0;
    }
    return 1080.0 + ((m - ss) / (1440.0 - ss)) * 360.0;
}

double MapEquinoxMinuteToRealMinute(double equinoxMinute, const SolarTimes& solar) {
    double e = std::fmod(equinoxMinute, 1440.0);
    if (e < 0.0) {
        e += 1440.0;
    }
    double sr = 360.0;
    double noon = 720.0;
    double ss = 1080.0;
    GetSafeAnchors(solar, sr, noon, ss);

    if (e <= 360.0) {
        return (e / 360.0) * sr;
    }
    if (e <= 720.0) {
        return sr + ((e - 360.0) / 360.0) * (noon - sr);
    }
    if (e <= 1080.0) {
        return noon + ((e - 720.0) / 360.0) * (ss - noon);
    }
    return ss + ((e - 1080.0) / 360.0) * (1440.0 - ss);
}

} // namespace ndglass
