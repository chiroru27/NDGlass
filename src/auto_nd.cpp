#include "auto_nd.h"
#include "fluent_menu.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <audiopolicy.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <roapi.h>
#include <shobjidl.h>
#include <winstring.h>
#include <wrl/client.h>

#include <windows.graphics.capture.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>

using Microsoft::WRL::ComPtr;
namespace WGC = ABI::Windows::Graphics::Capture;
namespace WGD = ABI::Windows::Graphics::DirectX;
namespace WGD3D = ABI::Windows::Graphics::DirectX::Direct3D11;

namespace ndglass {

namespace {

int NormalizeScheduleMinutes(int minutes) {
    minutes = std::clamp(minutes, 0, 23 * 60 + 30);
    return (minutes / 30) * 30;
}

int GetCurrentMinuteOfDay() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return static_cast<int>(st.wHour) * 60 + static_cast<int>(st.wMinute);
}

double SanitizeTimeOffsetValue(double v) {
    if (!std::isfinite(v)) {
        return 0.0;
    }
    const double clamped = std::clamp(v, -kMaxAutoNdTimeOffset, kMaxAutoNdTimeOffset);
    const double rounded = std::round(clamped * 10.0) / 10.0;
    return (std::fabs(rounded) < 0.05) ? 0.0 : rounded;
}

// 1 日の経過分 (0..1440) から 3 時間刻み 8 点コサイン補間の前後スロットと重み (w0, w1) を計算する
void ComputeTimeSlotWeights(double minuteOfDay, int& outIdx0, int& outIdx1, double& outW0, double& outW1) {
    double normMin = std::fmod(minuteOfDay, 1440.0);
    if (normMin < 0.0) {
        normMin += 1440.0;
    }
    const double pos = normMin / 180.0; // 0.0 .. 8.0
    const double floorPos = std::floor(pos);
    outIdx0 = static_cast<int>(floorPos) % kAutoNdTimeSlotCount;
    outIdx1 = (outIdx0 + 1) % kAutoNdTimeSlotCount;
    const double frac = pos - floorPos;
    constexpr double kPi = 3.14159265358979323846;
    const double t = 0.5 * (1.0 - std::cos(kPi * frac));
    outW0 = 1.0 - t;
    outW1 = t;
}

// 全 8 スロットの平均ズレが ±1.0 以上になったら厳密な整数分だけ targetApl へ吸収し、
// targetApl + offset(t) の和を丸め誤差ゼロで保存する
void RebalanceTimeOffsetsToBase(AutoNdSettings& s) {
    double sumOff = 0.0;
    for (double v : s.timeOffsets) {
        sumOff += v;
    }
    const double meanOff = sumOff / static_cast<double>(kAutoNdTimeSlotCount);
    const int shiftInt = static_cast<int>(std::trunc(meanOff));
    if (shiftInt == 0) {
        return;
    }
    const int prevBase = s.targetApl;
    const int nextBase = std::clamp(prevBase + shiftInt, kMinAutoNdTargetApl, kMaxAutoNdTargetApl);
    const int appliedInt = nextBase - prevBase;
    if (appliedInt == 0) {
        return;
    }
    s.targetApl = nextBase;
    for (double& v : s.timeOffsets) {
        v = SanitizeTimeOffsetValue(v - static_cast<double>(appliedInt));
    }
}

// 現在時刻の前後スロットへ重み配分で delta を加算し、必要に応じて整数シフトで再平衡する
void ApplyTimeOffsetDeltaAndRebalance(AutoNdSettings& s, int minuteOfDay, double delta) {
    double evalMin = static_cast<double>(minuteOfDay);
    if (s.seasonalSolarEnabled) {
        evalMin = MapRealMinuteToEquinoxMinute(evalMin, GetAutoNdSolarTimesToday(s));
    }
    int idx0 = 0;
    int idx1 = 0;
    double w0 = 1.0;
    double w1 = 0.0;
    ComputeTimeSlotWeights(evalMin, idx0, idx1, w0, w1);
    const double norm = (std::max)(0.25, w0 * w0 + w1 * w1);

    s.timeOffsets[static_cast<size_t>(idx0)] = SanitizeTimeOffsetValue(
        s.timeOffsets[static_cast<size_t>(idx0)] + delta * (w0 / norm)
    );
    s.timeOffsets[static_cast<size_t>(idx1)] = SanitizeTimeOffsetValue(
        s.timeOffsets[static_cast<size_t>(idx1)] + delta * (w1 / norm)
    );
    RebalanceTimeOffsetsToBase(s);
}

// プロセス ID から実行ファイルフルパスを取得する
std::wstring GetProcessFullPath(DWORD pid) {
    if (pid == 0) {
        return {};
    }
    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (hProc == nullptr) {
        return {};
    }
    wchar_t pathBuf[MAX_PATH * 2]{};
    DWORD len = ARRAYSIZE(pathBuf);
    std::wstring fullPath;
    if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &len) && len > 0) {
        fullPath.assign(pathBuf, len);
    }
    CloseHandle(hProc);
    return fullPath;
}

// プロセス ID から実行ファイル名（ベース名、例: chrome.exe）を取得する
std::wstring GetProcessBaseName(DWORD pid) {
    const std::wstring fullPath = GetProcessFullPath(pid);
    if (fullPath.empty()) {
        return {};
    }
    const size_t slash = fullPath.find_last_of(L'\\');
    return (slash != std::wstring::npos) ? fullPath.substr(slash + 1) : fullPath;
}

struct UwpChildSearch {
    DWORD hostPid = 0;
    DWORD appPid = 0;
};

BOOL CALLBACK FindUwpChildProc(HWND child, LPARAM lParam) {
    auto* ctx = reinterpret_cast<UwpChildSearch*>(lParam);
    if (ctx == nullptr) {
        return FALSE;
    }
    DWORD childPid = 0;
    GetWindowThreadProcessId(child, &childPid);
    if (childPid != 0 && childPid != ctx->hostPid) {
        ctx->appPid = childPid;
        return FALSE;
    }
    return TRUE;
}

// ウィンドウの実アプリ実行ファイルフルパスを取得（UWP の ApplicationFrameHost にも対応）
std::wstring GetWindowAppFullPath(HWND hwnd) {
    if (hwnd == nullptr) {
        return {};
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    std::wstring fullPath = GetProcessFullPath(pid);
    const size_t slash = fullPath.find_last_of(L'\\');
    const std::wstring base = (slash != std::wstring::npos) ? fullPath.substr(slash + 1) : fullPath;
    if (_wcsicmp(base.c_str(), L"ApplicationFrameHost.exe") == 0) {
        UwpChildSearch search{ pid, 0 };
        EnumChildWindows(hwnd, FindUwpChildProc, reinterpret_cast<LPARAM>(&search));
        if (search.appPid != 0) {
            const std::wstring childPath = GetProcessFullPath(search.appPid);
            if (!childPath.empty()) {
                return childPath;
            }
        }
    }
    return fullPath;
}

// ウィンドウの実アプリ実行ファイル名を取得（UWP の ApplicationFrameHost にも対応）
std::wstring GetWindowAppBaseName(HWND hwnd) {
    const std::wstring fullPath = GetWindowAppFullPath(hwnd);
    if (fullPath.empty()) {
        return {};
    }
    const size_t slash = fullPath.find_last_of(L'\\');
    return (slash != std::wstring::npos) ? fullPath.substr(slash + 1) : fullPath;
}

bool CheckAudioSessionsForExe(IMMDeviceEnumerator* enumerator, const std::wstring& fgExe) {
    if (enumerator == nullptr || fgExe.empty()) {
        return false;
    }

    ComPtr<IMMDevice> device;
    if ((FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) || !device) &&
        (FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || !device)) {
        return false;
    }

    ComPtr<IAudioSessionManager2> mgr;
    if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(mgr.GetAddressOf()))) ||
        !mgr) {
        return false;
    }

    ComPtr<IAudioSessionEnumerator> sessEnum;
    if (FAILED(mgr->GetSessionEnumerator(&sessEnum)) || !sessEnum) {
        return false;
    }

    int count = 0;
    if (FAILED(sessEnum->GetCount(&count)) || count <= 0) {
        return false;
    }

    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> ctrl;
        if (FAILED(sessEnum->GetSession(i, &ctrl)) || !ctrl) {
            continue;
        }
        AudioSessionState state = AudioSessionStateInactive;
        if (FAILED(ctrl->GetState(&state)) || state != AudioSessionStateActive) {
            continue;
        }

        // 先に音声ピークを確認し、実際に発音中のセッションに対してのみプロセス名を取得する
        ComPtr<IAudioMeterInformation> meter;
        float peak = 0.0f;
        if (FAILED(ctrl.As(&meter)) || !meter || FAILED(meter->GetPeakValue(&peak)) || peak <= 0.0005f) {
            continue;
        }

        ComPtr<IAudioSessionControl2> ctrl2;
        if (FAILED(ctrl.As(&ctrl2)) || !ctrl2) {
            continue;
        }
        DWORD sessionPid = 0;
        if (FAILED(ctrl2->GetProcessId(&sessionPid)) || sessionPid == 0) {
            continue;
        }

        // 実行ファイル名一致で判定（Chrome / Edge 等の Audio Service 子プロセスにも対応）
        const std::wstring sessionExe = GetProcessBaseName(sessionPid);
        if (!sessionExe.empty() && _wcsicmp(sessionExe.c_str(), fgExe.c_str()) == 0) {
            return true;
        }
    }

    return false;
}

} // namespace

