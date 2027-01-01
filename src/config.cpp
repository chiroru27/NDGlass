#include "config.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <vector>

namespace ndglass {

namespace {

constexpr wchar_t kIniSection[] = L"Settings";
constexpr wchar_t kIniKeyGain[] = L"GainPercent";
constexpr wchar_t kIniKeyEnabled[] = L"Enabled";
constexpr wchar_t kIniKeyLastNonFull[] = L"LastNonFullGainPercent";
constexpr wchar_t kIniKeyMinGain[] = L"MinGainPercent";
constexpr wchar_t kIniKeyMaxGain[] = L"MaxGainPercent";
constexpr wchar_t kIniKeyStep[] = L"StepPercent";
constexpr wchar_t kIniKeySmooth[] = L"SmoothTransition";
constexpr wchar_t kIniKeyFullscreenBypass[] = L"FullscreenBypass";
constexpr wchar_t kIniKeyTrayIconStyle[] = L"TrayIconStyle";
constexpr wchar_t kIniKeyAppRulesEnabled[] = L"AppRulesEnabled";
constexpr wchar_t kIniKeyShowAppRuleInContextMenu[] = L"ShowAppRuleInContextMenu";
constexpr wchar_t kIniSectionAppRules[] = L"AppRules";
constexpr wchar_t kIniKeyAppRulesCount[] = L"Count";
constexpr wchar_t kIniKeyAutoNdEnabled[] = L"AutoNdEnabled";
constexpr wchar_t kIniKeyAutoNdLearn[] = L"AutoNdLearnFromWheel";
constexpr wchar_t kIniKeyAutoNdLearnTime[] = L"AutoNdLearnTimeOfDay";
constexpr wchar_t kIniKeyAutoNdSlowBrighten[] = L"AutoNdSlowBrighten";
constexpr wchar_t kIniKeyAutoNdTargetApl[] = L"AutoNdTargetApl";
constexpr wchar_t kIniKeyAutoNdLearnedCount[] = L"AutoNdLearnedCount";
constexpr wchar_t kIniKeyAutoNdTimeOffsets[] = L"AutoNdTimeOffsets";
constexpr wchar_t kIniKeyAutoNdSchedEnabled[] = L"AutoNdScheduleEnabled";
constexpr wchar_t kIniKeyAutoNdStartMin[] = L"AutoNdStartMinutes";
constexpr wchar_t kIniKeyAutoNdEndMin[] = L"AutoNdEndMinutes";
constexpr wchar_t kIniKeyAutoNdSolarEnabled[] = L"AutoNdSeasonalSolarEnabled";
constexpr wchar_t kIniKeyAutoNdSolarPreset[] = L"AutoNdSolarPresetIndex";
constexpr wchar_t kIniKeyAutoNdSolarLat[] = L"AutoNdSolarLatitude";
constexpr wchar_t kIniKeyAutoNdSolarLon[] = L"AutoNdSolarLongitude";
constexpr wchar_t kIniKeyIdleDimEnabled[] = L"IdleDimEnabled";
constexpr wchar_t kIniKeyIdleDimTimeoutMin[] = L"IdleDimTimeoutMinutes";
constexpr wchar_t kIniKeyIdleDimTargetPercent[] = L"IdleDimTargetPercent";
constexpr wchar_t kIniKeyIdleDimSkipAudio[] = L"IdleDimSkipWhenAudioPlaying";

constexpr wchar_t kStartupShortcutName[] = L"NDGlass.lnk";

bool g_hasPersistedConfig = false;
AppConfig g_lastPersistedConfig{};

TrayIconStyle ParseTrayIconStyle(const wchar_t* text) {
    if (text == nullptr || text[0] == L'\0') {
        return TrayIconStyle::Original;
    }
    if (_wcsicmp(text, L"system") == 0 || _wcsicmp(text, L"1") == 0) {
        return TrayIconStyle::System;
    }
    if (_wcsicmp(text, L"light") == 0 || _wcsicmp(text, L"2") == 0) {
        return TrayIconStyle::Light;
    }
    if (_wcsicmp(text, L"dark") == 0 || _wcsicmp(text, L"3") == 0) {
        return TrayIconStyle::Dark;
    }
    return TrayIconStyle::Original;
}

const wchar_t* FormatTrayIconStyle(TrayIconStyle style) {
    switch (style) {
        case TrayIconStyle::System: return L"system";
        case TrayIconStyle::Light:  return L"light";
        case TrayIconStyle::Dark:   return L"dark";
        case TrayIconStyle::Original:
        default:
            return L"original";
    }
}

TrayIconStyle SanitizeTrayIconStyle(TrayIconStyle style) {
    switch (style) {
        case TrayIconStyle::Original:
        case TrayIconStyle::System:
        case TrayIconStyle::Light:
        case TrayIconStyle::Dark:
            return style;
        default:
            return TrayIconStyle::Original;
    }
}

double SanitizeOffsetValue(double v) {
    if (!std::isfinite(v)) {
        return 0.0;
    }
    const double clamped = std::clamp(v, -kMaxAutoNdTimeOffset, kMaxAutoNdTimeOffset);
    const double rounded = std::round(clamped * 10.0) / 10.0;
    return (std::fabs(rounded) < 0.05) ? 0.0 : rounded;
}

// ロケール非依存の固定小数 ('.' 固定) パース：異常文字やオーバーフローを安全に 0.0 扱いする
double ParseSignedTenthFixed(const wchar_t* start, const wchar_t* end) {
    while (start < end && (*start == L' ' || *start == L'\t')) {
        ++start;
    }
    while (end > start && (*(end - 1) == L' ' || *(end - 1) == L'\t')) {
        --end;
    }
    if (start >= end) {
        return 0.0;
    }

    int sign = 1;
    if (*start == L'-') {
        sign = -1;
        ++start;
    } else if (*start == L'+') {
        ++start;
    }

    int intPart = 0;
    bool hasDigit = false;
    while (start < end && *start >= L'0' && *start <= L'9') {
        hasDigit = true;
        if (intPart < 1000) {
            intPart = intPart * 10 + (*start - L'0');
        }
        ++start;
    }

    int tenthPart = 0;
    if (start < end && *start == L'.') {
        ++start;
        if (start < end && *start >= L'0' && *start <= L'9') {
            hasDigit = true;
            tenthPart = (*start - L'0');
            ++start;
            if (start < end && *start >= L'5' && *start <= L'9') {
                tenthPart += 1;
            }
        }
    }

    if (!hasDigit) {
        return 0.0;
    }

    const int totalTenths = sign * (intPart * 10 + tenthPart);
    return SanitizeOffsetValue(static_cast<double>(totalTenths) / 10.0);
}

std::array<double, kAutoNdTimeSlotCount> ParseTimeOffsets(const wchar_t* text) {
    std::array<double, kAutoNdTimeSlotCount> result{};
    if (text == nullptr || text[0] == L'\0') {
        return result;
    }
    // '|' を正式区切りとし、旧形式の ',' もフォールバックで読み取れるようにする
    const wchar_t* p = text;
    for (int i = 0; i < kAutoNdTimeSlotCount && *p != L'\0'; ++i) {
        const wchar_t* tokStart = p;
        while (*p != L'\0' && *p != L'|' && *p != L',') {
            ++p;
        }
        result[static_cast<size_t>(i)] = ParseSignedTenthFixed(tokStart, p);
        if (*p == L'|' || *p == L',') {
            ++p;
        }
    }
    return result;
}

std::wstring FormatTimeOffsets(const std::array<double, kAutoNdTimeSlotCount>& offsets) {
    std::wstring out;
    wchar_t buf[32]{};
    for (int i = 0; i < kAutoNdTimeSlotCount; ++i) {
        if (i > 0) {
            out.push_back(L'|');
        }
        const int tenths = static_cast<int>(std::lround(SanitizeOffsetValue(offsets[static_cast<size_t>(i)]) * 10.0));
        const int absTenths = (tenths < 0) ? -tenths : tenths;
        const wchar_t* sign = (tenths < 0) ? L"-" : L"";
        std::swprintf(buf, ARRAYSIZE(buf), L"%s%d.%d", sign, absTenths / 10, absTenths % 10);
        out += buf;
    }
    return out;
}

std::wstring SanitizeAppRuleExePath(const std::wstring& raw) {
    std::wstring out;
    out.reserve((std::min)(raw.size(), static_cast<size_t>(520)));
    for (wchar_t ch : raw) {
        if (ch < 0x20 || ch == L'|' || ch == L'\r' || ch == L'\n') {
            continue;
        }
        out.push_back(ch);
        if (out.size() >= 520) {
            break;
        }
    }
    return out;
}

std::wstring ToLowerAsciiForKey(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& ch : out) {
        if (ch >= L'A' && ch <= L'Z') {
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
    }
    return out;
}

bool ParseAppRuleLine(const wchar_t* text, AppRule& outRule) {
    if (text == nullptr || text[0] == L'\0') {
        return false;
    }
    // 形式: enabled|processName|trigger|action|brightness[|exePath[|displayName[|appId]]]
    std::vector<std::wstring> parts;
    const wchar_t* p = text;
    while (true) {
        const wchar_t* sep = std::wcschr(p, L'|');
        if (sep == nullptr) {
            parts.emplace_back(p);
            break;
        }
        parts.emplace_back(p, static_cast<size_t>(sep - p));
        p = sep + 1;
    }
    if (parts.size() < 5) {
        return false;
    }
    const std::wstring normName = NormalizeAppRuleProcessName(parts[1]);
    if (normName.empty()) {
        return false;
    }

    AppRule r;
    r.enabled = (_wtoi(parts[0].c_str()) != 0);
    r.processName = normName;
    if (parts.size() >= 6) {
        r.exePath = SanitizeAppRuleExePath(parts[5]);
    }
    if (parts.size() >= 7) {
        r.displayName = SanitizeAppRuleDisplayName(parts[6]);
    }
    if (parts.size() >= 8) {
        r.appId = NormalizeAppRuleAppId(parts[7]);
    }
    const int trig = _wtoi(parts[2].c_str());
    r.trigger = (trig == static_cast<int>(AppRuleTrigger::ForegroundAlways))
        ? AppRuleTrigger::ForegroundAlways
        : AppRuleTrigger::ForegroundMaximized;
    const int act = _wtoi(parts[3].c_str());
    r.action = (act == static_cast<int>(AppRuleAction::FixedBrightness))
        ? AppRuleAction::FixedBrightness
        : AppRuleAction::Bypass100;
    r.brightnessPercent = std::clamp(_wtoi(parts[4].c_str()), kMinAppRuleBrightnessPercent, kHardMaxGainPercent);
    outRule = std::move(r);
    return true;
}

std::wstring FormatAppRuleLine(const AppRule& rule) {
    wchar_t headBuf[256]{};
    std::swprintf(
        headBuf,
        ARRAYSIZE(headBuf),
        L"%d|%ls|%d|%d|%d",
        rule.enabled ? 1 : 0,
        rule.processName.c_str(),
        static_cast<int>(rule.trigger),
        static_cast<int>(rule.action),
        std::clamp(rule.brightnessPercent, kMinAppRuleBrightnessPercent, kHardMaxGainPercent)
    );
    std::wstring line(headBuf);
    const std::wstring cleanPath = SanitizeAppRuleExePath(rule.exePath);
    const std::wstring cleanDisp = SanitizeAppRuleDisplayName(rule.displayName);
    const std::wstring cleanId = NormalizeAppRuleAppId(rule.appId);
    if (!cleanPath.empty() || !cleanDisp.empty() || !cleanId.empty()) {
        line.push_back(L'|');
        line += cleanPath;
        if (!cleanDisp.empty() || !cleanId.empty()) {
            line.push_back(L'|');
            line += cleanDisp;
            if (!cleanId.empty()) {
                line.push_back(L'|');
                line += cleanId;
            }
        }
    }
    return line;
}

bool EqualsConfig(const AppConfig& a, const AppConfig& b) {
    if (a.gainPercent != b.gainPercent ||
        a.enabled != b.enabled ||
        a.lastNonFullGainPercent != b.lastNonFullGainPercent ||
        a.minGainPercent != b.minGainPercent ||
        a.maxGainPercent != b.maxGainPercent ||
        a.stepPercent != b.stepPercent ||
        a.smoothTransition != b.smoothTransition ||
        a.fullscreenBypass != b.fullscreenBypass ||
        a.trayIconStyle != b.trayIconStyle ||
        a.appRulesEnabled != b.appRulesEnabled ||
        a.showAppRuleInContextMenu != b.showAppRuleInContextMenu ||
        a.appRules.size() != b.appRules.size() ||
        a.autoNd.enabled != b.autoNd.enabled ||
        a.autoNd.learnFromWheel != b.autoNd.learnFromWheel ||
        a.autoNd.learnTimeOfDay != b.autoNd.learnTimeOfDay ||
        a.autoNd.slowBrighten != b.autoNd.slowBrighten ||
        a.autoNd.targetApl != b.autoNd.targetApl ||
        a.autoNd.learnedCount != b.autoNd.learnedCount ||
        a.autoNd.scheduleEnabled != b.autoNd.scheduleEnabled ||
        a.autoNd.startMinutes != b.autoNd.startMinutes ||
        a.autoNd.endMinutes != b.autoNd.endMinutes ||
        a.autoNd.seasonalSolarEnabled != b.autoNd.seasonalSolarEnabled ||
        a.autoNd.solarPresetIndex != b.autoNd.solarPresetIndex ||
        std::fabs(a.autoNd.solarLatitude - b.autoNd.solarLatitude) >= 0.0005 ||
        std::fabs(a.autoNd.solarLongitude - b.autoNd.solarLongitude) >= 0.0005 ||
        a.idleDim.enabled != b.idleDim.enabled ||
        a.idleDim.timeoutMinutes != b.idleDim.timeoutMinutes ||
        a.idleDim.targetPercent != b.idleDim.targetPercent ||
        a.idleDim.skipWhenAudioPlaying != b.idleDim.skipWhenAudioPlaying) {
        return false;
    }
    for (size_t i = 0; i < a.appRules.size(); ++i) {
        const AppRule& ra = a.appRules[i];
        const AppRule& rb = b.appRules[i];
        if (ra.processName != rb.processName ||
            ra.appId != rb.appId ||
            ra.displayName != rb.displayName ||
            ra.exePath != rb.exePath ||
            ra.trigger != rb.trigger ||
            ra.action != rb.action ||
            ra.brightnessPercent != rb.brightnessPercent ||
            ra.enabled != rb.enabled) {
            return false;
        }
    }
    for (size_t i = 0; i < kAutoNdTimeSlotCount; ++i) {
        if (std::fabs(a.autoNd.timeOffsets[i] - b.autoNd.timeOffsets[i]) >= 0.05) {
            return false;
        }
    }
    return true;
}

AppConfig SanitizeConfig(const AppConfig& input) {
    AppConfig safe = input;
    safe.minGainPercent = std::clamp(safe.minGainPercent, kHardMinGainPercent, kMaxAllowedMinGainPercent);
    safe.maxGainPercent = std::clamp(safe.maxGainPercent, kMinAllowedMaxGainPercent, kHardMaxGainPercent);
    if (safe.minGainPercent >= safe.maxGainPercent) {
        safe.minGainPercent = safe.maxGainPercent - 1;
    }

    safe.gainPercent = std::clamp(safe.gainPercent, safe.minGainPercent, kHardMaxGainPercent);
    if (safe.gainPercent > safe.maxGainPercent && safe.gainPercent < kHardMaxGainPercent) {
        safe.gainPercent = safe.maxGainPercent;
    }

    const int maxToggle = ComputeMaxToggleGainPercent(safe.minGainPercent, safe.maxGainPercent);
    safe.lastNonFullGainPercent = std::clamp(safe.lastNonFullGainPercent, safe.minGainPercent, maxToggle);
    safe.stepPercent = std::clamp(safe.stepPercent, 1, 25);
    safe.trayIconStyle = SanitizeTrayIconStyle(safe.trayIconStyle);

    // アプリ別ルールの正規化・重複排除・件数上限適用
    std::vector<AppRule> cleanRules;
    cleanRules.reserve((std::min)(safe.appRules.size(), kMaxAppRules));
    for (const AppRule& rawRule : safe.appRules) {
        if (cleanRules.size() >= kMaxAppRules) {
            break;
        }
        const std::wstring norm = NormalizeAppRuleProcessName(rawRule.processName);
        if (norm.empty()) {
            continue;
        }
        const std::wstring normId = NormalizeAppRuleAppId(rawRule.appId);
        const std::wstring cleanDisp = SanitizeAppRuleDisplayName(rawRule.displayName);
        bool dup = false;
        for (const AppRule& existing : cleanRules) {
            if (existing.processName == norm && existing.appId == normId) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        AppRule r = rawRule;
        r.processName = norm;
        r.appId = normId;
        r.displayName = cleanDisp;
        r.exePath = SanitizeAppRuleExePath(r.exePath);
        r.trigger = (r.trigger == AppRuleTrigger::ForegroundAlways)
            ? AppRuleTrigger::ForegroundAlways
            : AppRuleTrigger::ForegroundMaximized;
        r.action = (r.action == AppRuleAction::FixedBrightness)
            ? AppRuleAction::FixedBrightness
            : AppRuleAction::Bypass100;
        r.brightnessPercent = std::clamp(r.brightnessPercent, kMinAppRuleBrightnessPercent, kHardMaxGainPercent);
        cleanRules.push_back(std::move(r));
    }
    safe.appRules = std::move(cleanRules);

    safe.autoNd.targetApl = std::clamp(safe.autoNd.targetApl, kMinAutoNdTargetApl, kMaxAutoNdTargetApl);
    safe.autoNd.learnedCount = (std::max)(0, safe.autoNd.learnedCount);
    for (double& off : safe.autoNd.timeOffsets) {
        off = SanitizeOffsetValue(off);
    }
    safe.autoNd.startMinutes = (std::clamp(safe.autoNd.startMinutes, 0, 23 * 60 + 30) / 30) * 30;
    safe.autoNd.endMinutes = (std::clamp(safe.autoNd.endMinutes, 0, 23 * 60 + 30) / 30) * 30;
    safe.autoNd.solarPresetIndex = std::clamp(safe.autoNd.solarPresetIndex, 0, kSolarPresetCustom);
    safe.autoNd.solarLatitude = std::clamp(
        std::isfinite(safe.autoNd.solarLatitude) ? std::round(safe.autoNd.solarLatitude * 1000.0) / 1000.0 : kDefaultSolarLatitude,
        kMinSolarLatitude,
        kMaxSolarLatitude
    );
    safe.autoNd.solarLongitude = std::clamp(
        std::isfinite(safe.autoNd.solarLongitude) ? std::round(safe.autoNd.solarLongitude * 1000.0) / 1000.0 : kDefaultSolarLongitude,
        kMinSolarLongitude,
        kMaxSolarLongitude
    );
    safe.idleDim.timeoutMinutes = std::clamp(safe.idleDim.timeoutMinutes, kMinIdleDimTimeoutMinutes, kMaxIdleDimTimeoutMinutes);
    safe.idleDim.targetPercent = std::clamp(safe.idleDim.targetPercent, kMinIdleDimTargetPercent, kMaxIdleDimTargetPercent);
    return safe;
}

// 親ディレクトリパスを取得する
std::wstring GetDirectoryName(const std::wstring& path) {
    const size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) {
        return L".";
    }
    return path.substr(0, pos);
}

// 比較用にパスを正規化する
std::wstring NormalizeFullPath(const std::wstring& path) {
    if (path.empty()) {
        return {};
    }
    const DWORD needed = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (needed == 0) {
        return path;
    }
    std::wstring buf(needed, L'\0');
    const DWORD len = GetFullPathNameW(path.c_str(), needed, buf.data(), nullptr);
    if (len == 0 || len >= needed) {
        return path;
    }
    buf.resize(len);
    return buf;
}

// スタートアップフォルダ内の NDGlass.lnk フルパスを取得する
std::wstring GetStartupShortcutPath() {
    PWSTR startupDir = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Startup, 0, nullptr, &startupDir)) || startupDir == nullptr) {
        return {};
    }
    std::wstring path(startupDir);
    CoTaskMemFree(startupDir);

    if (!path.empty() && path.back() != L'\\') {
        path.push_back(L'\\');
    }
    path += kStartupShortcutName;
    return path;
}

