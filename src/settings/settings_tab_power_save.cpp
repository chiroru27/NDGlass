#include "../settings_window.h"
#include "settings_internal.h"

#include <commctrl.h>
#include <cstdio>
#include <cstdlib>

namespace ndglass {

using namespace settings_internal;

namespace {

constexpr int kIdleTimeoutChoices[] = { 1, 3, 5, 10, 15, 30 };
constexpr int kIdleTimeoutChoiceCount = static_cast<int>(ARRAYSIZE(kIdleTimeoutChoices));

int FindNearestTimeoutIndex(int timeoutMinutes) {
    int bestIdx = 2; // 既定 5 分
    int bestDiff = 10000;
    for (int i = 0; i < kIdleTimeoutChoiceCount; ++i) {
        const int diff = (kIdleTimeoutChoices[i] > timeoutMinutes)
            ? (kIdleTimeoutChoices[i] - timeoutMinutes)
            : (timeoutMinutes - kIdleTimeoutChoices[i]);
        if (diff < bestDiff) {
            bestDiff = diff;
            bestIdx = i;
        }
    }
    return bestIdx;
}

} // namespace

void SettingsWindow::CreatePowerSaveTabControls(HWND hwnd, int pageX, int pageY, int pageW) {
    const auto setFont = [](HWND ctrl, HFONT font) {
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    };

    // ========================================================================
    // タブ 4: 省エネ（無操作時の自動減光）
    // ========================================================================
    powerSaveControls_.clear();
    const auto addPs = [&](HWND h) { powerSaveControls_.push_back(h); return h; };

    const int gx = pageX;
    const int gw = pageW;
    const int ix = gx + Scale(16);

    // 最上部マスターチェックボックス（「アプリ別ルール」「オート ND」タブと共通配置）
    chkIdleDimEnabled_ = addPs(CreateWindowExW(
        0, L"BUTTON", L"省エネを有効にする",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        gx + Scale(4), pageY + Scale(2), gw - Scale(8), Scale(22),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkIdleDimEnabled)), hInstance_, nullptr
    ));
    setFont(chkIdleDimEnabled_, uiFont_);

    const int grpY = pageY + Scale(28);
    grpIdleDim_ = addPs(CreateWindowExW(
        0, L"BUTTON", L"一定時間操作がないときに自動減光",
        WS_CHILD | BS_GROUPBOX,
        gx, grpY, gw, Scale(222),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(grpIdleDim_, uiFont_);

    lblIdleDimTimeout_ = addPs(CreateWindowExW(
        0, L"STATIC", L"開始までの無操作時間:",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        ix, grpY + Scale(28), Scale(168), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblIdleDimTimeout_, uiFont_);

    cmbIdleDimTimeout_ = addPs(CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        ix + Scale(172), grpY + Scale(24), Scale(108), Scale(180),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbIdleDimTimeout)), hInstance_, nullptr
    ));
    setFont(cmbIdleDimTimeout_, uiFont_);
    for (int mins : kIdleTimeoutChoices) {
        wchar_t tbuf[24]{};
        std::swprintf(tbuf, ARRAYSIZE(tbuf), L"%d 分", mins);
        SendMessageW(cmbIdleDimTimeout_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(tbuf));
    }

    lblIdleDimBrightness_ = addPs(CreateWindowExW(
        0, L"STATIC", L"次の暗さまで下げる:",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        ix, grpY + Scale(62), Scale(168), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblIdleDimBrightness_, uiFont_);

    edtIdleDimBrightness_ = addPs(CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_RIGHT,
        ix + Scale(172), grpY + Scale(58), Scale(84), Scale(23),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdEdtIdleDimBrightness)), hInstance_, nullptr
    ));
    setFont(edtIdleDimBrightness_, uiFont_);
    SendMessageW(edtIdleDimBrightness_, EM_LIMITTEXT, 2, 0);

    udIdleDimBrightness_ = addPs(CreateWindowExW(
        0, UPDOWN_CLASSW, L"",
        WS_CHILD | UDS_SETBUDDYINT | UDS_ALIGNRIGHT | UDS_ARROWKEYS | UDS_NOTHOUSANDS,
        0, 0, 0, 0,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdUdIdleDimBrightness)), hInstance_, nullptr
    ));
    SendMessageW(udIdleDimBrightness_, UDM_SETBUDDY, reinterpret_cast<WPARAM>(edtIdleDimBrightness_), 0);
    SendMessageW(udIdleDimBrightness_, UDM_SETRANGE32, static_cast<WPARAM>(kMinIdleDimTargetPercent), static_cast<LPARAM>(kMaxIdleDimTargetPercent));

    lblIdleDimPercent_ = addPs(CreateWindowExW(
        0, L"STATIC", L"%",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        ix + Scale(172) + Scale(88), grpY + Scale(61), Scale(22), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblIdleDimPercent_, uiFont_);

    chkIdleDimSkipAudio_ = addPs(CreateWindowExW(
        0, L"BUTTON", L"音声再生中は暗くしない",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        ix, grpY + Scale(94), gw - Scale(32), Scale(22),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkIdleDimSkipAudio)), hInstance_, nullptr
    ));
    setFont(chkIdleDimSkipAudio_, uiFont_);

    lblIdleDimHint_ = addPs(CreateWindowExW(
        0, L"STATIC",
        L"※ マウス移動やキー入力により元の明るさへ復帰します。\r\n"
        L"※ フルスクリーン表示中、およびアプリ別ルール適用中は作動しません。\r\n"
        L"※ 省エネモードの暗さは全般設定の下限に影響されません。\r\n"
        L"※ 省エネモード中の減光状態は学習対象に含まれません。",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        ix, grpY + Scale(128), gw - Scale(32), Scale(80),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblIdleDimHint_, helpFont_);
}