SolarTimes GetAutoNdSolarTimesToday(const AutoNdSettings& settings) {
    double lat = kDefaultSolarLatitude;
    double lon = kDefaultSolarLongitude;
    ResolveSolarCoordinates(settings.solarPresetIndex, settings.solarLatitude, settings.solarLongitude, lat, lon);
    return ComputeTodaySolarTimes(lat, lon);
}

double ComputeAutoNdTimeOffsetAtMinute(const AutoNdSettings& settings, int minuteOfDay) {
    if (!settings.learnTimeOfDay) {
        return 0.0;
    }
    double evalMin = static_cast<double>(minuteOfDay);
    if (settings.seasonalSolarEnabled) {
        evalMin = MapRealMinuteToEquinoxMinute(evalMin, GetAutoNdSolarTimesToday(settings));
    }
    int idx0 = 0;
    int idx1 = 0;
    double w0 = 1.0;
    double w1 = 0.0;
    ComputeTimeSlotWeights(evalMin, idx0, idx1, w0, w1);
    const double o0 = SanitizeTimeOffsetValue(settings.timeOffsets[static_cast<size_t>(idx0)]);
    const double o1 = SanitizeTimeOffsetValue(settings.timeOffsets[static_cast<size_t>(idx1)]);
    return std::clamp(o0 * w0 + o1 * w1, -kMaxAutoNdTimeOffset, kMaxAutoNdTimeOffset);
}

double GetCurrentAutoNdTimeOffset(const AutoNdSettings& settings) {
    return ComputeAutoNdTimeOffsetAtMinute(settings, GetCurrentMinuteOfDay());
}

int GetEffectiveAutoNdTargetApl(const AutoNdSettings& settings) {
    const double raw = static_cast<double>(settings.targetApl) + GetCurrentAutoNdTimeOffset(settings);
    return std::clamp(static_cast<int>(std::lround(raw)), kMinAutoNdTargetApl, kMaxAutoNdTargetApl);
}

bool IsTransientShellOverlayWindow(HWND hwnd) {
    if (hwnd == nullptr) {
        return false;
    }
    wchar_t cls[128]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) <= 0) {
        return false;
    }
    return (_wcsicmp(cls, L"XamlExplorerHostIslandWindow") == 0 ||
            _wcsicmp(cls, L"MultitaskingViewFrame") == 0 ||
            _wcsicmp(cls, L"TaskSwitcherWnd") == 0 ||
            _wcsicmp(cls, L"TaskSwitcherOverlayWnd") == 0 ||
            _wcsicmp(cls, L"ForegroundStaging") == 0 ||
            _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") == 0 ||
            _wcsicmp(cls, L"Shell_InputSwitchTopLevelWindow") == 0 ||
            _wcsicmp(cls, L"Shell_InputSwitchDismissOverlay") == 0 ||
            _wcsicmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
            _wcsicmp(cls, L"TaskListThumbnailWnd") == 0 ||
            _wcsicmp(cls, L"ApplicationManager_DesktopShellWindow") == 0);
}

namespace {

bool IsShellOrDesktopWindow(HWND hwnd) {
    if (hwnd == nullptr || hwnd == GetDesktopWindow() || hwnd == GetShellWindow()) {
        return true;
    }
    if (IsTransientShellOverlayWindow(hwnd)) {
        return true;
    }
    wchar_t cls[128]{};
    if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) > 0) {
        if (_wcsicmp(cls, L"Progman") == 0 ||
            _wcsicmp(cls, L"WorkerW") == 0 ||
            _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
            _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
            _wcsicmp(cls, L"NotifyIconOverflowWindow") == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

bool IsForegroundWindowFullscreen(HWND* outHwnd) {
    if (outHwnd != nullptr) {
        *outHwnd = nullptr;
    }
    HWND fg = GetForegroundWindow();
    if (fg == nullptr || !IsWindowVisible(fg) || IsIconic(fg) || IsShellOrDesktopWindow(fg)) {
        return false;
    }

    HMONITOR hMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    if (hMon == nullptr) {
        return false;
    }
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) {
        return false;
    }

    RECT rc{};
    if (!GetWindowRect(fg, &rc)) {
        return false;
    }

    // ボーダーレス全画面の 1px 誤差を許容しつつモニター全体を覆っているか判定
    const bool isFs = (rc.left <= mi.rcMonitor.left + 1 &&
                       rc.top <= mi.rcMonitor.top + 1 &&
                       rc.right >= mi.rcMonitor.right - 1 &&
                       rc.bottom >= mi.rcMonitor.bottom - 1);
    if (isFs && outHwnd != nullptr) {
        *outHwnd = fg;
    }
    return isFs;
}

bool IsForegroundAppPlayingAudio(HWND fgHwnd) {
    const std::wstring fgExe = GetWindowAppBaseName(fgHwnd);
    if (fgExe.empty()) {
        return false;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(
            __uuidof(MMDeviceEnumerator),
            nullptr,
            CLSCTX_ALL,
            IID_PPV_ARGS(&enumerator))) ||
        !enumerator) {
        return false;
    }

    return CheckAudioSessionsForExe(enumerator.Get(), fgExe);
}

namespace {

ComPtr<IMMDeviceEnumerator> g_systemAudioEnumerator;

bool CheckDeviceHasPlayingAudio(IMMDevice* device) {
    if (device == nullptr) {
        return false;
    }

    ComPtr<IAudioSessionManager2> mgr;
    if (FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(mgr.GetAddressOf()))) ||
        !mgr) {
        return false;
    }

    ComPtr<IAudioSessionEnumerator> sessEnum;
    if (FAILED(mgr->GetSessionEnumerator(&sessEnum)) || !sessEnum) {
        return false;
    }

    int count = 0;
    if (FAILED(sessEnum->GetCount(&count)) || count <= 0) {
        return false;
    }

    for (int i = 0; i < count; ++i) {
        ComPtr<IAudioSessionControl> ctrl;
        if (FAILED(sessEnum->GetSession(i, &ctrl)) || !ctrl) {
            continue;
        }
        AudioSessionState state = AudioSessionStateInactive;
        if (FAILED(ctrl->GetState(&state)) || state != AudioSessionStateActive) {
            continue;
        }
        ComPtr<IAudioMeterInformation> meter;
        float peak = 0.0f;
        // 静かなシーンや小音量再生でも途切れにくいしきい値 (0.0001f) で発音を検知
        if (SUCCEEDED(ctrl.As(&meter)) && meter && SUCCEEDED(meter->GetPeakValue(&peak)) && peak > 0.0001f) {
            return true;
        }
    }
    return false;
}

} // namespace

void ShutdownSystemAudioCache() {
    g_systemAudioEnumerator.Reset();
}

bool IsSystemPlayingAudio() {
    if (!g_systemAudioEnumerator) {
        if (FAILED(CoCreateInstance(
                __uuidof(MMDeviceEnumerator),
                nullptr,
                CLSCTX_ALL,
                IID_PPV_ARGS(&g_systemAudioEnumerator))) ||
            !g_systemAudioEnumerator) {
            return false;
        }
    }

    IMMDeviceEnumerator* enumerator = g_systemAudioEnumerator.Get();

    // 1. まず既定の再生デバイスを高速確認
    ComPtr<IMMDevice> defaultDev;
    if ((SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &defaultDev)) && defaultDev) ||
        (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &defaultDev)) && defaultDev)) {
        if (CheckDeviceHasPlayingAudio(defaultDev.Get())) {
            return true;
        }
    }

    // 2. 複数出力デバイス環境（別モニター HDMI / USB DAC 等）でアプリ独自出力している場合も確認
    ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &collection)) || !collection) {
        // オーディオサービス再起動等で無効化されていた場合はキャッシュを破棄して次回自動復旧
        g_systemAudioEnumerator.Reset();
        return false;
    }

    UINT devCount = 0;
    if (FAILED(collection->GetCount(&devCount)) || devCount == 0) {
        return false;
    }

    LPWSTR defaultId = nullptr;
    if (defaultDev) {
        defaultDev->GetId(&defaultId);
    }

    bool playing = false;
    for (UINT i = 0; i < devCount; ++i) {
        ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(i, &dev)) || !dev) {
            continue;
        }
        if (defaultId != nullptr) {
            LPWSTR devId = nullptr;
            if (SUCCEEDED(dev->GetId(&devId)) && devId != nullptr) {
                const bool sameAsDefault = (_wcsicmp(defaultId, devId) == 0);
                CoTaskMemFree(devId);
                if (sameAsDefault) {
                    continue;
                }
            }
        }
        if (CheckDeviceHasPlayingAudio(dev.Get())) {
            playing = true;
            break;
        }
    }

    if (defaultId != nullptr) {
        CoTaskMemFree(defaultId);
    }
    return playing;
}