// .lnk ショートカットのリンク先パスを読み取る
bool ResolveShortcutTargetPath(const std::wstring& lnkPath, std::wstring& outTargetPath) {
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool needCoUninit = (coHr == S_OK || coHr == S_FALSE);
    if (FAILED(coHr) && coHr != RPC_E_CHANGED_MODE) {
        return false;
    }

    bool ok = false;
    IShellLinkW* shellLink = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shellLink))) &&
        shellLink != nullptr) {
        IPersistFile* persistFile = nullptr;
        if (SUCCEEDED(shellLink->QueryInterface(IID_PPV_ARGS(&persistFile))) && persistFile != nullptr) {
            if (SUCCEEDED(persistFile->Load(lnkPath.c_str(), STGM_READ))) {
                wchar_t targetBuf[MAX_PATH] = {};
                if (SUCCEEDED(shellLink->GetPath(targetBuf, MAX_PATH, nullptr, SLGP_RAWPATH)) &&
                    targetBuf[0] != L'\0') {
                    outTargetPath = targetBuf;
                    ok = true;
                }
            }
            persistFile->Release();
        }
        shellLink->Release();
    }

    if (needCoUninit) {
        CoUninitialize();
    }
    return ok;
}

// 指定パスへの書き込みが可能か簡易チェックする
bool CanWriteFileAt(const std::wstring& filePath) {
    const DWORD attrs = GetFileAttributesW(filePath.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        if ((attrs & FILE_ATTRIBUTE_READONLY) != 0) {
            return false;
        }
        HANDLE h = CreateFileW(
            filePath.c_str(),
            GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr
        );
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            return true;
        }
        return false;
    }

    // 新規作成テスト後に即削除して書き込み権限を確認
    HANDLE h = CreateFileW(
        filePath.c_str(),
        GENERIC_WRITE,
        FILE_SHARE_READ,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE,
        nullptr
    );
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return true;
    }
    return false;
}

} // namespace