void SettingsWindow::UpdatePowerSaveUi() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }
    const bool prevSuppress = suppressControlEvents_;
    suppressControlEvents_ = true;

    const bool en = currentIdleDim_.enabled;
    SetCheckboxIfChanged(chkIdleDimEnabled_, en);
    EnableWindowIfChanged(grpIdleDim_, en);
    if (cmbIdleDimTimeout_ != nullptr) {
        const int tIdx = FindNearestTimeoutIndex(currentIdleDim_.timeoutMinutes);
        SetComboSelIfChanged(cmbIdleDimTimeout_, tIdx);
        EnableWindowIfChanged(cmbIdleDimTimeout_, en);
    }
    const int safePct = ClampInt(currentIdleDim_.targetPercent, kMinIdleDimTargetPercent, kMaxIdleDimTargetPercent);
    const bool editFocused = (edtIdleDimBrightness_ != nullptr && GetFocus() == edtIdleDimBrightness_);
    if (edtIdleDimBrightness_ != nullptr) {
        if (!editFocused) {
            wchar_t pbuf[16]{};
            std::swprintf(pbuf, ARRAYSIZE(pbuf), L"%d", safePct);
            SetWindowTextIfChanged(edtIdleDimBrightness_, pbuf);
        }
        EnableWindowIfChanged(edtIdleDimBrightness_, en);
    }
    if (udIdleDimBrightness_ != nullptr) {
        if (!editFocused) {
            SendMessageW(udIdleDimBrightness_, UDM_SETPOS32, 0, static_cast<LPARAM>(safePct));
        }
        EnableWindowIfChanged(udIdleDimBrightness_, en);
    }
    EnableWindowIfChanged(lblIdleDimPercent_, en);
    SetCheckboxIfChanged(chkIdleDimSkipAudio_, currentIdleDim_.skipWhenAudioPlaying);
    EnableWindowIfChanged(chkIdleDimSkipAudio_, en);
    EnableWindowIfChanged(lblIdleDimTimeout_, en);
    EnableWindowIfChanged(lblIdleDimBrightness_, en);
    EnableWindowIfChanged(lblIdleDimHint_, en);

    suppressControlEvents_ = prevSuppress;
}

void SettingsWindow::CommitPowerSaveFromControls(bool normalizeText) {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }
    currentIdleDim_.enabled = (chkIdleDimEnabled_ != nullptr &&
        SendMessageW(chkIdleDimEnabled_, BM_GETCHECK, 0, 0) == BST_CHECKED);

    if (cmbIdleDimTimeout_ != nullptr) {
        const LRESULT sel = SendMessageW(cmbIdleDimTimeout_, CB_GETCURSEL, 0, 0);
        if (sel >= 0 && sel < kIdleTimeoutChoiceCount) {
            currentIdleDim_.timeoutMinutes = kIdleTimeoutChoices[sel];
        }
    }
    if (edtIdleDimBrightness_ != nullptr) {
        wchar_t buf[16]{};
        GetWindowTextW(edtIdleDimBrightness_, buf, ARRAYSIZE(buf));
        wchar_t* endPtr = nullptr;
        const long parsed = std::wcstol(buf, &endPtr, 10);
        if (endPtr != buf) {
            currentIdleDim_.targetPercent = ClampInt(
                static_cast<int>(parsed),
                kMinIdleDimTargetPercent,
                kMaxIdleDimTargetPercent
            );
        } else if (!normalizeText) {
            // 入力途中で一時的に空欄になったときはテキストを書き戻さず保存も保留する
            return;
        }
    }
    currentIdleDim_.skipWhenAudioPlaying = (chkIdleDimSkipAudio_ != nullptr &&
        SendMessageW(chkIdleDimSkipAudio_, BM_GETCHECK, 0, 0) == BST_CHECKED);

    if (normalizeText) {
        const bool prevSuppress = suppressControlEvents_;
        suppressControlEvents_ = true;
        if (edtIdleDimBrightness_ != nullptr) {
            wchar_t pbuf[16]{};
            std::swprintf(pbuf, ARRAYSIZE(pbuf), L"%d", currentIdleDim_.targetPercent);
            SetWindowTextIfChanged(edtIdleDimBrightness_, pbuf);
        }
        if (udIdleDimBrightness_ != nullptr) {
            SendMessageW(udIdleDimBrightness_, UDM_SETPOS32, 0, static_cast<LPARAM>(currentIdleDim_.targetPercent));
        }
        suppressControlEvents_ = prevSuppress;
        UpdatePowerSaveUi();
    }
    if (callbacks_.onCommitIdleDim) {
        callbacks_.onCommitIdleDim(currentIdleDim_);
    }
}

} // namespace ndglass