bool EvaluateIdleDimAudioGate(
    bool skipWhenAudioPlaying,
    bool isAlreadyIdleDimmed,
    bool audioPlayingNow,
    ULONGLONG nowTick,
    DWORD silenceHoldMs,
    IdleDimAudioHoldState& state
) {
    if (!skipWhenAudioPlaying) {
        state.Reset();
        return true;
    }
    if (audioPlayingNow) {
        // 音声を検知した時点で連続無音ホールドをリセットする
        state.Reset();
        return false;
    }
    if (isAlreadyIdleDimmed) {
        // すでに省エネ減光中かつ無音継続中ならそのまま維持する
        return true;
    }
    if (!state.silenceTracking) {
        state.silenceTracking = true;
        state.silenceStartTick = nowTick;
    }
    if (nowTick < state.silenceStartTick) {
        state.silenceStartTick = nowTick;
        return false;
    }
    return (nowTick - state.silenceStartTick) >= static_cast<ULONGLONG>(silenceHoldMs);
}

namespace {

// エクスプローラーの通常フォルダウィンドウ（CabinetWClass）のみを許可し、デスクトップやシェル UI への誤反応を防ぐ
bool IsExplorerFolderWindow(HWND hwnd) {
    if (hwnd == nullptr) {
        return false;
    }
    wchar_t cls[64]{};
    return (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) > 0) &&
           (_wcsicmp(cls, L"CabinetWClass") == 0);
}

std::wstring ToLowerAsciiCopy(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& ch : out) {
        if (ch >= L'A' && ch <= L'Z') {
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
    }
    return out;
}

std::wstring CleanWindowTitle(const std::wstring& raw) {
    std::wstring cleaned;
    cleaned.reserve(raw.size());
    for (wchar_t ch : raw) {
        if (ch < 0x20 || ch == L'|' || ch == 0x200B || ch == 0xFEFF) {
            continue;
        }
        cleaned.push_back(ch);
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

std::wstring ReadWindowCleanTitle(HWND hwnd) {
    if (hwnd == nullptr) {
        return {};
    }
    wchar_t buf[512]{};
    const int len = GetWindowTextW(hwnd, buf, ARRAYSIZE(buf));
    if (len <= 0) {
        return {};
    }
    return CleanWindowTitle(std::wstring(buf, static_cast<size_t>(len)));
}

// ウィンドウに紐づく AppUserModelID（PKEY_AppUserModel_ID）を小文字で取得する
std::wstring GetWindowAppUserModelIdLower(HWND hwnd) {
    if (hwnd == nullptr) {
        return {};
    }
    // PKEY_AppUserModel_ID = {9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3}, 5
    static constexpr PROPERTYKEY kPkeyAppUserModelId = {
        { 0x9F4C2855, 0x9F79, 0x4B39, { 0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3 } },
        5
    };
    ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store))) || !store) {
        return {};
    }
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::wstring result;
    if (SUCCEEDED(store->GetValue(kPkeyAppUserModelId, &pv))) {
        if (pv.vt == VT_LPWSTR && pv.pwszVal != nullptr) {
            result = ToLowerAsciiCopy(CleanWindowTitle(pv.pwszVal));
        }
        PropVariantClear(&pv);
    }
    return result;
}

// Store / MSIX アプリや Edge・Chrome の独立 PWA 固有の AppUserModelID か判定する
bool IsDedicatedWebOrStoreAppId(const std::wstring& lowerAumid) {
    if (lowerAumid.empty()) {
        return false;
    }
    return (lowerAumid.find(L'!') != std::wstring::npos) ||
           (lowerAumid.find(L"_crx_") != std::wstring::npos);
}

// 長い説明付き PWA タイトル（例: "Prime Video：映画、TV番組..."）から簡潔な初期表示名を抽出する
std::wstring DeriveFriendlyAppName(const std::wstring& cleanTitle) {
    std::wstring s = cleanTitle;
    const size_t jpColon = s.find(L'\uFF1A'); // 全角コロン '：'
    if (jpColon >= 2 && jpColon != std::wstring::npos) {
        s = s.substr(0, jpColon);
    } else {
        const size_t asciiColon = s.find(L": ");
        if (asciiColon >= 2 && asciiColon != std::wstring::npos) {
            s = s.substr(0, asciiColon);
        }
    }
    s = CleanWindowTitle(s);
    if (s.size() > 40) {
        s.resize(40);
    }
    return s;
}

} // namespace

bool QueryAppInfoForWindow(HWND targetHwnd, ForegroundAppInfo& outInfo) {
    outInfo = ForegroundAppInfo{};
    HWND fg = targetHwnd;
    if (fg == nullptr || !IsWindow(fg) || !IsWindowVisible(fg) || IsIconic(fg) || IsShellOrDesktopWindow(fg)) {
        return false;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) {
        return false;
    }

    // 同一ウィンドウ滞在中（500ms 周期）はプロセス名と AppUserModelID をキャッシュして負荷を抑える
    static HWND cachedHwnd = nullptr;
    static DWORD cachedPid = 0;
    static std::wstring cachedLowerName;
    static std::wstring cachedLowerAppId;

    std::wstring lowerName;
    std::wstring lowerAppId;
    if (fg == cachedHwnd && pid == cachedPid && !cachedLowerName.empty()) {
        lowerName = cachedLowerName;
        lowerAppId = cachedLowerAppId;
    } else {
        lowerName = ToLowerAsciiCopy(GetWindowAppBaseName(fg));
        const std::wstring rawAumid = GetWindowAppUserModelIdLower(fg);
        lowerAppId = IsDedicatedWebOrStoreAppId(rawAumid) ? rawAumid : L"";
        cachedHwnd = fg;
        cachedPid = pid;
        cachedLowerName = lowerName;
        cachedLowerAppId = lowerAppId;
    }
    if (lowerName.empty()) {
        return false;
    }
    if (lowerName == L"explorer.exe" && !IsExplorerFolderWindow(fg)) {
        return false;
    }

    bool isMaxOrFs = (IsZoomed(fg) != FALSE);
    if (!isMaxOrFs) {
        HMONITOR hMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        RECT rc{};
        if (hMon != nullptr && GetMonitorInfoW(hMon, &mi) && GetWindowRect(fg, &rc)) {
            const bool coversMonitor =
                (rc.left <= mi.rcMonitor.left + 1 &&
                 rc.top <= mi.rcMonitor.top + 1 &&
                 rc.right >= mi.rcMonitor.right - 1 &&
                 rc.bottom >= mi.rcMonitor.bottom - 1);
            const bool coversWorkArea =
                (rc.left <= mi.rcWork.left + 2 &&
                 rc.top <= mi.rcWork.top + 2 &&
                 rc.right >= mi.rcWork.right - 2 &&
                 rc.bottom >= mi.rcWork.bottom - 2);
            isMaxOrFs = (coversMonitor || coversWorkArea);
        }
    }

    outInfo.hwnd = fg;
    outInfo.pid = pid;
    outInfo.processNameLower = std::move(lowerName);
    outInfo.appIdLower = std::move(lowerAppId);
    outInfo.isMaximizedOrFullscreen = isMaxOrFs;
    return true;
}

bool QueryForegroundAppInfo(ForegroundAppInfo& outInfo) {
    return QueryAppInfoForWindow(GetForegroundWindow(), outInfo);
}

std::vector<RunningAppEntry> EnumerateRunningWindowApps() {
    struct EnumCtx {
        DWORD selfPid = 0;
        std::vector<RunningAppEntry> entries;
    };
    EnumCtx ctx{ GetCurrentProcessId(), {} };

    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            auto* c = reinterpret_cast<EnumCtx*>(lParam);
            if (c == nullptr || !IsWindowVisible(hwnd) || IsShellOrDesktopWindow(hwnd)) {
                return TRUE;
            }
            // 所有者付き補助ウィンドウやタイトルなし非表示ツールウィンドウを除外
            if (GetWindow(hwnd, GW_OWNER) != nullptr) {
                return TRUE;
            }
            const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if ((exStyle & WS_EX_TOOLWINDOW) != 0) {
                return TRUE;
            }
            const std::wstring cleanTitle = ReadWindowCleanTitle(hwnd);
            if (cleanTitle.empty()) {
                return TRUE;
            }
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid == 0 || pid == c->selfPid) {
                return TRUE;
            }
            const std::wstring fullPath = GetWindowAppFullPath(hwnd);
            if (fullPath.empty()) {
                return TRUE;
            }
            const size_t slash = fullPath.find_last_of(L'\\');
            const std::wstring lower = ToLowerAsciiCopy((slash != std::wstring::npos) ? fullPath.substr(slash + 1) : fullPath);
            if (lower.empty() || lower == L"applicationframehost.exe") {
                return TRUE;
            }
            if (lower == L"explorer.exe" && !IsExplorerFolderWindow(hwnd)) {
                return TRUE;
            }

            // Store / MSIX アプリおよび Edge・Chrome の独立 PWA は AppUserModelID で厳密に別エントリとして列挙
            const std::wstring rawAumid = GetWindowAppUserModelIdLower(hwnd);
            if (IsDedicatedWebOrStoreAppId(rawAumid)) {
                const std::wstring friendly = DeriveFriendlyAppName(cleanTitle);
                const std::wstring label = friendly.empty() ? lower : (friendly + L" (" + lower + L")");
                c->entries.push_back(RunningAppEntry{ lower, rawAumid, friendly, label, fullPath, hwnd });
            } else {
                c->entries.push_back(RunningAppEntry{ lower, L"", L"", lower, fullPath, hwnd });
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx)
    );

    // 先に (processName, appId) でソートして確実に重複排除してから、表示名順へ並べ替える
    std::sort(
        ctx.entries.begin(),
        ctx.entries.end(),
        [](const RunningAppEntry& a, const RunningAppEntry& b) {
            if (a.processNameLower != b.processNameLower) {
                return a.processNameLower < b.processNameLower;
            }
            if (a.appIdLower != b.appIdLower) {
                return a.appIdLower < b.appIdLower;
            }
            return ToLowerAsciiCopy(a.displayLabel) < ToLowerAsciiCopy(b.displayLabel);
        }
    );
    ctx.entries.erase(
        std::unique(
            ctx.entries.begin(),
            ctx.entries.end(),
            [](const RunningAppEntry& a, const RunningAppEntry& b) {
                return a.processNameLower == b.processNameLower &&
                       a.appIdLower == b.appIdLower;
            }
        ),
        ctx.entries.end()
    );
    std::sort(
        ctx.entries.begin(),
        ctx.entries.end(),
        [](const RunningAppEntry& a, const RunningAppEntry& b) {
            return ToLowerAsciiCopy(a.displayLabel) < ToLowerAsciiCopy(b.displayLabel);
        }
    );
    return ctx.entries;
}