std::wstring NormalizeAppRuleProcessName(const std::wstring& raw) {
    size_t start = 0;
    size_t end = raw.size();
    const auto isTrimSpace = [](wchar_t ch) {
        return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
    };
    while (start < end && isTrimSpace(raw[start])) {
        ++start;
    }
    while (end > start && isTrimSpace(raw[end - 1])) {
        --end;
    }
    if (start >= end) {
        return {};
    }

    std::wstring s = raw.substr(start, end - start);

    // 1. ショートカットのリンク先等（"C:\...\chrome.exe" --profile...）から実行ファイル部分のみを抽出
    if (!s.empty() && s.front() == L'"') {
        const size_t closeQuote = s.find(L'"', 1);
        if (closeQuote != std::wstring::npos) {
            s = s.substr(1, closeQuote - 1);
        } else {
            s.erase(0, 1);
        }
    } else {
        // 引用符なしの引数付きパス（C:\...\chrome.exe --flag 等）は ".exe" の直後が区切りならそこで切る
        const std::wstring lower = ToLowerAsciiForKey(s);
        size_t pos = 0;
        while ((pos = lower.find(L".exe", pos)) != std::wstring::npos) {
            const size_t afterExe = pos + 4;
            if (afterExe == lower.size() ||
                lower[afterExe] == L' ' ||
                lower[afterExe] == L'\t' ||
                lower[afterExe] == L'"') {
                s.resize(afterExe);
                break;
            }
            pos = afterExe;
        }
    }

    const size_t slashPos = s.find_last_of(L"\\/");
    if (slashPos != std::wstring::npos) {
        s = s.substr(slashPos + 1);
    }

    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        if (ch < 0x20 || ch == L'|' || ch == L'"' || ch == 0x200B || ch == 0xFEFF) {
            continue;
        }
        if (ch >= L'A' && ch <= L'Z') {
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
        out.push_back(ch);
        if (out.size() >= 120) {
            break;
        }
    }

    // 制御文字・引用符除去後に残った前後空白も確実にトリム
    size_t outStart = 0;
    size_t outEnd = out.size();
    while (outStart < outEnd && (out[outStart] == L' ' || out[outStart] == L'\t')) {
        ++outStart;
    }
    while (outEnd > outStart && (out[outEnd - 1] == L' ' || out[outEnd - 1] == L'\t')) {
        --outEnd;
    }
    return out.substr(outStart, outEnd - outStart);
}

