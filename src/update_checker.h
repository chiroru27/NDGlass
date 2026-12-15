#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>

// GitHub Releases API を使った手動アップデート確認 & 安全な ZIP ダウンロード（自動通信なし）

namespace ndglass {

constexpr wchar_t kAppVersion[] = L"1.0.0";
constexpr wchar_t kRepoUrl[] = L"https://github.com/chiroru27/NDGlass";
constexpr wchar_t kReleasesUrl[] = L"https://github.com/chiroru27/NDGlass/releases";

struct UpdateCheckResult {
    bool success = false;
    bool hasUpdate = false;
    std::wstring latestTag;
    std::wstring releaseUrl;
    std::wstring assetName;
    std::wstring assetDownloadUrl;
    std::wstring errorMessage;
};

// 進行中の WinHTTP リクエストを別スレッドから安全かつ即座に中断するためのキャンセル制御
class UpdateCancelContext {
public:
    UpdateCancelContext() = default;
    ~UpdateCancelContext() = default;

    UpdateCancelContext(const UpdateCancelContext&) = delete;
    UpdateCancelContext& operator=(const UpdateCancelContext&) = delete;

    // キャンセル状態を初期化する（ワーカー起動前に UI スレッドから呼ぶ）
    void Reset();

    // キャンセルを要求し、進行中の WinHTTP リクエストハンドルがあれば即座に閉じて待機を中断する
    void Cancel();

    bool IsCancelled() const { return cancelled_.load(); }

    // 内部実装用: リクエストハンドルを登録（既にキャンセル済みなら即閉じて false を返す）
    bool AttachRequest(void* hRequest);

    // 内部実装用: 登録済みリクエストハンドルを安全に閉じる（Cancel() との二重クローズを防止）
    void CloseAttachedRequest(void* hRequest);

private:
    std::atomic<bool> cancelled_{ false };
    std::mutex mutex_;
    void* activeRequest_ = nullptr;
};

// GitHub Releases API から最新リリース情報を同期取得し、現在バージョンと比較する
UpdateCheckResult CheckLatestReleaseSync(
    const std::wstring& currentVersion = kAppVersion,
    UpdateCancelContext* cancelCtx = nullptr
);

// 指定 HTTPS URL のファイルを一時ファイル (.part) 経由で安全にダウンロードする
bool DownloadFileWithProgressSync(
    const std::wstring& url,
    const std::wstring& destPath,
    UpdateCancelContext& cancelCtx,
    std::function<void(int percent, uint64_t receivedBytes, uint64_t totalBytes)> onProgress,
    std::wstring& outError
);

// Windows 標準の「名前を付けて保存」ダイアログで ZIP 保存先を選択させる
bool PromptSaveZipPath(
    HWND ownerHwnd,
    const std::wstring& defaultFileName,
    std::wstring& outPath
);

} // namespace ndglass