namespace {

bool TryBuildUserAppEntryFromWindow(HWND hwnd, DWORD selfPid, RunningAppEntry& outEntry) {
    if (hwnd == nullptr || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsIconic(hwnd) || IsShellOrDesktopWindow(hwnd)) {
        return false;
    }
    if (GetWindow(hwnd, GW_OWNER) != nullptr) {
        return false;
    }
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_TOOLWINDOW) != 0) {
        return false;
    }
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }
    const std::wstring cleanTitle = ReadWindowCleanTitle(hwnd);
    if (cleanTitle.empty()) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == selfPid) {
        return false;
    }
    const std::wstring fullPath = GetWindowAppFullPath(hwnd);
    if (fullPath.empty()) {
        return false;
    }
    const size_t slash = fullPath.find_last_of(L'\\');
    const std::wstring lower = ToLowerAsciiCopy((slash != std::wstring::npos) ? fullPath.substr(slash + 1) : fullPath);
    if (lower.empty() || lower == L"applicationframehost.exe") {
        return false;
    }
    if (lower == L"explorer.exe" && !IsExplorerFolderWindow(hwnd)) {
        return false;
    }

    const std::wstring rawAumid = GetWindowAppUserModelIdLower(hwnd);
    if (IsDedicatedWebOrStoreAppId(rawAumid)) {
        const std::wstring friendly = DeriveFriendlyAppName(cleanTitle);
        const std::wstring label = friendly.empty() ? lower : (friendly + L" (" + lower + L")");
        outEntry = RunningAppEntry{ lower, rawAumid, friendly, label, fullPath, hwnd };
    } else {
        outEntry = RunningAppEntry{ lower, L"", L"", lower, fullPath, hwnd };
    }
    return true;
}

} // namespace

bool QueryTopUserAppEntry(RunningAppEntry& outEntry) {
    outEntry = RunningAppEntry{};
    const DWORD selfPid = GetCurrentProcessId();

    // 最前面ウィンドウが通常アプリなら即採用（トレイ右クリックでタスクバーが前面の場合は Z オーダー走査へ）
    if (TryBuildUserAppEntryFromWindow(GetForegroundWindow(), selfPid, outEntry)) {
        return true;
    }

    struct TopCtx {
        DWORD selfPid = 0;
        bool found = false;
        RunningAppEntry entry;
    };
    TopCtx ctx{ selfPid, false, {} };

    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            auto* c = reinterpret_cast<TopCtx*>(lParam);
            if (c == nullptr) {
                return FALSE;
            }
            if (TryBuildUserAppEntryFromWindow(hwnd, c->selfPid, c->entry)) {
                c->found = true;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx)
    );

    if (ctx.found) {
        outEntry = std::move(ctx.entry);
        return true;
    }
    return false;
}

std::wstring FindRunningAppExecutablePath(const std::wstring& processNameLower) {
    if (processNameLower.empty()) {
        return {};
    }
    struct FindCtx {
        const std::wstring* target;
        std::wstring foundPath;
    };
    FindCtx ctx{ &processNameLower, {} };

    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            auto* c = reinterpret_cast<FindCtx*>(lParam);
            if (c == nullptr || !IsWindowVisible(hwnd)) {
                return TRUE;
            }
            const std::wstring fullPath = GetWindowAppFullPath(hwnd);
            if (fullPath.empty()) {
                return TRUE;
            }
            const size_t slash = fullPath.find_last_of(L'\\');
            const std::wstring lower = ToLowerAsciiCopy((slash != std::wstring::npos) ? fullPath.substr(slash + 1) : fullPath);
            if (lower == *(c->target)) {
                c->foundPath = fullPath;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx)
    );
    return ctx.foundPath;
}

HWND FindRunningAppWindow(const std::wstring& processNameLower, const std::wstring& appIdLower) {
    if (processNameLower.empty() && appIdLower.empty()) {
        return nullptr;
    }
    struct FindWinCtx {
        const std::wstring* proc;
        const std::wstring* appId;
        HWND foundHwnd = nullptr;
    };
    FindWinCtx ctx{ &processNameLower, &appIdLower, nullptr };

    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            auto* c = reinterpret_cast<FindWinCtx*>(lParam);
            if (c == nullptr || !IsWindowVisible(hwnd) || IsShellOrDesktopWindow(hwnd)) {
                return TRUE;
            }
            if (GetWindow(hwnd, GW_OWNER) != nullptr) {
                return TRUE;
            }
            if (!c->appId->empty()) {
                const std::wstring aumid = GetWindowAppUserModelIdLower(hwnd);
                if (aumid != *(c->appId)) {
                    return TRUE;
                }
                c->foundHwnd = hwnd;
                return FALSE;
            }
            const std::wstring fullPath = GetWindowAppFullPath(hwnd);
            if (fullPath.empty()) {
                return TRUE;
            }
            const size_t slash = fullPath.find_last_of(L'\\');
            const std::wstring lower = ToLowerAsciiCopy((slash != std::wstring::npos) ? fullPath.substr(slash + 1) : fullPath);
            if (lower != *(c->proc)) {
                return TRUE;
            }
            c->foundHwnd = hwnd;
            return FALSE;
        },
        reinterpret_cast<LPARAM>(&ctx)
    );
    return ctx.foundHwnd;
}

HICON ExtractWindowSmallIconCopy(HWND hwnd) {
    if (hwnd == nullptr || !IsWindow(hwnd)) {
        return nullptr;
    }
    HICON hIcon = nullptr;
    DWORD_PTR res = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 60, &res) != 0 && res != 0) {
        hIcon = reinterpret_cast<HICON>(res);
    }
    if (hIcon == nullptr && SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL, 0, SMTO_ABORTIFHUNG, 60, &res) != 0 && res != 0) {
        hIcon = reinterpret_cast<HICON>(res);
    }
    if (hIcon == nullptr && SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 60, &res) != 0 && res != 0) {
        hIcon = reinterpret_cast<HICON>(res);
    }
    if (hIcon == nullptr) {
        hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICONSM));
    }
    if (hIcon == nullptr) {
        hIcon = reinterpret_cast<HICON>(GetClassLongPtrW(hwnd, GCLP_HICON));
    }
    if (hIcon == nullptr) {
        return nullptr;
    }
    return CopyIcon(hIcon);
}

struct AutoNdController::AudioCache {
    ComPtr<IMMDeviceEnumerator> enumerator;
    HWND cachedFgHwnd = nullptr;
    DWORD cachedFgPid = 0;
    std::wstring cachedFgExe;
};

struct AutoNdController::WgcImpl {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<WGD3D::IDirect3DDevice> winrtDevice;
    ComPtr<WGC::IGraphicsCaptureItem> item;
    ComPtr<WGC::IDirect3D11CaptureFramePool> framePool;
    ComPtr<WGC::IGraphicsCaptureSession> session;
    ComPtr<ID3D11Texture2D> staging;
    ABI::Windows::Graphics::SizeInt32 poolSize{};
    UINT stagingW = 0;
    UINT stagingH = 0;

    ~WgcImpl() {
        Release();
    }

    void Release() {
        if (session) {
            ComPtr<ABI::Windows::Foundation::IClosable> cl;
            if (SUCCEEDED(session.As(&cl)) && cl) {
                cl->Close();
            }
            session.Reset();
        }
        if (framePool) {
            ComPtr<ABI::Windows::Foundation::IClosable> cl;
            if (SUCCEEDED(framePool.As(&cl)) && cl) {
                cl->Close();
            }
            framePool.Reset();
        }
        item.Reset();
        staging.Reset();
        winrtDevice.Reset();
        context.Reset();
        device.Reset();
        poolSize = {};
        stagingW = 0;
        stagingH = 0;
    }
};

AutoNdController::AutoNdController() = default;

AutoNdController::~AutoNdController() {
    Shutdown();
}