std::wstring SanitizeAppRuleDisplayName(const std::wstring& raw) {
    std::wstring cleaned;
    cleaned.reserve((std::min)(raw.size(), static_cast<size_t>(120)));
    for (wchar_t ch : raw) {
        // 制御文字・INI 区切り文字・Zero-Width Space / BOM を除去
        if (ch < 0x20 || ch == L'|' || ch == 0x200B || ch == 0xFEFF) {
            continue;
        }
        cleaned.push_back(ch);
        if (cleaned.size() >= 120) {
            break;
        }
    }
    size_t start = 0;
    size_t end = cleaned.size();
    while (start < end && (cleaned[start] == L' ' || cleaned[start] == L'\t')) {
        ++start;
    }
    while (end > start && (cleaned[end - 1] == L' ' || cleaned[end - 1] == L'\t')) {
        --end;
    }
    return cleaned.substr(start, end - start);
}

std::wstring NormalizeAppRuleAppId(const std::wstring& raw) {
    std::wstring cleaned = SanitizeAppRuleDisplayName(raw);
    return ToLowerAsciiForKey(cleaned);
}

std::wstring GetExecutablePath() {
    std::vector<wchar_t> buffer(MAX_PATH, L'\0');
    while (true) {
        const DWORD copied = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (copied == 0) {
            return {};
        }
        if (copied < buffer.size() - 1) {
            return std::wstring(buffer.data(), copied);
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::wstring GetConfigFilePath() {
    // 実行中に EXE の配置場所は変わらないため、初回のみ書き込み可否を判定してキャッシュする
    static const std::wstring cachedPath = []() -> std::wstring {
        // 優先: EXE と同じフォルダの NDGlass.ini（UClock と同じポータブル運用）
        const std::wstring exePath = GetExecutablePath();
        if (!exePath.empty()) {
            const std::wstring portableIni = GetDirectoryName(exePath) + L"\\NDGlass.ini";
            if (CanWriteFileAt(portableIni)) {
                return portableIni;
            }
        }

        // フォールバック: Program Files 等で書き込み不可の場合は %APPDATA%\NDGlass\NDGlass.ini
        PWSTR appDataPath = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appDataPath)) && appDataPath != nullptr) {
            const std::wstring dir = std::wstring(appDataPath) + L"\\NDGlass";
            CoTaskMemFree(appDataPath);
            CreateDirectoryW(dir.c_str(), nullptr);
            return dir + L"\\NDGlass.ini";
        }

        return L"NDGlass.ini";
    }();
    return cachedPath;
}

