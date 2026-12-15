#include "config.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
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

constexpr wchar_t kStartupShortcutName[] = L"NDGlass.lnk";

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

AppConfig LoadConfig() {
    AppConfig config;
    const std::wstring path = GetConfigFilePath();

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

    config.minGainPercent = std::clamp(minGain, kHardMinGainPercent, kMaxAllowedMinGainPercent);
    config.maxGainPercent = std::clamp(maxGain, kMinAllowedMaxGainPercent, kHardMaxGainPercent);
    if (config.minGainPercent >= config.maxGainPercent) {
        config.minGainPercent = config.maxGainPercent - 1;
    }

    config.gainPercent = std::clamp(gain, config.minGainPercent, kHardMaxGainPercent);
    if (config.gainPercent > config.maxGainPercent && config.gainPercent < kHardMaxGainPercent) {
        config.gainPercent = config.maxGainPercent;
    }

    const int maxToggle = std::max(config.minGainPercent, std::min(config.maxGainPercent, kHardMaxGainPercent - 5));
    config.lastNonFullGainPercent = std::clamp(lastNonFull, config.minGainPercent, maxToggle);
    config.enabled = (enabled != 0);
    config.stepPercent = std::clamp(step, 1, 25);
    config.smoothTransition = (smooth != 0);

    return config;
}

bool SaveConfig(const AppConfig& config) {
    const std::wstring path = GetConfigFilePath();

    int safeMin = std::clamp(config.minGainPercent, kHardMinGainPercent, kMaxAllowedMinGainPercent);
    int safeMax = std::clamp(config.maxGainPercent, kMinAllowedMaxGainPercent, kHardMaxGainPercent);
    if (safeMin >= safeMax) {
        safeMin = safeMax - 1;
    }

    const int safeGain = std::clamp(config.gainPercent, safeMin, kHardMaxGainPercent);
    const int maxToggle = std::max(safeMin, std::min(safeMax, kHardMaxGainPercent - 5));
    const int safeLast = std::clamp(config.lastNonFullGainPercent, safeMin, maxToggle);
    const int safeStep = std::clamp(config.stepPercent, 1, 25);

    bool ok = true;
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyMinGain, std::to_wstring(safeMin).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyMaxGain, std::to_wstring(safeMax).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyGain, std::to_wstring(safeGain).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyEnabled, config.enabled ? L"1" : L"0", path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyLastNonFull, std::to_wstring(safeLast).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeyStep, std::to_wstring(safeStep).c_str(), path.c_str()) != FALSE);
    ok &= (WritePrivateProfileStringW(kIniSection, kIniKeySmooth, config.smoothTransition ? L"1" : L"0", path.c_str()) != FALSE);
    return ok;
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