void AutoNdController::Shutdown() {
    ReleaseWgc();
    audioCache_.reset();
    hasValidSample_ = false;
    lastRawP80_ = 0.0;
    lastChangedRatio_ = 0.0;
    lastExactBlackRatio_ = 0.0;
    lastSampleTick_ = 0;
    hasPrevGridLuma_ = false;
    autoDimActive_ = false;
    emergencyPaused_ = false;
    manualPauseUntilTick_ = 0;
    manualAnchorActive_ = false;
    manualAnchorRawP80_ = 0.0;
    manualAnchorSetTick_ = 0;
    pendingLearn_ = false;
    hasManualSessionStart_ = false;
    fullscreenMediaLatched_ = false;
    fullscreenLatchedHwnd_ = nullptr;
    fullscreenManualSuppressedHwnd_ = nullptr;
    fullscreenMotionStreak_ = 0;
    fullscreenBlackStreak_ = 0;
    previewActive_ = false;
}

void AutoNdController::NotifyDisplayChange() {
    ReleaseWgc();
}

void AutoNdController::ApplySettings(const AutoNdSettings& settings) {
    const int prevEffectiveTarget = GetEffectiveAutoNdTargetApl(settings_);
    const bool prevEnabled = settings_.enabled;

    AutoNdSettings safe = settings;
    safe.targetApl = std::clamp(safe.targetApl, kMinAutoNdTargetApl, kMaxAutoNdTargetApl);
    safe.learnedCount = (std::max)(0, safe.learnedCount);
    for (double& off : safe.timeOffsets) {
        off = SanitizeTimeOffsetValue(off);
    }
    safe.startMinutes = NormalizeScheduleMinutes(safe.startMinutes);
    safe.endMinutes = NormalizeScheduleMinutes(safe.endMinutes);
    safe.solarPresetIndex = std::clamp(safe.solarPresetIndex, 0, kSolarPresetCustom);
    safe.solarLatitude = std::clamp(std::isfinite(safe.solarLatitude) ? safe.solarLatitude : kDefaultSolarLatitude, kMinSolarLatitude, kMaxSolarLatitude);
    safe.solarLongitude = std::clamp(std::isfinite(safe.solarLongitude) ? safe.solarLongitude : kDefaultSolarLongitude, kMinSolarLongitude, kMaxSolarLongitude);
    settings_ = safe;

    // 実効目標上限が変化したときやオート ND を OFF→ON へ戻したときは即座に新設定を画面へ効かせる
    if (GetEffectiveAutoNdTargetApl(safe) != prevEffectiveTarget || (!prevEnabled && safe.enabled)) {
        manualAnchorActive_ = false;
        manualAnchorDriftStreak_ = 0;
        manualPauseUntilTick_ = 0;
        shellOverlayResumeTick_ = 0;
        emergencyPaused_ = false;
        pendingLearn_ = false;
        hasManualSessionStart_ = false;
    }

    wasWithinSchedule_ = IsWithinScheduleNow();
    const bool active = IsActivelyRunning();
    if (!active) {
        // 設定画面のプレビュー中やフルスクリーン監視中は WGC を巻き添え解放しない
        if (!previewActive_ && fullscreenLatchedHwnd_ == nullptr) {
            ReleaseWgc();
        }
        autoDimActive_ = false;
        pendingLearn_ = false;
        hasManualSessionStart_ = false;
    }
}

bool IsMinuteWithinAutoNdSchedule(const AutoNdSettings& settings, int minuteOfDay) {
    if (!settings.scheduleEnabled) {
        return true;
    }
    const int wrapped = ((minuteOfDay % 1440) + 1440) % 1440;
    if (settings.startMinutes == settings.endMinutes) {
        return true;
    }
    if (settings.startMinutes < settings.endMinutes) {
        return (wrapped >= settings.startMinutes && wrapped < settings.endMinutes);
    }
    // 日またぎ（例: 19:00 〜 07:00）
    return (wrapped >= settings.startMinutes || wrapped < settings.endMinutes);
}

bool AutoNdController::IsWithinScheduleNow() const {
    if (!settings_.scheduleEnabled) {
        return true;
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const int nowMin = static_cast<int>(st.wHour) * 60 + static_cast<int>(st.wMinute);
    return IsMinuteWithinAutoNdSchedule(settings_, nowMin);
}

void AutoNdController::NotifyManualAdjustment(int prevEffectiveGain, int newEffectiveGain) {
    // 緊急解除後にユーザーが手動で減光方向へ動かした場合は自動制御を再開許可する
    if (emergencyPaused_ && newEffectiveGain < 100 && newEffectiveGain != prevEffectiveGain) {
        emergencyPaused_ = false;
    }
    if (!IsActivelyRunning() || emergencyPaused_) {
        return;
    }
    // 下限・上限での空回し等、実効ゲインが変化していない場合は学習もポーズも行わない
    if (prevEffectiveGain == newEffectiveGain) {
        return;
    }

    const ULONGLONG now = GetTickCount64();
    if (!hasManualSessionStart_) {
        manualSessionStartGain_ = prevEffectiveGain;
        hasManualSessionStart_ = true;
    }

    // 手動操作直後は 2.5 秒間自動制御を止め、さらに同じ画面を見ている間は手動値を尊重する（最大 15 分）
    manualPauseUntilTick_ = now + 2500;
    if (hasValidSample_) {
        manualAnchorActive_ = true;
        manualAnchorRawP80_ = lastRawP80_;
        manualAnchorSetTick_ = now;
        manualAnchorDriftStreak_ = 0;
    }
    autoDimActive_ = false;

    if (settings_.learnFromWheel) {
        // 連続スクロール完了後の実効光量を学習するため 650ms 後に予約（スクロール中は都度延長）
        pendingLearn_ = true;
        pendingLearnAtTick_ = now + 650;
    }
}

void AutoNdController::NotifyEmergencyReset() {
    emergencyPaused_ = true;
    autoDimActive_ = false;
    pendingLearn_ = false;
    hasManualSessionStart_ = false;
    manualAnchorActive_ = false;
    manualAnchorDriftStreak_ = 0;
    manualPauseUntilTick_ = 0;
    shellOverlayResumeTick_ = 0;
}

void AutoNdController::ResetRuntimeLocks() {
    emergencyPaused_ = false;
    manualAnchorActive_ = false;
    manualAnchorDriftStreak_ = 0;
    manualPauseUntilTick_ = 0;
    shellOverlayResumeTick_ = 0;
    pendingLearn_ = false;
    hasManualSessionStart_ = false;
    ResetFullscreenMediaLatch();
}

void AutoNdController::NotifyResumeFromManualToggle(bool dimmerEnabled) {
    if (!dimmerEnabled) {
        pendingLearn_ = false;
        hasManualSessionStart_ = false;
        return;
    }
    if (emergencyPaused_) {
        emergencyPaused_ = false;
    }
    if (IsActivelyRunning()) {
        // トグルで手動復帰した直後に同じ画面で勝手に別値へ飛ばないようアンカーを張る
        const ULONGLONG now = GetTickCount64();
        manualPauseUntilTick_ = now + 2500;
        if (hasValidSample_) {
            manualAnchorActive_ = true;
            manualAnchorRawP80_ = lastRawP80_;
            manualAnchorSetTick_ = now;
            manualAnchorDriftStreak_ = 0;
        }
    }
}

bool AutoNdController::EnsureWgcInitialized() {
    if (wgc_ && wgc_->framePool && wgc_->session) {
        return true;
    }

    const ULONGLONG now = GetTickCount64();
    if (lastInitAttemptTick_ != 0 && (now - lastInitAttemptTick_) < 2000) {
        return false;
    }
    lastInitAttemptTick_ = now;

    ReleaseWgc();

    auto impl = std::make_unique<WgcImpl>();
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr,
        0,
        D3D11_SDK_VERSION,
        &impl->device,
        &fl,
        &impl->context
    );
    if (FAILED(hr) || !impl->device || !impl->context) {
        return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(impl->device.As(&dxgiDevice)) || !dxgiDevice) {
        return false;
    }

    ComPtr<IInspectable> inspDevice;
    if (FAILED(CreateDirect3D11DeviceFromDXGIDevice(dxgiDevice.Get(), &inspDevice)) || !inspDevice ||
        FAILED(inspDevice.As(&impl->winrtDevice)) || !impl->winrtDevice) {
        return false;
    }

    HMONITOR hMon = MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    HSTRING hClassItem = nullptr;
    WindowsCreateString(
        RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem,
        static_cast<UINT32>(std::wcslen(RuntimeClass_Windows_Graphics_Capture_GraphicsCaptureItem)),
        &hClassItem
    );
    ComPtr<IGraphicsCaptureItemInterop> itemInterop;
    hr = RoGetActivationFactory(hClassItem, IID_PPV_ARGS(&itemInterop));
    WindowsDeleteString(hClassItem);
    if (FAILED(hr) || !itemInterop) {
        return false;
    }

    hr = itemInterop->CreateForMonitor(hMon, IID_PPV_ARGS(&impl->item));
    if (FAILED(hr) || !impl->item) {
        return false;
    }

    ABI::Windows::Graphics::SizeInt32 size{};
    if (FAILED(impl->item->get_Size(&size)) || size.Width <= 0 || size.Height <= 0) {
        return false;
    }

    // CreateFreeThreaded により DispatcherQueue 不要で軽量動作するフレームプールを作成
    HSTRING hClassPool = nullptr;
    WindowsCreateString(
        RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool,
        static_cast<UINT32>(std::wcslen(RuntimeClass_Windows_Graphics_Capture_Direct3D11CaptureFramePool)),
        &hClassPool
    );
    ComPtr<WGC::IDirect3D11CaptureFramePoolStatics2> poolStatics2;
    hr = RoGetActivationFactory(hClassPool, IID_PPV_ARGS(&poolStatics2));
    WindowsDeleteString(hClassPool);
    if (FAILED(hr) || !poolStatics2) {
        return false;
    }

    hr = poolStatics2->CreateFreeThreaded(
        impl->winrtDevice.Get(),
        WGD::DirectXPixelFormat_B8G8R8A8UIntNormalized,
        1,
        size,
        &impl->framePool
    );
    if (FAILED(hr) || !impl->framePool) {
        return false;
    }
    impl->poolSize = size;

    hr = impl->framePool->CreateCaptureSession(impl->item.Get(), &impl->session);
    if (FAILED(hr) || !impl->session) {
        return false;
    }

    // Windows 11 枠なしモード（黄色い録画枠を出さない）＋カーソル非表示
    ComPtr<WGC::IGraphicsCaptureSession3> session3;
    if (SUCCEEDED(impl->session.As(&session3)) && session3) {
        session3->put_IsBorderRequired(FALSE);
    }
    ComPtr<WGC::IGraphicsCaptureSession2> session2;
    if (SUCCEEDED(impl->session.As(&session2)) && session2) {
        session2->put_IsCursorCaptureEnabled(FALSE);
    }

    hr = impl->session->StartCapture();
    if (FAILED(hr)) {
        return false;
    }

    wgc_ = std::move(impl);
    return true;
}