AppConfig LoadConfigFromPath(const std::wstring& path) {
    AppConfig config;

    const int minGain = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyMinGain, kDefaultMinGainPercent, path.c_str())
    );
    const int maxGain = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyMaxGain, kDefaultMaxGainPercent, path.c_str())
    );
    const int gain = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyGain, kHardMaxGainPercent, path.c_str())
    );
    const int enabled = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyEnabled, 1, path.c_str())
    );
    const int lastNonFull = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyLastNonFull, kDefaultToggleGainPercent, path.c_str())
    );
    const int step = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyStep, kDefaultStepPercent, path.c_str())
    );
    const int smooth = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeySmooth, 1, path.c_str())
    );
    const int fullscreenBypass = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyFullscreenBypass, 0, path.c_str())
    );
    wchar_t trayStyleBuf[32]{};
    GetPrivateProfileStringW(kIniSection, kIniKeyTrayIconStyle, L"original", trayStyleBuf, ARRAYSIZE(trayStyleBuf), path.c_str());
    const int appRulesEnabled = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAppRulesEnabled, 1, path.c_str())
    );
    const int showAppRuleInContextMenu = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyShowAppRuleInContextMenu, 1, path.c_str())
    );
    const int appRulesCount = static_cast<int>(
        GetPrivateProfileIntW(kIniSectionAppRules, kIniKeyAppRulesCount, 0, path.c_str())
    );
    const int autoNdEnabled = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdEnabled, 0, path.c_str())
    );
    const int autoNdLearn = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdLearn, 1, path.c_str())
    );
    const int autoNdLearnTime = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdLearnTime, 1, path.c_str())
    );
    const int autoNdSlowBrighten = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdSlowBrighten, 1, path.c_str())
    );
    const int autoNdTarget = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdTargetApl, kDefaultAutoNdTargetApl, path.c_str())
    );
    const int autoNdLearnedCount = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdLearnedCount, 0, path.c_str())
    );
    wchar_t autoNdOffsetsBuf[256]{};
    GetPrivateProfileStringW(kIniSection, kIniKeyAutoNdTimeOffsets, L"", autoNdOffsetsBuf, ARRAYSIZE(autoNdOffsetsBuf), path.c_str());
    const int autoNdSchedEnabled = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdSchedEnabled, 0, path.c_str())
    );
    const int autoNdStartMin = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdStartMin, kDefaultAutoNdStartMinutes, path.c_str())
    );
    const int autoNdEndMin = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdEndMin, kDefaultAutoNdEndMinutes, path.c_str())
    );
    const int autoNdSolarEnabled = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdSolarEnabled, 0, path.c_str())
    );
    const int autoNdSolarPreset = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyAutoNdSolarPreset, kDefaultSolarPresetIndex, path.c_str())
    );
    wchar_t solarLatBuf[32]{};
    wchar_t solarLonBuf[32]{};
    GetPrivateProfileStringW(kIniSection, kIniKeyAutoNdSolarLat, L"", solarLatBuf, ARRAYSIZE(solarLatBuf), path.c_str());
    GetPrivateProfileStringW(kIniSection, kIniKeyAutoNdSolarLon, L"", solarLonBuf, ARRAYSIZE(solarLonBuf), path.c_str());
    const int idleDimEnabled = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyIdleDimEnabled, 0, path.c_str())
    );
    const int idleDimTimeoutMin = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyIdleDimTimeoutMin, kDefaultIdleDimTimeoutMinutes, path.c_str())
    );
    const int idleDimTargetPct = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyIdleDimTargetPercent, kDefaultIdleDimTargetPercent, path.c_str())
    );
    const int idleDimSkipAudio = static_cast<int>(
        GetPrivateProfileIntW(kIniSection, kIniKeyIdleDimSkipAudio, 1, path.c_str())
    );

    config.minGainPercent = minGain;
    config.maxGainPercent = maxGain;
    config.gainPercent = gain;
    config.lastNonFullGainPercent = lastNonFull;
    config.enabled = (enabled != 0);
    config.stepPercent = step;
    config.smoothTransition = (smooth != 0);
    config.fullscreenBypass = (fullscreenBypass != 0);
    config.trayIconStyle = ParseTrayIconStyle(trayStyleBuf);
    config.appRulesEnabled = (appRulesEnabled != 0);
    config.showAppRuleInContextMenu = (showAppRuleInContextMenu != 0);
    config.appRules.clear();
    const int safeRuleCount = std::clamp(appRulesCount, 0, static_cast<int>(kMaxAppRules));
    for (int i = 0; i < safeRuleCount; ++i) {
        wchar_t keyBuf[32]{};
        std::swprintf(keyBuf, ARRAYSIZE(keyBuf), L"Rule%d", i);
        wchar_t lineBuf[1024]{};
        GetPrivateProfileStringW(kIniSectionAppRules, keyBuf, L"", lineBuf, ARRAYSIZE(lineBuf), path.c_str());
        AppRule parsed;
        if (ParseAppRuleLine(lineBuf, parsed)) {
            config.appRules.push_back(std::move(parsed));
        }
    }

    config.autoNd.enabled = (autoNdEnabled != 0);
    config.autoNd.learnFromWheel = (autoNdLearn != 0);
    config.autoNd.learnTimeOfDay = (autoNdLearnTime != 0);
    config.autoNd.slowBrighten = (autoNdSlowBrighten != 0);
    config.autoNd.targetApl = autoNdTarget;
    config.autoNd.learnedCount = autoNdLearnedCount;
    config.autoNd.timeOffsets = ParseTimeOffsets(autoNdOffsetsBuf);
    config.autoNd.scheduleEnabled = (autoNdSchedEnabled != 0);
    config.autoNd.startMinutes = autoNdStartMin;
    config.autoNd.endMinutes = autoNdEndMin;
    config.autoNd.seasonalSolarEnabled = (autoNdSolarEnabled != 0);
    config.autoNd.solarPresetIndex = autoNdSolarPreset;
    if (solarLatBuf[0] != L'\0') {
        wchar_t* endPtr = nullptr;
        const double parsed = std::wcstod(solarLatBuf, &endPtr);
        if (endPtr != solarLatBuf && std::isfinite(parsed)) {
            config.autoNd.solarLatitude = parsed;
        }
    }
    if (solarLonBuf[0] != L'\0') {
        wchar_t* endPtr = nullptr;
        const double parsed = std::wcstod(solarLonBuf, &endPtr);
        if (endPtr != solarLonBuf && std::isfinite(parsed)) {
            config.autoNd.solarLongitude = parsed;
        }
    }
    config.idleDim.enabled = (idleDimEnabled != 0);
    config.idleDim.timeoutMinutes = idleDimTimeoutMin;
    config.idleDim.targetPercent = idleDimTargetPct;
    config.idleDim.skipWhenAudioPlaying = (idleDimSkipAudio != 0);

    config = SanitizeConfig(config);
    return config;
}

AppConfig LoadConfig() {
    const std::wstring path = GetConfigFilePath();
    AppConfig config = LoadConfigFromPath(path);
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        g_lastPersistedConfig = config;
        g_hasPersistedConfig = true;
    } else {
        g_hasPersistedConfig = false;
    }

    return config;
}

bool SaveConfigToPath(const std::wstring& path, const AppConfig& config) {
    const AppConfig safe = SanitizeConfig(config);

    bool ok = true;
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyMinGain, std::to_wstring(safe.minGainPercent).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyMaxGain, std::to_wstring(safe.maxGainPercent).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyGain, std::to_wstring(safe.gainPercent).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyEnabled, safe.enabled ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyLastNonFull, std::to_wstring(safe.lastNonFullGainPercent).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyStep, std::to_wstring(safe.stepPercent).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeySmooth, safe.smoothTransition ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyFullscreenBypass, safe.fullscreenBypass ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyTrayIconStyle, FormatTrayIconStyle(safe.trayIconStyle), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAppRulesEnabled, safe.appRulesEnabled ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyShowAppRuleInContextMenu, safe.showAppRuleInContextMenu ? L"1" : L"0", path.c_str()) != FALSE);
    // 旧ルール残存を防ぐため [AppRules] セクションをクリアしてから書き直す
    WritePrivateProfileStringW(kIniSectionAppRules, nullptr, nullptr, path.c_str());
    ok &= (WritePrivateProfileStringW(kIniSectionAppRules, kIniKeyAppRulesCount, std::to_wstring(safe.appRules.size()).c_str(), path.c_str()) != FALSE);
    for (size_t i = 0; i < safe.appRules.size(); ++i) {
        wchar_t keyBuf[32]{};
        std::swprintf(keyBuf, ARRAYSIZE(keyBuf), L"Rule%zu", i);
        const std::wstring line = FormatAppRuleLine(safe.appRules[i]);
        ok &= (WritePrivateProfileStringW(kIniSectionAppRules, keyBuf, line.c_str(), path.c_str()) != FALSE);
    }
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdEnabled, safe.autoNd.enabled ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdLearn, safe.autoNd.learnFromWheel ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdLearnTime, safe.autoNd.learnTimeOfDay ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdSlowBrighten, safe.autoNd.slowBrighten ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdTargetApl, std::to_wstring(safe.autoNd.targetApl).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdLearnedCount, std::to_wstring(safe.autoNd.learnedCount).c_str(), path.c_str()) != FALSE);
    const std::wstring offsetsStr = FormatTimeOffsets(safe.autoNd.timeOffsets);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdTimeOffsets, offsetsStr.c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdSchedEnabled, safe.autoNd.scheduleEnabled ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdStartMin, std::to_wstring(safe.autoNd.startMinutes).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdEndMin, std::to_wstring(safe.autoNd.endMinutes).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdSolarEnabled, safe.autoNd.seasonalSolarEnabled ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdSolarPreset, std::to_wstring(safe.autoNd.solarPresetIndex).c_str(), path.c_str()) != FALSE);
    {
        wchar_t latStr[32]{};
        wchar_t lonStr[32]{};
        std::swprintf(latStr, ARRAYSIZE(latStr), L"%.3f", safe.autoNd.solarLatitude);
        std::swprintf(lonStr, ARRAYSIZE(lonStr), L"%.3f", safe.autoNd.solarLongitude);
        ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdSolarLat, latStr, path.c_str()) != FALSE);
        ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyAutoNdSolarLon, lonStr, path.c_str()) != FALSE);
    }
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyIdleDimEnabled, safe.idleDim.enabled ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyIdleDimTimeoutMin, std::to_wstring(safe.idleDim.timeoutMinutes).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyIdleDimTargetPercent, std::to_wstring(safe.idleDim.targetPercent).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyIdleDimSkipAudio, safe.idleDim.skipWhenAudioPlaying ? L"1" : L"0", path.c_str()) != FALSE);
    return ok;
}