void AutoNdController::ReleaseWgc() {
    wgc_.reset();
    hasPrevGridLuma_ = false;
}

bool AutoNdController::IsForegroundAppPlayingAudioCached(HWND fgHwnd) {
    if (fgHwnd == nullptr) {
        return false;
    }
    if (!audioCache_) {
        audioCache_ = std::make_unique<AudioCache>();
    }
    if (!audioCache_->enumerator) {
        if (FAILED(CoCreateInstance(
                __uuidof(MMDeviceEnumerator),
                nullptr,
                CLSCTX_ALL,
                IID_PPV_ARGS(&audioCache_->enumerator))) ||
            !audioCache_->enumerator) {
            return false;
        }
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(fgHwnd, &pid);
    if (fgHwnd != audioCache_->cachedFgHwnd || pid != audioCache_->cachedFgPid || audioCache_->cachedFgExe.empty()) {
        audioCache_->cachedFgHwnd = fgHwnd;
        audioCache_->cachedFgPid = pid;
        audioCache_->cachedFgExe = GetWindowAppBaseName(fgHwnd);
    }
    if (audioCache_->cachedFgExe.empty()) {
        return false;
    }
    return CheckAudioSessionsForExe(audioCache_->enumerator.Get(), audioCache_->cachedFgExe);
}

bool AutoNdController::MeasureCurrentP80(
    double& outP80,
    bool& outNewFrame,
    double* outChangedRatio,
    double* outExactBlackRatio
) {
    outNewFrame = false;
    if (outChangedRatio != nullptr) {
        *outChangedRatio = 0.0;
    }
    if (outExactBlackRatio != nullptr) {
        *outExactBlackRatio = 0.0;
    }
    if (!EnsureWgcInitialized() || wgc_ == nullptr || !wgc_->framePool) {
        return false;
    }

    ComPtr<WGC::IDirect3D11CaptureFrame> frame;
    const HRESULT hr = wgc_->framePool->TryGetNextFrame(&frame);
    if (FAILED(hr)) {
        // セッション切断やデバイスロスト等の致命的エラー時は解放して自動再初期化へ回す
        ReleaseWgc();
        return false;
    }
    if (!frame) {
        // 新しいフレームがまだ届いていない場合は前回値を返す
        if (hasValidSample_) {
            outP80 = lastRawP80_;
            if (outChangedRatio != nullptr) {
                *outChangedRatio = lastChangedRatio_;
            }
            if (outExactBlackRatio != nullptr) {
                *outExactBlackRatio = lastExactBlackRatio_;
            }
            return true;
        }
        return false;
    }

    // バッファ 1 枚のフレームプールが詰まらないよう、関数脱出時にフレームを明示的に Close する
    struct ScopedFrameCloser {
        WGC::IDirect3D11CaptureFrame* f = nullptr;
        ~ScopedFrameCloser() {
            if (f != nullptr) {
                ComPtr<ABI::Windows::Foundation::IClosable> cl;
                if (SUCCEEDED(f->QueryInterface(IID_PPV_ARGS(&cl))) && cl) {
                    cl->Close();
                }
            }
        }
    };
    ScopedFrameCloser frameCloser{ frame.Get() };

    ABI::Windows::Graphics::SizeInt32 contentSize{};
    if (SUCCEEDED(frame->get_ContentSize(&contentSize)) &&
        contentSize.Width > 0 && contentSize.Height > 0 &&
        (contentSize.Width != wgc_->poolSize.Width || contentSize.Height != wgc_->poolSize.Height)) {
        const HRESULT reHr = wgc_->framePool->Recreate(
            wgc_->winrtDevice.Get(),
            WGD::DirectXPixelFormat_B8G8R8A8UIntNormalized,
            1,
            contentSize
        );
        if (SUCCEEDED(reHr)) {
            wgc_->poolSize = contentSize;
            hasPrevGridLuma_ = false;
            // サイズ切替直後のフレームは安全のため破棄し、新サイズの次フレームから計測する
            return false;
        }
        ReleaseWgc();
        return false;
    }

    ComPtr<WGD3D::IDirect3DSurface> surface;
    if (FAILED(frame->get_Surface(&surface)) || !surface) {
        ReleaseWgc();
        return false;
    }

    ComPtr<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess> access;
    if (FAILED(surface.As(&access)) || !access) {
        ReleaseWgc();
        return false;
    }

    ComPtr<ID3D11Texture2D> tex;
    if (FAILED(access->GetInterface(IID_PPV_ARGS(&tex))) || !tex) {
        ReleaseWgc();
        return false;
    }

    D3D11_TEXTURE2D_DESC desc{};
    tex->GetDesc(&desc);
    if (desc.Width == 0 || desc.Height == 0 || desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
        ReleaseWgc();
        return false;
    }

    // サンプリング対象の 18 本の走査線だけを保持する軽量ステージングテクスチャを使用（メモリ・転送量を約 1/100 に削減）
    constexpr int kGridX = 32;
    constexpr int kGridY = 18;
    constexpr int kTotalSamples = kGridX * kGridY;

    if (!wgc_->staging || wgc_->stagingW != desc.Width || wgc_->stagingH != static_cast<UINT>(kGridY)) {
        wgc_->staging.Reset();
        D3D11_TEXTURE2D_DESC sdesc{};
        sdesc.Width = desc.Width;
        sdesc.Height = static_cast<UINT>(kGridY);
        sdesc.MipLevels = 1;
        sdesc.ArraySize = 1;
        sdesc.Format = desc.Format;
        sdesc.SampleDesc.Count = 1;
        sdesc.SampleDesc.Quality = 0;
        sdesc.Usage = D3D11_USAGE_STAGING;
        sdesc.BindFlags = 0;
        sdesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        sdesc.MiscFlags = 0;
        if (FAILED(wgc_->device->CreateTexture2D(&sdesc, nullptr, &wgc_->staging))) {
            ReleaseWgc();
            return false;
        }
        wgc_->stagingW = desc.Width;
        wgc_->stagingH = static_cast<UINT>(kGridY);
    }

    for (int gy = 0; gy < kGridY; ++gy) {
        const UINT py = (desc.Height * (2 * gy + 1)) / (2 * kGridY);
        D3D11_BOX srcBox{};
        srcBox.left = 0;
        srcBox.top = py;
        srcBox.front = 0;
        srcBox.right = desc.Width;
        srcBox.bottom = py + 1;
        srcBox.back = 1;
        wgc_->context->CopySubresourceRegion(
            wgc_->staging.Get(),
            0,
            0,
            static_cast<UINT>(gy),
            0,
            tex.Get(),
            0,
            &srcBox
        );
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(wgc_->context->Map(wgc_->staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        ReleaseWgc();
        return false;
    }
    if (mapped.pData == nullptr || mapped.RowPitch < desc.Width * 4) {
        wgc_->context->Unmap(wgc_->staging.Get(), 0);
        ReleaseWgc();
        return false;
    }

    // 32x18 グリッド（576 点）を間引きサンプリングし、P80 輝度・前フレーム差分・DRM 黒率を同時算出
    double samples[kTotalSamples]{};
    int count = 0;
    int changedCount = 0;
    int exactBlackCount = 0;
    const uint8_t* base = static_cast<const uint8_t*>(mapped.pData);

    for (int gy = 0; gy < kGridY; ++gy) {
        const uint8_t* row = base + static_cast<size_t>(gy) * mapped.RowPitch;
        for (int gx = 0; gx < kGridX; ++gx) {
            const UINT px = (desc.Width * (2 * gx + 1)) / (2 * kGridX);
            const uint8_t* p = row + static_cast<size_t>(px) * 4;
            const double luma = (0.2126 * p[2] + 0.7152 * p[1] + 0.0722 * p[0]) / 255.0;
            if (p[0] == 0 && p[1] == 0 && p[2] == 0) {
                ++exactBlackCount;
            }
            if (hasPrevGridLuma_ && std::fabs(luma - prevGridLuma_[count]) > 0.035) {
                ++changedCount;
            }
            prevGridLuma_[count] = luma;
            samples[count] = luma;
            ++count;
        }
    }
    hasPrevGridLuma_ = (count == kTotalSamples);

    wgc_->context->Unmap(wgc_->staging.Get(), 0);

    if (count > 0) {
        lastChangedRatio_ = static_cast<double>(changedCount) / static_cast<double>(count);
        lastExactBlackRatio_ = static_cast<double>(exactBlackCount) / static_cast<double>(count);
        if (outChangedRatio != nullptr) {
            *outChangedRatio = lastChangedRatio_;
        }
        if (outExactBlackRatio != nullptr) {
            *outExactBlackRatio = lastExactBlackRatio_;
        }
        const int p80Index = std::clamp((count * 80) / 100, 0, count - 1);
        std::nth_element(samples, samples + p80Index, samples + count);
        lastRawP80_ = samples[p80Index] * 100.0;
    } else {
        lastChangedRatio_ = 0.0;
        lastExactBlackRatio_ = 0.0;
        lastRawP80_ = 0.0;
    }
    sampleSeq_ += 1;
    lastSampleTick_ = GetTickCount64();
    hasValidSample_ = true;
    outNewFrame = true;
    outP80 = lastRawP80_;
    return true;
}

AutoNdTickResult AutoNdController::Tick(
    int currentEffectiveGain,
    bool dimmerEnabled,
    bool fullscreenBypassActive,
    int minGain,
    int maxGain
) {
    AutoNdTickResult result{};
    if (!settings_.enabled) {
        return result;
    }

    const bool withinNow = IsWithinScheduleNow();
    if (!withinNow) {
        if (wasWithinSchedule_) {
            wasWithinSchedule_ = false;
            if (!previewActive_ && fullscreenLatchedHwnd_ == nullptr) {
                ReleaseWgc();
            }
            pendingLearn_ = false;
            hasManualSessionStart_ = false;
            manualAnchorActive_ = false;
            result.scheduleStateChanged = true;
            if (autoDimActive_ && dimmerEnabled && !fullscreenBypassActive && currentEffectiveGain < maxGain) {
                autoDimActive_ = false;
                result.requestGainChange = true;
                result.nextGainPercent = maxGain;
            }
        }
        return result;
    }

    if (!wasWithinSchedule_) {
        wasWithinSchedule_ = true;
        result.scheduleStateChanged = true;
    }

    // 一時 OFF・緊急解除リセット後・フルスクリーン一時解除中は自動制御と自動学習を行わない
    if (!dimmerEnabled || fullscreenBypassActive || emergencyPaused_) {
        pendingLearn_ = false;
        hasManualSessionStart_ = false;
        return result;
    }

    const ULONGLONG now = GetTickCount64();

    // アプリスイッチャー（Alt+Tab / タスクビュー）やスタート等の一時シェルオーバーレイ、
    // および自前の実寸ライブ Peek 表示中・閉じた直後（700ms）は WGC 計測・自動調光・アンカー解除を一時停止する
    if (IsTransientShellOverlayWindow(GetForegroundWindow()) || IsFluentLivePeekActive()) {
        shellOverlayResumeTick_ = now + 700;
        if (pendingLearn_ && pendingLearnAtTick_ < shellOverlayResumeTick_) {
            pendingLearnAtTick_ = shellOverlayResumeTick_;
        }
        return result;
    }
    if (shellOverlayResumeTick_ != 0 && now < shellOverlayResumeTick_) {
        if (pendingLearn_ && pendingLearnAtTick_ < shellOverlayResumeTick_) {
            pendingLearnAtTick_ = shellOverlayResumeTick_;
        }
        return result;
    }
    shellOverlayResumeTick_ = 0;

    double rawP80 = 0.0;
    bool isNewFrame = false;
    if (!MeasureCurrentP80(rawP80, isNewFrame)) {
        return result;
    }

    // WGC は減光前の生輝度 (rawP80) を返すため、現在の明るさ (%) と掛けて減光後の実効光量を算出する
    const double effectiveP80 = ComputeEffectiveAutoNdApl(rawP80, currentEffectiveGain);

    // 1. 手動ホイール操作からの自動学習チェック（実効光量ベース・外れ値減衰つきロバスト EMA ＋ 時間帯カーブ学習）
    if (pendingLearn_ && now >= pendingLearnAtTick_) {
        pendingLearn_ = false;
        const int totalDelta = hasManualSessionStart_ ? (currentEffectiveGain - manualSessionStartGain_) : 0;
        hasManualSessionStart_ = false;

        // 学習確定時点の画面生光量をアンカーとして更新し、同一画面での引き戻しを防ぐ
        manualAnchorActive_ = true;
        manualAnchorRawP80_ = rawP80;
        manualAnchorSetTick_ = now;
        manualAnchorDriftStreak_ = 0;

        const double curEffectiveTarget = static_cast<double>(GetEffectiveAutoNdTargetApl(settings_));
        const bool validDarken = (totalDelta < 0 && effectiveP80 >= 8.0 && effectiveP80 < curEffectiveTarget);
        const bool validBrighten = (totalDelta > 0 && effectiveP80 > curEffectiveTarget);
        if (validDarken || validBrighten) {
            if (settings_.learnedCount == 0) {
                // 初回学習は全体基準を即設定し、時間帯オフセットは 0 からスタートする
                settings_.targetApl = std::clamp(
                    static_cast<int>(std::lround(effectiveP80)),
                    kMinAutoNdTargetApl,
                    kMaxAutoNdTargetApl
                );
                settings_.timeOffsets.fill(0.0);
            } else if (!settings_.learnTimeOfDay) {
                const double prevTarget = static_cast<double>(settings_.targetApl);
                const double baseAlpha = (settings_.learnedCount == 1) ? 0.50 : 0.40;
                const double diff = std::fabs(effectiveP80 - prevTarget);
                const double alpha = (diff <= 16.0)
                    ? baseAlpha
                    : std::clamp(baseAlpha * (16.0 / diff), 0.15, baseAlpha);
                const double blended = prevTarget + (effectiveP80 - prevTarget) * alpha;
                settings_.targetApl = std::clamp(
                    static_cast<int>(std::lround(blended)),
                    kMinAutoNdTargetApl,
                    kMaxAutoNdTargetApl
                );
            } else {
                // 時間帯学習 ON: 差分を現在時刻周辺スロットへ反映し、平均ズレは厳密整数シフトで全体基準へ吸収
                const int nowMin = GetCurrentMinuteOfDay();
                const double curTarget = static_cast<double>(settings_.targetApl) +
                                         ComputeAutoNdTimeOffsetAtMinute(settings_, nowMin);
                const double error = effectiveP80 - curTarget;
                const double baseAlpha = (settings_.learnedCount == 1) ? 0.50 : 0.45;
                const double diff = std::fabs(error);
                const double alpha = (diff <= 16.0)
                    ? baseAlpha
                    : std::clamp(baseAlpha * (16.0 / diff), 0.15, baseAlpha);
                ApplyTimeOffsetDeltaAndRebalance(settings_, nowMin, error * alpha);
            }

            settings_.learnedCount += 1;
            result.targetLearned = true;
            result.learnedTargetApl = GetEffectiveAutoNdTargetApl(settings_);
            result.learnedCount = settings_.learnedCount;
        }
        return result;
    }

    // 手動操作直後の猶予期間中は自動調整を止める
    if (now < manualPauseUntilTick_) {
        return result;
    }
    hasManualSessionStart_ = false;

    // 2. 生輝度 (rawP80) と現在時刻の実効目標上限から目標の明るさ (%) を直接算出するフィードフォワード制御
    //    ・rawP80 <= target なら減光不要 (maxGain)
    //    ・rawP80 > target なら rawP80 * (desiredGain / 100) == target となる desiredGain へ 1 回で収束
    const double target = static_cast<double>(GetEffectiveAutoNdTargetApl(settings_));
    int desiredGain = maxGain;
    if (rawP80 > target && rawP80 >= 1.0) {
        const double ratioPercent = (target / rawP80) * 100.0;
        desiredGain = std::clamp(static_cast<int>(std::lround(ratioPercent)), minGain, maxGain);
    }

    // 同じ画面を見続けている間はユーザーの手動調整値を維持し、
    // 操作時より明るい画面へ切り替わったのに自動で明るく引き上げる動きも禁止する（暗画面切替または 15 分で解除）
    if (manualAnchorActive_) {
        constexpr ULONGLONG kManualAnchorTimeoutMs = 15ULL * 60ULL * 1000ULL;
        if ((now - manualAnchorSetTick_) < kManualAnchorTimeoutMs) {
            if (std::fabs(rawP80 - manualAnchorRawP80_) < 12.0) {
                manualAnchorDriftStreak_ = 0;
                return result;
            }
            if (rawP80 > manualAnchorRawP80_ + 12.0 && desiredGain > currentEffectiveGain) {
                manualAnchorDriftStreak_ = 0;
                return result;
            }
            // 単発フレームの一時的な暗転（短時間の Alt+Tab や画面切替アニメ残像）でアンカーを即破棄せず、
            // 2 回連続（約 800ms）で別シーンへ移行したことを確認してから解除する
            manualAnchorDriftStreak_ += 1;
            if (manualAnchorDriftStreak_ < 2) {
                return result;
            }
        }
        manualAnchorActive_ = false;
        manualAnchorDriftStreak_ = 0;
    }

    const int diff = std::abs(desiredGain - currentEffectiveGain);
    const bool snappingToBound =
        (desiredGain == maxGain && currentEffectiveGain < maxGain) ||
        (desiredGain == minGain && currentEffectiveGain > minGain);
    const int deadband = snappingToBound ? 1 : 3;

    if (diff >= deadband) {
        autoDimActive_ = (desiredGain < maxGain);
        result.requestGainChange = true;
        result.nextGainPercent = desiredGain;
    }

    return result;
}

bool AutoNdController::LearnCurrentScreenNow(int currentEffectiveGain, int& outTargetApl, int& outLearnedCount) {
    double rawP80 = 0.0;
    bool isNew = false;
    if (!MeasureCurrentP80(rawP80, isNew)) {
        if (!hasValidSample_) {
            return false;
        }
        rawP80 = lastRawP80_;
    }

    const double effectiveP80 = ComputeEffectiveAutoNdApl(rawP80, currentEffectiveGain);
    const int desiredTarget = std::clamp(
        static_cast<int>(std::lround(effectiveP80)),
        kMinAutoNdTargetApl,
        kMaxAutoNdTargetApl
    );

    if (settings_.learnedCount == 0 || !settings_.learnTimeOfDay) {
        settings_.targetApl = desiredTarget;
        if (settings_.learnedCount == 0) {
            settings_.timeOffsets.fill(0.0);
        }
    } else {
        // 時間帯学習 ON かつ既存基準あり: 共通再平衡ヘルパーで今の時間帯目標を desiredTarget へ即時一致させる
        const int nowMin = GetCurrentMinuteOfDay();
        const double curTarget = static_cast<double>(settings_.targetApl) +
                                 ComputeAutoNdTimeOffsetAtMinute(settings_, nowMin);
        const double error = static_cast<double>(desiredTarget) - curTarget;
        ApplyTimeOffsetDeltaAndRebalance(settings_, nowMin, error);

        // オフセット幅 (±25) に収まりきらない残差があれば全体基準を平行移動してピタッと合わせる
        const int afterEff = GetEffectiveAutoNdTargetApl(settings_);
        const int remainder = desiredTarget - afterEff;
        if (remainder != 0) {
            settings_.targetApl = std::clamp(settings_.targetApl + remainder, kMinAutoNdTargetApl, kMaxAutoNdTargetApl);
        }
    }

    settings_.learnedCount += 1;
    emergencyPaused_ = false;
    manualAnchorActive_ = false;
    manualAnchorDriftStreak_ = 0;
    manualPauseUntilTick_ = GetTickCount64() + 1500;
    pendingLearn_ = false;
    hasManualSessionStart_ = false;

    outTargetApl = GetEffectiveAutoNdTargetApl(settings_);
    outLearnedCount = settings_.learnedCount;

    if (!IsActivelyRunning() && !previewActive_ && fullscreenLatchedHwnd_ == nullptr) {
        ReleaseWgc();
    }
    return true;
}

void AutoNdController::ResetLearning() {
    settings_.targetApl = kDefaultAutoNdTargetApl;
    settings_.learnedCount = 0;
    settings_.timeOffsets.fill(0.0);
    pendingLearn_ = false;
    hasManualSessionStart_ = false;
    manualAnchorActive_ = false;
    manualAnchorDriftStreak_ = 0;
    manualPauseUntilTick_ = 0;
    shellOverlayResumeTick_ = 0;
    emergencyPaused_ = false;
}

bool AutoNdController::SampleOnceForPreview(double& outRawP80) {
    previewActive_ = true;
    double rawP80 = 0.0;
    bool isNew = false;
    const bool ok = MeasureCurrentP80(rawP80, isNew);
    if (ok) {
        outRawP80 = rawP80;
    } else if (hasValidSample_) {
        outRawP80 = lastRawP80_;
    }
    return ok || hasValidSample_;
}

void AutoNdController::EndPreview() {
    previewActive_ = false;
    if (!IsActivelyRunning() && fullscreenLatchedHwnd_ == nullptr) {
        ReleaseWgc();
    }
}

void AutoNdController::ResetFullscreenMediaLatch() {
    fullscreenMediaLatched_ = false;
    fullscreenLatchedHwnd_ = nullptr;
    fullscreenManualSuppressedHwnd_ = nullptr;
    fullscreenMotionStreak_ = 0;
    fullscreenBlackStreak_ = 0;
    if (!IsActivelyRunning() && !previewActive_) {
        ReleaseWgc();
    }
}

void AutoNdController::SuppressFullscreenBypassForCurrentWindow() {
    if (fullscreenLatchedHwnd_ != nullptr) {
        fullscreenManualSuppressedHwnd_ = fullscreenLatchedHwnd_;
    }
    fullscreenMediaLatched_ = false;
    fullscreenMotionStreak_ = 0;
    fullscreenBlackStreak_ = 0;
}

bool AutoNdController::UpdateFullscreenMediaBypassState() {
    // アプリスイッチャー（Alt+Tab / タスクビュー）やスタート等の一時シェル UI 表示中は
    // 現在のバイパス・手動抑制状態を壊さずそのまま維持する
    if (IsTransientShellOverlayWindow(GetForegroundWindow()) || IsFluentLivePeekActive()) {
        return fullscreenMediaLatched_;
    }

    HWND fgHwnd = nullptr;
    if (!IsForegroundWindowFullscreen(&fgHwnd) || fgHwnd == nullptr) {
        if (fullscreenMediaLatched_ || fullscreenMotionStreak_ > 0 || fullscreenBlackStreak_ > 0 ||
            fullscreenLatchedHwnd_ != nullptr || fullscreenManualSuppressedHwnd_ != nullptr) {
            ResetFullscreenMediaLatch();
        }
        return false;
    }

    // フルスクリーン一時解除中にユーザーが手動操作したウィンドウでは、全画面終了まで再バイパスしない
    if (fullscreenManualSuppressedHwnd_ != nullptr && fgHwnd == fullscreenManualSuppressedHwnd_) {
        return false;
    }

    // 同じ全画面ウィンドウ上で一度動画・ゲームと判定したら、全画面解除まで 100% を維持（一時停止対策）
    if (fullscreenMediaLatched_ && fgHwnd == fullscreenLatchedHwnd_) {
        return true;
    }
    if (fgHwnd != fullscreenLatchedHwnd_) {
        fullscreenMediaLatched_ = false;
        fullscreenLatchedHwnd_ = fgHwnd;
        fullscreenManualSuppressedHwnd_ = nullptr;
        fullscreenMotionStreak_ = 0;
        fullscreenBlackStreak_ = 0;
    }

    // 判定 1: 最前面アプリ自身が音声を出力中（Netflix / YouTube / 動画プレイヤー / ゲーム）
    if (IsForegroundAppPlayingAudioCached(fgHwnd)) {
        fullscreenMediaLatched_ = true;
        if (!IsActivelyRunning() && !previewActive_) {
            ReleaseWgc();
        }
        return true;
    }

    // 判定 2: 無音再生の動画・ゲーム、または全画面 DRM 保護映像
    // オート ND 側が直前に取得した新フレームがあればそれを再利用し、フレーム奪い合いと二重計測を防ぐ
    double p80 = 0.0;
    double changedRatio = 0.0;
    double exactBlackRatio = 0.0;
    bool hasFreshFrame = false;

    const ULONGLONG now = GetTickCount64();
    if (sampleSeq_ != lastFsConsumedSeq_ && hasValidSample_ && (now - lastSampleTick_) <= 450) {
        p80 = lastRawP80_;
        changedRatio = lastChangedRatio_;
        exactBlackRatio = lastExactBlackRatio_;
        lastFsConsumedSeq_ = sampleSeq_;
        hasFreshFrame = true;
    } else {
        bool isNew = false;
        if (MeasureCurrentP80(p80, isNew, &changedRatio, &exactBlackRatio) && isNew) {
            lastFsConsumedSeq_ = sampleSeq_;
            hasFreshFrame = true;
        }
    }

    if (!hasFreshFrame) {
        // 新フレーム未到着時は連続カウントを壊さずそのまま待機する
        return false;
    }

    // 全画面 DRM 保護映像の完全黒塗り（RGB 0,0,0 が 90% 以上かつ P80 < 1.0 が 2 回連続）
    if (exactBlackRatio >= 0.90 && p80 < 1.0) {
        fullscreenBlackStreak_ += 1;
        if (fullscreenBlackStreak_ >= 2) {
            fullscreenMediaLatched_ = true;
            if (!IsActivelyRunning() && !previewActive_) {
                ReleaseWgc();
            }
            return true;
        }
    } else {
        fullscreenBlackStreak_ = 0;
    }

    // 映像・ゲームの連続ピクセル変化（12% 以上の領域が 3 フレーム連続で変化）
    if (changedRatio >= 0.12) {
        fullscreenMotionStreak_ += 1;
        if (fullscreenMotionStreak_ >= 3) {
            fullscreenMediaLatched_ = true;
            if (!IsActivelyRunning() && !previewActive_) {
                ReleaseWgc();
            }
            return true;
        }
    } else {
        fullscreenMotionStreak_ = 0;
    }

    return false;
}

} // namespace ndglass