bool SaveConfig(const AppConfig& config, bool forceWrite) {
    const std::wstring path = GetConfigFilePath();
    const AppConfig safe = SanitizeConfig(config);

    // 既存 INI と内容が完全一致する場合は不要なディスク書き込みをスキップする
    if (!forceWrite && g_hasPersistedConfig &&
        EqualsConfig(safe, g_lastPersistedConfig) &&
        GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }

    const bool ok = SaveConfigToPath(path, safe);
    if (ok) {
        g_lastPersistedConfig = safe;
        g_hasPersistedConfig = true;
    }
    return ok;
}

const AppRule* FindMatchingAppRule(
    const std::vector<AppRule>& rules,
    bool appRulesEnabled,
    const std::wstring& processNameLower,
    const std::wstring& appIdLower,
    bool isMaximizedOrFullscreen
) {
    if (!appRulesEnabled) {
        return nullptr;
    }
    // 1. AppUserModelID 指定の具体的なルール（PWA / Store アプリ）を最優先で厳密一致判定
    if (!appIdLower.empty()) {
        for (const auto& rule : rules) {
            if (!rule.enabled || rule.appId.empty() || rule.appId != appIdLower) {
                continue;
            }
            const bool trigOk = (rule.trigger == AppRuleTrigger::ForegroundAlways) ||
                isMaximizedOrFullscreen;
            if (trigOk) {
                return &rule;
            }
        }
        return nullptr;
    }
    // 2. 独立 PWA / Store アプリでなければ、プロセス名一致の通常ルールを評価する
    for (const auto& rule : rules) {
        if (!rule.enabled || !rule.appId.empty() || rule.processName != processNameLower) {
            continue;
        }
        const bool trigOk = (rule.trigger == AppRuleTrigger::ForegroundAlways) ||
            isMaximizedOrFullscreen;
        if (trigOk) {
            return &rule;
        }
    }
    return nullptr;
}

bool IsAutoStartEnabled() {
    const std::wstring lnkPath = GetStartupShortcutPath();
    if (lnkPath.empty()) {
        return false;
    }
    const DWORD attrs = GetFileAttributesW(lnkPath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }

    const std::wstring exePath = GetExecutablePath();
    if (exePath.empty()) {
        return true;
    }

    // フォルダ移動後に古い場所を指すショートカットが残っている場合は未登録扱いとする
    std::wstring targetPath;
    if (!ResolveShortcutTargetPath(lnkPath, targetPath)) {
        return false;
    }
    const std::wstring normTarget = NormalizeFullPath(targetPath);
    const std::wstring normExpected = NormalizeFullPath(exePath);
    return (_wcsicmp(normTarget.c_str(), normExpected.c_str()) == 0);
}

bool SetAutoStartEnabled(bool enable) {
    const std::wstring lnkPath = GetStartupShortcutPath();
    if (lnkPath.empty()) {
        return false;
    }

    if (!enable) {
        const DWORD attrs = GetFileAttributesW(lnkPath.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            return true;
        }
        return DeleteFileW(lnkPath.c_str()) != FALSE;
    }

    const std::wstring exePath = GetExecutablePath();
    if (exePath.empty()) {
        return false;
    }

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool needCoUninit = (coHr == S_OK || coHr == S_FALSE);
    if (FAILED(coHr) && coHr != RPC_E_CHANGED_MODE) {
        return false;
    }

    bool succeeded = false;
    IShellLinkW* shellLink = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&shellLink))) &&
        shellLink != nullptr) {
        shellLink->SetPath(exePath.c_str());
        shellLink->SetIconLocation(exePath.c_str(), 0);

        const std::wstring workDir = GetDirectoryName(exePath);
        if (!workDir.empty()) {
            shellLink->SetWorkingDirectory(workDir.c_str());
        }
        shellLink->SetDescription(L"NDGlass - Windows 11 HDR 可変 ND フィルター");

        IPersistFile* persistFile = nullptr;
        if (SUCCEEDED(shellLink->QueryInterface(IID_PPV_ARGS(&persistFile))) && persistFile != nullptr) {
            succeeded = SUCCEEDED(persistFile->Save(lnkPath.c_str(), TRUE));
            persistFile->Release();
        }
        shellLink->Release();
    }

    if (needCoUninit) {
        CoUninitialize();
    }
    return succeeded;
}

namespace {

bool ReadPersonalizeLightThemeFlag(const wchar_t* valueName) {
    // 読み取り専用で Windows のテーマ設定を参照（書き込み一切なし）
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0,
            KEY_QUERY_VALUE,
            &hKey
        ) != ERROR_SUCCESS) {
        return false;
    }

    DWORD value = 1;
    DWORD size = sizeof(value);
    const LONG result = RegQueryValueExW(
        hKey,
        valueName,
        nullptr,
        nullptr,
        reinterpret_cast<LPBYTE>(&value),
        &size
    );
    RegCloseKey(hKey);

    return (result == ERROR_SUCCESS && value == 0);
}

} // namespace

bool IsSystemDarkMode() {
    return ReadPersonalizeLightThemeFlag(L"AppsUseLightTheme");
}

bool IsSystemTaskbarDarkMode() {
    return ReadPersonalizeLightThemeFlag(L"SystemUsesLightTheme");
}

} // namespace ndglass
