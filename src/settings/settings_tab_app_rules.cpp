#include "../settings_window.h"
#include "settings_internal.h"

#include <commctrl.h>
#include <knownfolders.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace ndglass {

using namespace settings_internal;

namespace {

using Microsoft::WRL::ComPtr;

std::wstring BuildAppRuleIconKey(const AppRule& r) {
    return r.processName + L"|" + r.appId;
}

std::wstring ToLowerAsciiLocal(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& ch : out) {
        if (ch >= L'A' && ch <= L'Z') {
            ch = static_cast<wchar_t>(ch - L'A' + L'a');
        }
    }
    return out;
}

// 32bit ARGB HBITMAP をアルファ付き HICON へ変換する（hbmColor の所有権は呼び出し元）
HICON CreateIconFromArgbBitmap(HBITMAP hbmColor) {
    if (hbmColor == nullptr) {
        return nullptr;
    }
    BITMAP bm{};
    if (GetObjectW(hbmColor, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        return nullptr;
    }
    // 1bpp マスクは WORD 境界揃えでゼロ初期化（全ピクセルで 32bit アルファチャンネルを有効化）
    const size_t rowBytes = static_cast<size_t>(((bm.bmWidth + 15) / 16) * 2);
    std::vector<BYTE> maskBits(rowBytes * static_cast<size_t>(bm.bmHeight), 0);
    HBITMAP hbmMask = CreateBitmap(bm.bmWidth, bm.bmHeight, 1, 1, maskBits.data());
    if (hbmMask == nullptr) {
        return nullptr;
    }
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmMask = hbmMask;
    ii.hbmColor = hbmColor;
    HICON hIcon = CreateIconIndirect(&ii);
    DeleteObject(hbmMask);
    return hIcon;
}

HICON ExtractIconFromShellFactory(IShellItemImageFactory* factory, int iconPx) {
    if (factory == nullptr) {
        return nullptr;
    }
    const int px = (std::max)(16, iconPx);
    SIZE sz{ px, px };
    HBITMAP hbm = nullptr;
    HRESULT hr = factory->GetImage(sz, SIIGBF_ICONONLY, &hbm);
    if (FAILED(hr) || hbm == nullptr) {
        hr = factory->GetImage(sz, SIIGBF_RESIZETOFIT, &hbm);
    }
    if (FAILED(hr) || hbm == nullptr) {
        return nullptr;
    }
    HICON icon = CreateIconFromArgbBitmap(hbm);
    DeleteObject(hbm);
    return icon;
}

HICON TryLoadAppsFolderIconExact(const std::wstring& aumid, int iconPx) {
    if (aumid.empty()) {
        return nullptr;
    }
    const std::wstring path = L"shell:AppsFolder\\" + aumid;
    ComPtr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory))) || !factory) {
        return nullptr;
    }
    return ExtractIconFromShellFactory(factory.Get(), iconPx);
}

// アプリ未起動時でも shell:AppsFolder から Store / MSIX / PWA 専用アイコンを取得する
HICON LoadAppUserModelIcon(const std::wstring& lowerAppId, int iconPx) {
    if (lowerAppId.empty()) {
        return nullptr;
    }
    // 1. まずは AppUserModelID の完全一致で直接取得（Netflix や Chrome/Edge _crx_ PWA 等はここで即ヒット）
    if (HICON direct = TryLoadAppsFolderIconExact(lowerAppId, iconPx)) {
        return direct;
    }

    // 2. ウィンドウ側の末尾 ID（例: !app）と StartApps 登録側（例: !pwa）が異なる Store PWA 向けフォールバック
    const size_t bangPos = lowerAppId.find(L'!');
    if (bangPos == std::wstring::npos || bangPos == 0) {
        return nullptr;
    }
    const std::wstring familyPrefix = lowerAppId.substr(0, bangPos + 1); // "<PackageFamilyName>!"

    if (HICON pwaTry = TryLoadAppsFolderIconExact(familyPrefix + L"pwa", iconPx)) {
        return pwaTry;
    }

    // 3. FOLDERID_AppsFolder 内から同一 PackageFamilyName のエントリを探索してアイコンを取得
    ComPtr<IShellItem> appsFolder;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&appsFolder))) ||
        !appsFolder) {
        return nullptr;
    }
    ComPtr<IEnumShellItems> enumItems;
    if (FAILED(appsFolder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&enumItems))) || !enumItems) {
        return nullptr;
    }
    ComPtr<IShellItem> item;
    while (enumItems->Next(1, &item, nullptr) == S_OK) {
        PWSTR parsingName = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &parsingName)) && parsingName != nullptr) {
            const std::wstring candidate = ToLowerAsciiLocal(parsingName);
            CoTaskMemFree(parsingName);
            if (candidate.size() > familyPrefix.size() &&
                candidate.compare(0, familyPrefix.size(), familyPrefix) == 0) {
                ComPtr<IShellItemImageFactory> factory;
                if (SUCCEEDED(item.As(&factory)) && factory) {
                    if (HICON matched = ExtractIconFromShellFactory(factory.Get(), iconPx)) {
                        return matched;
                    }
                }
            }
        }
        item.Reset();
    }
    return nullptr;
}

} // namespace

// ============================================================================
// タブ 3: アプリ別ルール（自前 GDI+ ダブルバッファ Fluent リスト＋エディタ）
// ・WS_EX_COMPOSITED 親ウィンドウ下でもチカチカ・ヘッダー消失が一切起きない完全自前描画
// ============================================================================

void SettingsWindow::CreateAppRulesTabControls(HWND hwnd, int pageX, int pageY, int pageW) {
    const auto setFont = [](HWND ctrl, HFONT font) {
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    };

    appRuleControls_.clear();
    const auto addAppRule = [&](HWND h) { appRuleControls_.push_back(h); return h; };

    const int gx = pageX;
    const int gw = pageW;
    const int ix = gx + Scale(16);
    const int uBtnH = Scale(28);

    chkAppRulesEnabled_ = addAppRule(CreateWindowExW(
        0, L"BUTTON", L"アプリ別ルールを有効にする",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        gx + Scale(4), pageY + Scale(2), gw - Scale(8), Scale(22),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAppRulesEnabled)), hInstance_, nullptr
    ));
    setFont(chkAppRulesEnabled_, uiFont_);
    SendMessageW(chkAppRulesEnabled_, BM_SETCHECK, currentAppRulesEnabled_ ? BST_CHECKED : BST_UNCHECKED, 0);

    grpAppRuleList_ = addAppRule(CreateWindowExW(
        0, L"BUTTON", L"登録済みルール",
        WS_CHILD | BS_GROUPBOX,
        gx, pageY + Scale(28), gw, Scale(192),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(grpAppRuleList_, uiFont_);

    listAppRules_ = addAppRule(CreateWindowExW(
        0, kAppRuleListClass, L"",
        WS_CHILD | WS_TABSTOP,
        gx + Scale(14), pageY + Scale(50), gw - Scale(28), Scale(160),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdListAppRules)), hInstance_, this
    ));

    const int editY = pageY + Scale(228);
    grpAppRuleEdit_ = addAppRule(CreateWindowExW(
        0, L"BUTTON", L"ルールの追加",
        WS_CHILD | BS_GROUPBOX,
        gx, editY, gw, Scale(210),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(grpAppRuleEdit_, uiFont_);

    lblAppRuleProc_ = addAppRule(CreateWindowExW(
        0, L"STATIC", L"アプリ:",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        ix, editY + Scale(24), Scale(58), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblAppRuleProc_, uiFont_);

    cmbAppRuleProc_ = addAppRule(CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN | CBS_AUTOHSCROLL,
        ix + Scale(62), editY + Scale(21), gw - Scale(94), Scale(180),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbAppRuleProc)), hInstance_, nullptr
    ));
    setFont(cmbAppRuleProc_, uiFont_);

    lblAppRuleTitle_ = addAppRule(CreateWindowExW(
        0, L"STATIC", L"表示名:",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        ix, editY + Scale(56), Scale(58), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblAppRuleTitle_, uiFont_);

    edtAppRuleTitle_ = addAppRule(CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
        ix + Scale(62), editY + Scale(53), gw - Scale(94), Scale(24),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdEdtAppRuleTitle)), hInstance_, nullptr
    ));
    setFont(edtAppRuleTitle_, uiFont_);
    SendMessageW(edtAppRuleTitle_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"任意（一覧やトレイに表示する名前）"));

    lblAppRuleTrigger_ = addAppRule(CreateWindowExW(
        0, L"STATIC", L"条件:",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        ix, editY + Scale(88), Scale(58), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblAppRuleTrigger_, uiFont_);

    cmbAppRuleTrigger_ = addAppRule(CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        ix + Scale(62), editY + Scale(85), gw - Scale(94), Scale(140),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbAppRuleTrigger)), hInstance_, nullptr
    ));
    setFont(cmbAppRuleTrigger_, uiFont_);
    SendMessageW(cmbAppRuleTrigger_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"前面＋最大化（フルスクリーン含む）"));
    SendMessageW(cmbAppRuleTrigger_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"前面にあるとき"));
    SendMessageW(cmbAppRuleTrigger_, CB_SETCURSEL, 0, 0);

    lblAppRuleAction_ = addAppRule(CreateWindowExW(
        0, L"STATIC", L"動作:",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        ix, editY + Scale(120), Scale(58), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblAppRuleAction_, uiFont_);

    cmbAppRuleAction_ = addAppRule(CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        ix + Scale(62), editY + Scale(117), Scale(176), Scale(140),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbAppRuleAction)), hInstance_, nullptr
    ));
    setFont(cmbAppRuleAction_, uiFont_);
    SendMessageW(cmbAppRuleAction_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"一時解除（100%）"));
    SendMessageW(cmbAppRuleAction_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"指定の明るさ"));
    SendMessageW(cmbAppRuleAction_, CB_SETCURSEL, 0, 0);

    cmbAppRuleBrightness_ = addAppRule(CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        ix + Scale(246), editY + Scale(117), Scale(90), Scale(180),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbAppRuleBrightness)), hInstance_, nullptr
    ));
    setFont(cmbAppRuleBrightness_, uiFont_);
    for (int p = kMinAppRuleBrightnessPercent; p <= kHardMaxGainPercent; p += 5) {
        wchar_t pbuf[16]{};
        std::swprintf(pbuf, ARRAYSIZE(pbuf), L"%d%%", p);
        SendMessageW(cmbAppRuleBrightness_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(pbuf));
    }
    // 既定の指定明るさは 80%（インデックス 14）
    SendMessageW(cmbAppRuleBrightness_, CB_SETCURSEL, 14, 0);

    btnAppRuleSave_ = addAppRule(CreateWindowExW(
        0, L"BUTTON", L"追加",
        WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
        ix, editY + Scale(154), Scale(116), uBtnH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnAppRuleSave)), hInstance_, nullptr
    ));
    setFont(btnAppRuleSave_, uiFont_);

    btnAppRuleDelete_ = addAppRule(CreateWindowExW(
        0, L"BUTTON", L"選択を削除",
        WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
        ix + Scale(126), editY + Scale(154), Scale(116), uBtnH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnAppRuleDelete)), hInstance_, nullptr
    ));
    setFont(btnAppRuleDelete_, uiFont_);

    lblAppRuleHint_ = addAppRule(CreateWindowExW(
        0, L"STATIC",
        L"※ 指定した明るさが全般の下限を下回る場合は、全般の下限が優先されます。",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        ix, editY + Scale(185), gw - Scale(32), Scale(18),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblAppRuleHint_, helpFont_);

    chkShowAppRuleInMenu_ = addAppRule(CreateWindowExW(
        0, L"BUTTON", L"コンテキストメニューに追加する",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        gx + Scale(4), pageY + Scale(444), gw - Scale(8), Scale(22),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkShowAppRuleInMenu)), hInstance_, nullptr
    ));
    setFont(chkShowAppRuleInMenu_, uiFont_);
    SendMessageW(chkShowAppRuleInMenu_, BM_SETCHECK, currentShowAppRuleInMenu_ ? BST_CHECKED : BST_UNCHECKED, 0);
}

void SettingsWindow::PaintAppRuleList(HWND listHwnd, HDC hdc) {
    RECT rc{};
    GetClientRect(listHwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    HDC memDc = CreateCompatibleDC(hdc);
    if (memDc == nullptr) {
        return;
    }
    if (appRuleListBackBmp_ == nullptr || appRuleListBackW_ != w || appRuleListBackH_ != h) {
        if (appRuleListBackBmp_ != nullptr) {
            DeleteObject(appRuleListBackBmp_);
            appRuleListBackBmp_ = nullptr;
        }
        appRuleListBackBmp_ = CreateCompatibleBitmap(hdc, w, h);
        appRuleListBackW_ = w;
        appRuleListBackH_ = h;
    }
    if (appRuleListBackBmp_ == nullptr) {
        DeleteDC(memDc);
        return;
    }

    HGDIOBJ oldBmp = SelectObject(memDc, appRuleListBackBmp_);

    struct DeferredIconDraw {
        int x = 0;
        int y = 0;
        int size = 16;
        HICON hIcon = nullptr;
        bool muted = false;
        Gdiplus::Color rowBgColor{ 255, 255, 255, 255 };
    };
    std::vector<DeferredIconDraw> iconDraws;
    const int headerHInt = Scale(26);

    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        const float wf = static_cast<float>(w);
        const float hf = static_cast<float>(h);
        const float headerH = static_cast<float>(headerHInt);
        const float rowH = static_cast<float>(Scale(28));

        // 1. 白背景＋ヘッダー帯
        {
            Gdiplus::SolidBrush whiteBr(Gdiplus::Color(255, 255, 255, 255));
            g.FillRectangle(&whiteBr, 0.0f, 0.0f, wf, hf);

            Gdiplus::SolidBrush headerBr(Gdiplus::Color(255, 244, 246, 250));
            g.FillRectangle(&headerBr, 1.0f, 1.0f, (std::max)(0.0f, wf - 2.0f), headerH - 1.0f);

            Gdiplus::Pen headerLine(Gdiplus::Color(255, 222, 226, 234), 1.0f);
            g.DrawLine(&headerLine, 1.0f, headerH, wf - 1.0f, headerH);
        }

        // 列レイアウト（チェック列 / アプリ（アイコン付き） / 条件 / 動作 / 編集ペンボタン）
        const int visibleRows = (std::max)(1, static_cast<int>((hf - headerH - 2.0f) / rowH));
        const bool needScroll = (static_cast<int>(currentAppRules_.size()) > visibleRows);
        const float scrollW = needScroll ? static_cast<float>(Scale(12)) : 0.0f;
        const float colEditW = static_cast<float>(Scale(28));
        const float xEdit = wf - scrollW - colEditW - static_cast<float>(Scale(3));

        const float colChkW = static_cast<float>(Scale(28));
        const float colProcW = static_cast<float>(Scale(196));
        const float colTrigW = static_cast<float>(Scale(112));
        const float xProc = colChkW;
        const float xTrig = xProc + colProcW;
        const float xAct = xTrig + colTrigW;
        const float colActW = (std::max)(static_cast<float>(Scale(88)), xEdit - xAct - static_cast<float>(Scale(4)));

        Gdiplus::FontFamily fontFamily(L"Yu Gothic UI");
        Gdiplus::Font hdrFont(&fontFamily, static_cast<Gdiplus::REAL>(Scale(11)), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::Font rowFont(&fontFamily, static_cast<Gdiplus::REAL>(Scale(12)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font emptyFont(&fontFamily, static_cast<Gdiplus::REAL>(Scale(12)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::FontFamily fallbackIconFamily(L"Segoe Fluent Icons");
        Gdiplus::FontFamily mdl2Family(L"Segoe MDL2 Assets");
        const Gdiplus::FontFamily& iconFam = fallbackIconFamily.IsAvailable() ? fallbackIconFamily : mdl2Family;
        Gdiplus::Font fallbackIconFont(&iconFam, static_cast<Gdiplus::REAL>(Scale(13)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

        Gdiplus::StringFormat leftFmt;
        leftFmt.SetAlignment(Gdiplus::StringAlignmentNear);
        leftFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        leftFmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        leftFmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);

        // 2. ヘッダー文字＋控えめな縦区切り線
        {
            Gdiplus::SolidBrush hdrTxt(Gdiplus::Color(255, 78, 86, 100));
            g.DrawString(L"アプリ", -1, &hdrFont, Gdiplus::RectF(xProc, 0.0f, colProcW - 6.0f, headerH), &leftFmt, &hdrTxt);
            g.DrawString(L"条件", -1, &hdrFont, Gdiplus::RectF(xTrig, 0.0f, colTrigW - 6.0f, headerH), &leftFmt, &hdrTxt);
            g.DrawString(L"動作", -1, &hdrFont, Gdiplus::RectF(xAct, 0.0f, colActW, headerH), &leftFmt, &hdrTxt);

            Gdiplus::Pen vSep(Gdiplus::Color(255, 224, 228, 236), 1.0f);
            g.DrawLine(&vSep, xTrig - static_cast<float>(Scale(6)), static_cast<float>(Scale(6)), xTrig - static_cast<float>(Scale(6)), headerH - static_cast<float>(Scale(6)));
            g.DrawLine(&vSep, xAct - static_cast<float>(Scale(6)), static_cast<float>(Scale(6)), xAct - static_cast<float>(Scale(6)), headerH - static_cast<float>(Scale(6)));
        }

        // 3. 本体領域（クリップして描画）
        const Gdiplus::GraphicsState bodyState = g.Save();
        g.SetClip(Gdiplus::RectF(1.0f, headerH + 1.0f, (std::max)(0.0f, wf - 2.0f), (std::max)(0.0f, hf - headerH - 2.0f)));

        if (currentAppRules_.empty()) {
            Gdiplus::SolidBrush emptyBr(Gdiplus::Color(255, 132, 140, 154));
            Gdiplus::StringFormat cFmt;
            cFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
            cFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            g.DrawString(
                L"登録されたルールはありません（下から追加できます）",
                -1,
                &emptyFont,
                Gdiplus::RectF(8.0f, headerH + 2.0f, wf - 16.0f, hf - headerH - 4.0f),
                &cFmt,
                &emptyBr
            );
        } else {
            const int total = static_cast<int>(currentAppRules_.size());
            const int maxScroll = (std::max)(0, total - visibleRows);
            const int scrollIdx = ClampInt(appRuleScrollOffset_, 0, maxScroll);

            Gdiplus::Pen rowSep(Gdiplus::Color(255, 240, 242, 246), 1.0f);
            const Gdiplus::Color selColor(255, 230, 242, 252);
            const Gdiplus::Color hoverColor(255, 244, 247, 252);
            const Gdiplus::Color normalColor(255, 255, 255, 255);
            Gdiplus::SolidBrush selBg(selColor);
            Gdiplus::SolidBrush hoverBg(hoverColor);
            Gdiplus::SolidBrush accentBr(Gdiplus::Color(255, 0, 120, 212));
            Gdiplus::SolidBrush activeTxt(Gdiplus::Color(255, 24, 28, 36));
            Gdiplus::SolidBrush mutedTxt(Gdiplus::Color(255, 144, 152, 168));
            Gdiplus::SolidBrush fallbackIconBr(Gdiplus::Color(255, 110, 122, 142));
            Gdiplus::StringFormat cFmt;
            cFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
            cFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);

            const float boxSz = static_cast<float>(Scale(14));
            const float boxX = (colChkW - boxSz) * 0.5f + static_cast<float>(Scale(1));
            const int iconSz = Scale(16);
            const float iconGap = static_cast<float>(Scale(6));
            const float textProcX = xProc + static_cast<float>(iconSz) + iconGap;
            const float textProcW = (std::max)(static_cast<float>(Scale(40)), colProcW - static_cast<float>(iconSz) - iconGap - 6.0f);

            for (int row = 0; row <= visibleRows && (scrollIdx + row) < total; ++row) {
                const int idx = scrollIdx + row;
                const AppRule& r = currentAppRules_[static_cast<size_t>(idx)];
                const float ry = headerH + 1.0f + static_cast<float>(row) * rowH;

                const bool isSelected = (idx == appRuleSelectedIndex_);
                const bool isEditingThis = (idx == appRuleEditingIndex_);
                const bool isDimmedByOtherEdit = (appRuleEditingIndex_ >= 0 && !isEditingThis);
                const bool isHovered = (!isSelected && idx == appRuleHoverIndex_);
                const Gdiplus::Color rowBgCol = (isSelected || isEditingThis) ? selColor : (isHovered ? hoverColor : normalColor);
                if (isSelected || isEditingThis) {
                    g.FillRectangle(&selBg, 1.0f, ry, wf - 2.0f - scrollW, rowH);
                    Gdiplus::GraphicsPath barPath;
                    AddRoundedRectPath(
                        barPath,
                        static_cast<float>(Scale(3)),
                        ry + static_cast<float>(Scale(5)),
                        static_cast<float>((std::max)(3, Scale(3))),
                        rowH - static_cast<float>(Scale(10)),
                        2.0f
                    );
                    g.FillPath(&accentBr, &barPath);
                } else if (isHovered) {
                    g.FillRectangle(&hoverBg, 1.0f, ry, wf - 2.0f - scrollW, rowH);
                }

                // Fluent 風チェックボックス
                const float boxY = ry + (rowH - boxSz) * 0.5f;
                Gdiplus::GraphicsPath chkPath;
                AddRoundedRectPath(chkPath, boxX, boxY, boxSz, boxSz, static_cast<float>(Scale(3)));
                if (r.enabled) {
                    Gdiplus::SolidBrush chkFill((currentAppRulesEnabled_ && !isDimmedByOtherEdit)
                        ? Gdiplus::Color(255, 0, 120, 212)
                        : Gdiplus::Color(255, 172, 182, 198));
                    g.FillPath(&chkFill, &chkPath);

                    Gdiplus::Pen checkMark(Gdiplus::Color(255, 255, 255, 255), static_cast<float>((std::max)(1.6f, static_cast<float>(Scale(16)) * 0.11f)));
                    checkMark.SetStartCap(Gdiplus::LineCapRound);
                    checkMark.SetEndCap(Gdiplus::LineCapRound);
                    checkMark.SetLineJoin(Gdiplus::LineJoinRound);
                    const Gdiplus::PointF pts[3] = {
                        Gdiplus::PointF(boxX + boxSz * 0.24f, boxY + boxSz * 0.53f),
                        Gdiplus::PointF(boxX + boxSz * 0.44f, boxY + boxSz * 0.72f),
                        Gdiplus::PointF(boxX + boxSz * 0.78f, boxY + boxSz * 0.31f),
                    };
                    g.DrawLines(&checkMark, pts, 3);
                } else {
                    Gdiplus::SolidBrush chkWhite(Gdiplus::Color(255, 255, 255, 255));
                    g.FillPath(&chkWhite, &chkPath);
                    Gdiplus::Pen chkBorder(
                        isDimmedByOtherEdit ? Gdiplus::Color(255, 192, 198, 210) : Gdiplus::Color(255, 152, 160, 176),
                        1.2f
                    );
                    g.DrawPath(&chkBorder, &chkPath);
                }

                // アプリアイコン（本物の HICON は GDI+ 終了直後に DrawIconEx で鮮明に描画、未取得時は汎用 Fluent アイコン）
                const bool isMuted = !(r.enabled && currentAppRulesEnabled_) || isDimmedByOtherEdit;
                HICON appIcon = GetOrLoadAppRuleIcon(r);
                const int iconX = static_cast<int>(xProc);
                const int iconY = static_cast<int>(ry + (rowH - static_cast<float>(iconSz)) * 0.5f);
                if (appIcon != nullptr) {
                    iconDraws.push_back(DeferredIconDraw{ iconX, iconY, iconSz, appIcon, isMuted, rowBgCol });
                } else {
                    g.DrawString(
                        L"\uE737",
                        -1,
                        &fallbackIconFont,
                        Gdiplus::RectF(xProc, ry, static_cast<float>(iconSz), rowH),
                        &cFmt,
                        isMuted ? &mutedTxt : &fallbackIconBr
                    );
                }

                Gdiplus::SolidBrush* txtBr = isMuted ? &mutedTxt : &activeTxt;
                const wchar_t* trigText = (r.trigger == AppRuleTrigger::ForegroundAlways)
                    ? L"前面にあるとき"
                    : L"前面＋最大化";
                wchar_t actBuf[64]{};
                if (r.action == AppRuleAction::Bypass100) {
                    std::swprintf(actBuf, ARRAYSIZE(actBuf), L"一時解除 (100%%)");
                } else {
                    std::swprintf(actBuf, ARRAYSIZE(actBuf), L"明るさ %d%%", r.brightnessPercent);
                }

                const std::wstring appDisplayText = r.displayName.empty()
                    ? r.processName
                    : r.displayName;
                g.DrawString(appDisplayText.c_str(), -1, &rowFont, Gdiplus::RectF(textProcX, ry, textProcW, rowH), &leftFmt, txtBr);
                g.DrawString(trigText, -1, &rowFont, Gdiplus::RectF(xTrig, ry, colTrigW - 8.0f, rowH), &leftFmt, txtBr);
                g.DrawString(actBuf, -1, &rowFont, Gdiplus::RectF(xAct, ry, colActW, rowH), &leftFmt, txtBr);

                // 右端の編集ペンアイコン（\uE70F: クリックで編集モードへ切替）
                const bool isHoverEdit = (idx == appRuleHoverIndex_ && appRuleHoverEditIcon_);
                const float penBox = static_cast<float>(Scale(22));
                const float penX = xEdit + (colEditW - penBox) * 0.5f;
                const float penY = ry + (rowH - penBox) * 0.5f;
                if (isEditingThis || isHoverEdit) {
                    Gdiplus::GraphicsPath penBgPath;
                    AddRoundedRectPath(penBgPath, penX, penY, penBox, penBox, static_cast<float>(Scale(4)));
                    Gdiplus::SolidBrush penBg(isEditingThis
                        ? Gdiplus::Color(255, 212, 234, 253)
                        : Gdiplus::Color(255, 228, 233, 242));
                    g.FillPath(&penBg, &penBgPath);
                    if (isEditingThis) {
                        Gdiplus::Pen penBd(Gdiplus::Color(255, 0, 120, 212), 1.0f);
                        g.DrawPath(&penBd, &penBgPath);
                    }
                }
                Gdiplus::SolidBrush penTxt(isEditingThis
                    ? Gdiplus::Color(255, 0, 120, 212)
                    : (isHoverEdit
                        ? Gdiplus::Color(255, 32, 38, 48)
                        : (isMuted ? Gdiplus::Color(255, 174, 182, 196) : Gdiplus::Color(255, 118, 126, 142))));
                g.DrawString(L"\uE70F", -1, &fallbackIconFont, Gdiplus::RectF(penX, penY, penBox, penBox), &cFmt, &penTxt);

                g.DrawLine(&rowSep, 1.0f, ry + rowH - 0.5f, wf - 1.0f - scrollW, ry + rowH - 0.5f);
            }

            // スクロールバーサム（件数が多い場合のみ表示・ホバー／ドラッグ時は強調表示）
            if (needScroll) {
                const float trackTop = headerH + static_cast<float>(Scale(4));
                const float trackH = (std::max)(12.0f, hf - headerH - static_cast<float>(Scale(8)));
                const float thumbH = (std::max)(static_cast<float>(Scale(22)), trackH * (static_cast<float>(visibleRows) / static_cast<float>(total)));
                const float thumbY = trackTop + (trackH - thumbH) * (static_cast<float>(scrollIdx) / static_cast<float>(maxScroll));
                const bool activeBar = (appRuleScrollHovered_ || appRuleScrollDragging_);
                if (activeBar) {
                    Gdiplus::SolidBrush trackBg(Gdiplus::Color(255, 245, 247, 250));
                    g.FillRectangle(&trackBg, wf - scrollW - 1.0f, headerH + 1.0f, scrollW, hf - headerH - 2.0f);
                }
                const float thumbW = static_cast<float>((std::max)(4, activeBar ? Scale(7) : Scale(5)));
                const float thumbX = wf - scrollW + (scrollW - thumbW) * 0.5f - 0.5f;

                Gdiplus::GraphicsPath thumbPath;
                AddRoundedRectPath(thumbPath, thumbX, thumbY, thumbW, thumbH, thumbW * 0.5f);
                const BYTE thumbAlpha = appRuleScrollDragging_ ? 225 : (appRuleScrollHovered_ ? 195 : 145);
                Gdiplus::SolidBrush thumbBr(Gdiplus::Color(thumbAlpha, 120, 128, 144));
                g.FillPath(&thumbBr, &thumbPath);
            }
        }
        g.Restore(bodyState);

        // 4. 外枠（1px）
        {
            Gdiplus::Pen borderPen(Gdiplus::Color(255, 212, 216, 226), 1.0f);
            g.DrawRectangle(&borderPen, 0.5f, 0.5f, wf - 1.0f, hf - 1.0f);
        }
    }

    // 本物のアプリアイコンを 32bit アルファ透過で描画（無効行は背景色で軽くトーンダウン）
    if (!iconDraws.empty()) {
        const int savedDc = SaveDC(memDc);
        IntersectClipRect(memDc, 1, headerHInt + 1, w - 1, h - 1);
        for (const auto& d : iconDraws) {
            DrawIconEx(memDc, d.x, d.y, d.hIcon, d.size, d.size, 0, nullptr, DI_NORMAL);
            if (d.muted) {
                Gdiplus::Graphics gm(memDc);
                Gdiplus::SolidBrush veil(Gdiplus::Color(125, d.rowBgColor.GetR(), d.rowBgColor.GetG(), d.rowBgColor.GetB()));
                gm.FillRectangle(&veil, d.x, d.y, d.size, d.size);
            }
        }
        RestoreDC(memDc, savedDc);
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteDC(memDc);
}

LRESULT CALLBACK SettingsWindow::AppRuleListProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandleAppRuleListMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleAppRuleListMessage(HWND listHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    const auto hitTestRow = [this, listHwnd](int y) -> int {
        const int headerH = Scale(26);
        const int rowH = (std::max)(1, Scale(28));
        if (y <= headerH) {
            return -1;
        }
        const int idx = appRuleScrollOffset_ + (y - headerH - 1) / rowH;
        if (idx < 0 || idx >= static_cast<int>(currentAppRules_.size())) {
            return -1;
        }
        return idx;
    };

    const auto visibleRowCount = [this, listHwnd]() -> int {
        RECT rc{};
        GetClientRect(listHwnd, &rc);
        const int bodyH = (rc.bottom - rc.top) - Scale(26) - 2;
        return (std::max)(1, bodyH / (std::max)(1, Scale(28)));
    };

    struct ScrollGeom {
        bool needScroll = false;
        int maxScroll = 0;
        float trackLeft = 0.0f;
        float trackTop = 0.0f;
        float trackH = 0.0f;
        float thumbY = 0.0f;
        float thumbH = 0.0f;
    };

    const auto computeScrollGeom = [this, listHwnd, &visibleRowCount]() -> ScrollGeom {
        ScrollGeom sg{};
        RECT rc{};
        GetClientRect(listHwnd, &rc);
        const int w = rc.right - rc.left;
        const int h = rc.bottom - rc.top;
        const int total = static_cast<int>(currentAppRules_.size());
        const int vis = visibleRowCount();
        sg.maxScroll = (std::max)(0, total - vis);
        sg.needScroll = (sg.maxScroll > 0);
        if (!sg.needScroll) {
            return sg;
        }
        const float headerH = static_cast<float>(Scale(26));
        const float scrollW = static_cast<float>(Scale(12));
        sg.trackLeft = static_cast<float>(w) - scrollW - 2.0f;
        sg.trackTop = headerH + static_cast<float>(Scale(4));
        sg.trackH = (std::max)(12.0f, static_cast<float>(h) - headerH - static_cast<float>(Scale(8)));
        sg.thumbH = (std::max)(static_cast<float>(Scale(22)), sg.trackH * (static_cast<float>(vis) / static_cast<float>(total)));
        const int scrollIdx = ClampInt(appRuleScrollOffset_, 0, sg.maxScroll);
        sg.thumbY = sg.trackTop + (sg.trackH - sg.thumbH) * (static_cast<float>(scrollIdx) / static_cast<float>(sg.maxScroll));
        return sg;
    };

    const auto isPointOnScrollbar = [this, &computeScrollGeom](int x, int y) -> bool {
        const ScrollGeom sg = computeScrollGeom();
        return sg.needScroll && (static_cast<float>(x) >= sg.trackLeft) && (y > Scale(26));
    };

    const auto isPointOnEditIcon = [this, listHwnd, &visibleRowCount](int x) -> bool {
        RECT rc{};
        GetClientRect(listHwnd, &rc);
        const int w = rc.right - rc.left;
        const bool needScroll = (static_cast<int>(currentAppRules_.size()) > visibleRowCount());
        const int scrollW = needScroll ? Scale(12) : 0;
        const int colEditW = Scale(28);
        const int xEdit = w - scrollW - colEditW - Scale(3);
        return (x >= xEdit && x <= xEdit + colEditW);
    };

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(listHwnd, &ps);
            PaintAppRuleList(listHwnd, hdc);
            EndPaint(listHwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
        case WM_PRINT:
            PaintAppRuleList(listHwnd, reinterpret_cast<HDC>(wParam));
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                const bool hand = (!appRuleScrollDragging_ && !appRuleScrollHovered_ && appRuleHoverIndex_ >= 0);
                SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE: {
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));
            if (appRuleScrollDragging_) {
                const ScrollGeom sg = computeScrollGeom();
                if (sg.needScroll) {
                    const float travel = (std::max)(1.0f, sg.trackH - sg.thumbH);
                    const float desiredTop = static_cast<float>(y) - appRuleScrollDragGrabY_;
                    const float ratio = std::clamp((desiredTop - sg.trackTop) / travel, 0.0f, 1.0f);
                    const int nextScroll = ClampInt(static_cast<int>(std::lround(ratio * static_cast<float>(sg.maxScroll))), 0, sg.maxScroll);
                    if (nextScroll != appRuleScrollOffset_) {
                        appRuleScrollOffset_ = nextScroll;
                        InvalidateRect(listHwnd, nullptr, FALSE);
                    }
                }
                return 0;
            }

            const bool overBar = isPointOnScrollbar(x, y);
            const int hit = overBar ? -1 : hitTestRow(y);
            const bool overEdit = (hit >= 0) && isPointOnEditIcon(x);
            if (hit != appRuleHoverIndex_ || overEdit != appRuleHoverEditIcon_ || overBar != appRuleScrollHovered_) {
                appRuleHoverIndex_ = hit;
                appRuleHoverEditIcon_ = overEdit;
                appRuleScrollHovered_ = overBar;
                InvalidateRect(listHwnd, nullptr, FALSE);
            }
            if (!appRuleMouseTracking_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = listHwnd;
                appRuleMouseTracking_ = (TrackMouseEvent(&tme) != FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            appRuleMouseTracking_ = false;
            if (!appRuleScrollDragging_ && (appRuleHoverIndex_ != -1 || appRuleHoverEditIcon_ || appRuleScrollHovered_)) {
                appRuleHoverIndex_ = -1;
                appRuleHoverEditIcon_ = false;
                appRuleScrollHovered_ = false;
                InvalidateRect(listHwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            SetFocus(listHwnd);
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));
            const ScrollGeom sg = computeScrollGeom();
            if (sg.needScroll && static_cast<float>(x) >= sg.trackLeft && y > Scale(26)) {
                appRuleScrollDragging_ = true;
                appRuleScrollHovered_ = true;
                const float yf = static_cast<float>(y);
                if (yf >= sg.thumbY && yf <= sg.thumbY + sg.thumbH) {
                    // つまみ上の掴んだ相対位置を維持して滑らかに追従
                    appRuleScrollDragGrabY_ = yf - sg.thumbY;
                } else {
                    // トラッククリック時はその位置へ即ジャンプしてそのままドラッグ可能にする
                    appRuleScrollDragGrabY_ = sg.thumbH * 0.5f;
                    const float travel = (std::max)(1.0f, sg.trackH - sg.thumbH);
                    const float ratio = std::clamp((yf - appRuleScrollDragGrabY_ - sg.trackTop) / travel, 0.0f, 1.0f);
                    appRuleScrollOffset_ = ClampInt(static_cast<int>(std::lround(ratio * static_cast<float>(sg.maxScroll))), 0, sg.maxScroll);
                }
                SetCapture(listHwnd);
                InvalidateRect(listHwnd, nullptr, FALSE);
                return 0;
            }
            const int hit = hitTestRow(y);
            if (hit >= 0) {
                appRuleSelectedIndex_ = hit;
                if (x < Scale(30)) {
                    currentAppRules_[static_cast<size_t>(hit)].enabled = !currentAppRules_[static_cast<size_t>(hit)].enabled;
                    if (callbacks_.onCommitAppRules) {
                        callbacks_.onCommitAppRules(currentAppRulesEnabled_, currentAppRules_);
                    }
                    UpdateAppRuleEditorControls();
                    InvalidateRect(listHwnd, nullptr, FALSE);
                } else if (isPointOnEditIcon(x)) {
                    if (hit == appRuleEditingIndex_) {
                        CancelEditAppRule(true);
                    } else {
                        BeginEditAppRule(hit);
                    }
                } else {
                    UpdateAppRuleEditorControls();
                    InvalidateRect(listHwnd, nullptr, FALSE);
                }
            } else if (y > Scale(26) && appRuleSelectedIndex_ != -1) {
                // 一覧内の余白クリックで選択を解除する
                appRuleSelectedIndex_ = -1;
                UpdateAppRuleEditorControls();
                InvalidateRect(listHwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_LBUTTONUP:
            if (appRuleScrollDragging_) {
                appRuleScrollDragging_ = false;
                if (GetCapture() == listHwnd) {
                    ReleaseCapture();
                }
                const int x = static_cast<short>(LOWORD(lParam));
                const int y = static_cast<short>(HIWORD(lParam));
                appRuleScrollHovered_ = isPointOnScrollbar(x, y);
                InvalidateRect(listHwnd, nullptr, FALSE);
                return 0;
            }
            break;

        case WM_CAPTURECHANGED:
            if (appRuleScrollDragging_) {
                appRuleScrollDragging_ = false;
                appRuleScrollHovered_ = false;
                InvalidateRect(listHwnd, nullptr, FALSE);
                return 0;
            }
            break;

        case WM_LBUTTONDBLCLK: {
            SetFocus(listHwnd);
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));
            if (isPointOnScrollbar(x, y)) {
                return 0;
            }
            const int hit = hitTestRow(y);
            if (hit >= 0 && x >= Scale(30) && !isPointOnEditIcon(x)) {
                BeginEditAppRule(hit);
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            const int vis = visibleRowCount();
            const int maxScroll = (std::max)(0, static_cast<int>(currentAppRules_.size()) - vis);
            if (maxScroll > 0) {
                const int nextScroll = ClampInt(appRuleScrollOffset_ + ((delta > 0) ? -1 : 1), 0, maxScroll);
                if (nextScroll != appRuleScrollOffset_) {
                    appRuleScrollOffset_ = nextScroll;
                    InvalidateRect(listHwnd, nullptr, FALSE);
                }
            }
            return 0;
        }

        case WM_KEYDOWN: {
            const int total = static_cast<int>(currentAppRules_.size());
            if (total <= 0) {
                break;
            }
            if (wParam == VK_UP || wParam == VK_DOWN) {
                int next = (appRuleSelectedIndex_ < 0) ? 0 : (appRuleSelectedIndex_ + ((wParam == VK_DOWN) ? 1 : -1));
                next = ClampInt(next, 0, total - 1);
                if (next != appRuleSelectedIndex_) {
                    appRuleSelectedIndex_ = next;
                    const int vis = visibleRowCount();
                    if (appRuleSelectedIndex_ < appRuleScrollOffset_) {
                        appRuleScrollOffset_ = appRuleSelectedIndex_;
                    } else if (appRuleSelectedIndex_ >= appRuleScrollOffset_ + vis) {
                        appRuleScrollOffset_ = appRuleSelectedIndex_ - vis + 1;
                    }
                    UpdateAppRuleEditorControls();
                    InvalidateRect(listHwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (wParam == VK_SPACE && appRuleSelectedIndex_ >= 0 && appRuleSelectedIndex_ < total) {
                currentAppRules_[static_cast<size_t>(appRuleSelectedIndex_)].enabled =
                    !currentAppRules_[static_cast<size_t>(appRuleSelectedIndex_)].enabled;
                InvalidateRect(listHwnd, nullptr, FALSE);
                if (callbacks_.onCommitAppRules) {
                    callbacks_.onCommitAppRules(currentAppRulesEnabled_, currentAppRules_);
                }
                return 0;
            }
            if (wParam == VK_DELETE && appRuleSelectedIndex_ >= 0 && appRuleSelectedIndex_ < total) {
                DeleteSelectedAppRule();
                return 0;
            }
            break;
        }

        default:
            break;
    }

    return DefWindowProcW(listHwnd, msg, wParam, lParam);
}

void SettingsWindow::RefreshAppRulesList() {
    const int total = static_cast<int>(currentAppRules_.size());
    if (appRuleSelectedIndex_ >= total) {
        appRuleSelectedIndex_ = total - 1;
    }
    if (appRuleHoverIndex_ >= total) {
        appRuleHoverIndex_ = -1;
        appRuleHoverEditIcon_ = false;
    }
    if (appRuleEditingIndex_ >= total) {
        appRuleEditingIndex_ = -1;
        pendingEditAppId_.clear();
    }
    if (listAppRules_ != nullptr && IsWindow(listAppRules_)) {
        RECT rc{};
        GetClientRect(listAppRules_, &rc);
        const int vis = (std::max)(1, (static_cast<int>(rc.bottom - rc.top) - Scale(26) - 2) / (std::max)(1, Scale(28)));
        const int maxScroll = (std::max)(0, total - vis);
        appRuleScrollOffset_ = ClampInt(appRuleScrollOffset_, 0, maxScroll);
        InvalidateRect(listAppRules_, nullptr, FALSE);
    }
    UpdateAppRuleEditorControls();
}

void SettingsWindow::RefreshRunningAppsDropdown() {
    if (cmbAppRuleProc_ == nullptr || !IsWindow(cmbAppRuleProc_)) {
        return;
    }

    // ユーザーが入力中の文字列を保持したままドロップダウン候補だけ最新へ更新する
    wchar_t curBuf[260]{};
    GetWindowTextW(cmbAppRuleProc_, curBuf, ARRAYSIZE(curBuf));
    const std::wstring curText(curBuf);

    runningAppsCache_ = EnumerateRunningWindowApps();

    const bool prevSuppress = suppressControlEvents_;
    suppressControlEvents_ = true;
    SendMessageW(cmbAppRuleProc_, CB_RESETCONTENT, 0, 0);
    for (const RunningAppEntry& entry : runningAppsCache_) {
        SendMessageW(cmbAppRuleProc_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.displayLabel.c_str()));
        if (!entry.exePath.empty()) {
            runningAppPathMap_[entry.processNameLower] = entry.exePath;
        }
    }
    SetWindowTextW(cmbAppRuleProc_, curText.c_str());
    suppressControlEvents_ = prevSuppress;
}

void SettingsWindow::HandleAppRuleProcSelectionChanged() {
    if (cmbAppRuleProc_ == nullptr || !IsWindow(cmbAppRuleProc_)) {
        return;
    }
    const LRESULT sel = SendMessageW(cmbAppRuleProc_, CB_GETCURSEL, 0, 0);
    if (sel < 0 || static_cast<size_t>(sel) >= runningAppsCache_.size()) {
        return;
    }
    const RunningAppEntry& entry = runningAppsCache_[static_cast<size_t>(sel)];
    pendingEditAppId_ = entry.appIdLower;
    if (edtAppRuleTitle_ != nullptr && IsWindow(edtAppRuleTitle_)) {
        SetWindowTextW(edtAppRuleTitle_, entry.suggestedDisplay.c_str());
    }
    UpdateAppRuleEditorControls();
}

HICON SettingsWindow::GetOrLoadAppRuleIcon(const AppRule& rule) {
    if (rule.processName.empty()) {
        return nullptr;
    }
    const std::wstring cacheKey = BuildAppRuleIconKey(rule);
    const auto it = appRuleIconCache_.find(cacheKey);
    if (it != appRuleIconCache_.end()) {
        return it->second;
    }

    HICON loaded = nullptr;

    // AppUserModelID 付きの独立アプリ（PWA / Store アプリ）は、起動中ウィンドウまたは shell:AppsFolder から専用アイコンを取得
    if (!rule.appId.empty()) {
        HWND pwaHwnd = nullptr;
        for (const RunningAppEntry& entry : runningAppsCache_) {
            if (entry.processNameLower == rule.processName &&
                entry.appIdLower == rule.appId &&
                entry.sampleHwnd != nullptr &&
                IsWindow(entry.sampleHwnd)) {
                pwaHwnd = entry.sampleHwnd;
                break;
            }
        }
        if (pwaHwnd == nullptr) {
            pwaHwnd = FindRunningAppWindow(rule.processName, rule.appId);
        }
        if (pwaHwnd != nullptr) {
            loaded = ExtractWindowSmallIconCopy(pwaHwnd);
        }
        if (loaded == nullptr) {
            loaded = LoadAppUserModelIcon(rule.appId, Scale(16));
        }
    }

    if (loaded == nullptr) {
        std::wstring resolvedPath;
        if (!rule.exePath.empty() && GetFileAttributesW(rule.exePath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            resolvedPath = rule.exePath;
        }
        if (resolvedPath.empty()) {
            const auto pit = runningAppPathMap_.find(rule.processName);
            if (pit != runningAppPathMap_.end() && GetFileAttributesW(pit->second.c_str()) != INVALID_FILE_ATTRIBUTES) {
                resolvedPath = pit->second;
            }
        }
        if (resolvedPath.empty()) {
            resolvedPath = FindRunningAppExecutablePath(rule.processName);
            if (!resolvedPath.empty()) {
                runningAppPathMap_[rule.processName] = resolvedPath;
            }
        }
        if (resolvedPath.empty()) {
            wchar_t searchBuf[MAX_PATH]{};
            if (SearchPathW(nullptr, rule.processName.c_str(), nullptr, ARRAYSIZE(searchBuf), searchBuf, nullptr) > 0) {
                resolvedPath = searchBuf;
            }
        }
        if (!resolvedPath.empty()) {
            SHFILEINFOW sfi{};
            if (SHGetFileInfoW(resolvedPath.c_str(), 0, &sfi, sizeof(sfi), SHGFI_ICON | SHGFI_SMALLICON) != 0) {
                loaded = sfi.hIcon;
            }
        }
    }

    appRuleIconCache_[cacheKey] = loaded;
    return loaded;
}

void SettingsWindow::ClearAppRuleIconCache() {
    for (auto& kv : appRuleIconCache_) {
        if (kv.second != nullptr) {
            DestroyIcon(kv.second);
        }
    }
    appRuleIconCache_.clear();
    runningAppPathMap_.clear();
    runningAppsCache_.clear();
}

void SettingsWindow::LoadSelectedAppRuleIntoEditor(int index) {
    if (index < 0 || static_cast<size_t>(index) >= currentAppRules_.size()) {
        UpdateAppRuleEditorControls();
        return;
    }
    const AppRule& r = currentAppRules_[static_cast<size_t>(index)];

    const bool prevSuppress = suppressControlEvents_;
    suppressControlEvents_ = true;
    pendingEditAppId_ = r.appId;
    const std::wstring procFieldText = (!r.appId.empty() && !r.displayName.empty())
        ? (r.displayName + L" (" + r.processName + L")")
        : r.processName;
    SetWindowTextW(cmbAppRuleProc_, procFieldText.c_str());
    if (edtAppRuleTitle_ != nullptr) {
        SetWindowTextW(edtAppRuleTitle_, r.displayName.c_str());
    }
    SendMessageW(cmbAppRuleTrigger_, CB_SETCURSEL, static_cast<WPARAM>(r.trigger == AppRuleTrigger::ForegroundAlways ? 1 : 0), 0);
    SendMessageW(cmbAppRuleAction_, CB_SETCURSEL, static_cast<WPARAM>(r.action == AppRuleAction::FixedBrightness ? 1 : 0), 0);

    const int pctIdx = ClampInt((r.brightnessPercent - kMinAppRuleBrightnessPercent) / 5, 0, 18);
    SendMessageW(cmbAppRuleBrightness_, CB_SETCURSEL, static_cast<WPARAM>(pctIdx), 0);
    suppressControlEvents_ = prevSuppress;

    UpdateAppRuleEditorControls();
}

void SettingsWindow::BeginEditAppRule(int index) {
    if (index < 0 || static_cast<size_t>(index) >= currentAppRules_.size()) {
        return;
    }
    appRuleEditingIndex_ = index;
    appRuleSelectedIndex_ = index;
    LoadSelectedAppRuleIntoEditor(index);
    if (listAppRules_ != nullptr) {
        InvalidateRect(listAppRules_, nullptr, FALSE);
    }
}

void SettingsWindow::CancelEditAppRule(bool clearFields) {
    appRuleEditingIndex_ = -1;
    if (clearFields) {
        pendingEditAppId_.clear();
        const bool prevSuppress = suppressControlEvents_;
        suppressControlEvents_ = true;
        if (cmbAppRuleProc_ != nullptr) {
            SendMessageW(cmbAppRuleProc_, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
            SetWindowTextW(cmbAppRuleProc_, L"");
        }
        if (edtAppRuleTitle_ != nullptr) {
            SetWindowTextW(edtAppRuleTitle_, L"");
        }
        if (cmbAppRuleTrigger_ != nullptr) {
            SendMessageW(cmbAppRuleTrigger_, CB_SETCURSEL, 0, 0);
        }
        if (cmbAppRuleAction_ != nullptr) {
            SendMessageW(cmbAppRuleAction_, CB_SETCURSEL, 0, 0);
        }
        if (cmbAppRuleBrightness_ != nullptr) {
            SendMessageW(cmbAppRuleBrightness_, CB_SETCURSEL, 14, 0);
        }
        suppressControlEvents_ = prevSuppress;
    }
    UpdateAppRuleEditorControls();
    if (listAppRules_ != nullptr) {
        InvalidateRect(listAppRules_, nullptr, FALSE);
    }
}

bool SettingsWindow::HasAppRuleProcInput() const {
    if (cmbAppRuleProc_ == nullptr || !IsWindow(cmbAppRuleProc_)) {
        return false;
    }
    if (SendMessageW(cmbAppRuleProc_, CB_GETCURSEL, 0, 0) != CB_ERR) {
        return true;
    }
    wchar_t buf[260]{};
    const int len = GetWindowTextW(cmbAppRuleProc_, buf, ARRAYSIZE(buf));
    for (int i = 0; i < len; ++i) {
        if (buf[i] != L' ' && buf[i] != L'\t') {
            return true;
        }
    }
    return false;
}

void SettingsWindow::UpdateAppRuleEditorControls() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }
    const bool isEditing = (appRuleEditingIndex_ >= 0 &&
        static_cast<size_t>(appRuleEditingIndex_) < currentAppRules_.size());
    const bool hasDraftInput = HasAppRuleProcInput();

    if (grpAppRuleEdit_ != nullptr) {
        SetWindowTextIfChanged(grpAppRuleEdit_, isEditing ? L"ルールの編集" : L"ルールの追加");
    }
    if (btnAppRuleSave_ != nullptr) {
        SetWindowTextIfChanged(btnAppRuleSave_, isEditing ? L"更新" : L"追加");
    }

    const LRESULT actSel = (cmbAppRuleAction_ != nullptr)
        ? SendMessageW(cmbAppRuleAction_, CB_GETCURSEL, 0, 0)
        : 0;
    const bool isFixed = (actSel == 1);
    if (cmbAppRuleBrightness_ != nullptr) {
        EnableWindowIfChanged(cmbAppRuleBrightness_, isFixed);
    }

    if (btnAppRuleDelete_ != nullptr) {
        if (isEditing || hasDraftInput) {
            SetWindowTextIfChanged(btnAppRuleDelete_, L"キャンセル");
            EnableWindowIfChanged(btnAppRuleDelete_, true);
        } else {
            SetWindowTextIfChanged(btnAppRuleDelete_, L"選択を削除");
            const bool canDelete = (appRuleSelectedIndex_ >= 0 &&
                static_cast<size_t>(appRuleSelectedIndex_) < currentAppRules_.size());
            EnableWindowIfChanged(btnAppRuleDelete_, canDelete);
        }
    }
}

void SettingsWindow::CommitAppRuleFromEditor() {
    if (cmbAppRuleProc_ == nullptr || !IsWindow(cmbAppRuleProc_)) {
        return;
    }
    wchar_t rawBuf[260]{};
    GetWindowTextW(cmbAppRuleProc_, rawBuf, ARRAYSIZE(rawBuf));
    std::wstring rawProcText(rawBuf);

    wchar_t rawDispBuf[260]{};
    if (edtAppRuleTitle_ != nullptr) {
        GetWindowTextW(edtAppRuleTitle_, rawDispBuf, ARRAYSIZE(rawDispBuf));
    }
    std::wstring displayName = SanitizeAppRuleDisplayName(rawDispBuf);
    std::wstring resolvedAppId = NormalizeAppRuleAppId(pendingEditAppId_);

    // ドロップダウンの表示ラベルと一致する場合はキャッシュから AppUserModelID を補完
    if (resolvedAppId.empty()) {
        for (const RunningAppEntry& entry : runningAppsCache_) {
            if (entry.displayLabel == rawProcText && !entry.appIdLower.empty()) {
                resolvedAppId = entry.appIdLower;
                break;
            }
        }
    }

    // ドロップダウンから "AppName (msedge.exe)" 形式が選ばれた場合は括弧内の exe 名を抽出する
    const size_t openParen = rawProcText.rfind(L" (");
    if (openParen != std::wstring::npos && !rawProcText.empty() && rawProcText.back() == L')') {
        const std::wstring inner = rawProcText.substr(openParen + 2, rawProcText.size() - openParen - 3);
        const std::wstring prefix = SanitizeAppRuleDisplayName(rawProcText.substr(0, openParen));
        if (!inner.empty()) {
            rawProcText = inner;
            if (displayName.empty() && !prefix.empty()) {
                displayName = prefix;
            }
        }
    }

    std::wstring proc = NormalizeAppRuleProcessName(rawProcText);
    if (proc.empty()) {
        MessageBoxW(hwnd_, L"対象のアプリを選択、または実行ファイル名（例: explorer.exe）を入力してください。", L"NDGlass", MB_OK | MB_ICONWARNING);
        return;
    }
    // 拡張子なしの入力なら .exe を補完して分かりやすくする
    if (proc.find(L'.') == std::wstring::npos) {
        proc += L".exe";
    }

    const LRESULT trigSel = SendMessageW(cmbAppRuleTrigger_, CB_GETCURSEL, 0, 0);
    const LRESULT actSel = SendMessageW(cmbAppRuleAction_, CB_GETCURSEL, 0, 0);
    const LRESULT pctSel = SendMessageW(cmbAppRuleBrightness_, CB_GETCURSEL, 0, 0);

    AppRule rule;
    rule.processName = proc;
    rule.appId = resolvedAppId;
    rule.displayName = displayName;
    const auto pit = runningAppPathMap_.find(proc);
    if (pit != runningAppPathMap_.end()) {
        rule.exePath = pit->second;
    } else {
        rule.exePath = FindRunningAppExecutablePath(proc);
        if (!rule.exePath.empty()) {
            runningAppPathMap_[proc] = rule.exePath;
        }
    }
    rule.trigger = (trigSel == 1) ? AppRuleTrigger::ForegroundAlways : AppRuleTrigger::ForegroundMaximized;
    rule.action = (actSel == 1) ? AppRuleAction::FixedBrightness : AppRuleAction::Bypass100;
    rule.brightnessPercent = (rule.action == AppRuleAction::FixedBrightness)
        ? ClampInt(kMinAppRuleBrightnessPercent + static_cast<int>(pctSel) * 5, kMinAppRuleBrightnessPercent, kHardMaxGainPercent)
        : kHardMaxGainPercent;
    rule.enabled = true;

    const bool isEditing = (appRuleEditingIndex_ >= 0 &&
        static_cast<size_t>(appRuleEditingIndex_) < currentAppRules_.size());

    int targetIdx = -1;
    if (isEditing) {
        // 他の行と対象アプリ（プロセス＋AppUserModelID）が重複しないか確認
        for (size_t i = 0; i < currentAppRules_.size(); ++i) {
            if (static_cast<int>(i) == appRuleEditingIndex_) {
                continue;
            }
            if (currentAppRules_[i].processName == rule.processName &&
                currentAppRules_[i].appId == rule.appId) {
                MessageBoxW(hwnd_, L"同じアプリのルールがすでに登録されています。", L"NDGlass", MB_OK | MB_ICONWARNING);
                return;
            }
        }
        AppRule& orig = currentAppRules_[static_cast<size_t>(appRuleEditingIndex_)];
        rule.enabled = orig.enabled;
        if (rule.exePath.empty() && orig.processName == rule.processName) {
            rule.exePath = orig.exePath;
        }
        orig = rule;
        targetIdx = appRuleEditingIndex_;
    } else {
        for (size_t i = 0; i < currentAppRules_.size(); ++i) {
            if (currentAppRules_[i].processName == rule.processName &&
                currentAppRules_[i].appId == rule.appId) {
                MessageBoxW(
                    hwnd_,
                    L"同じアプリのルールはすでに登録されています。\n変更したい場合は、一覧の右端にあるペンマーク（編集）をクリックしてください。",
                    L"NDGlass",
                    MB_OK | MB_ICONINFORMATION
                );
                return;
            }
        }
        if (currentAppRules_.size() >= kMaxAppRules) {
            MessageBoxW(hwnd_, L"登録できるアプリ別ルールの上限（64 件）に達しています。", L"NDGlass", MB_OK | MB_ICONWARNING);
            return;
        }
        currentAppRules_.push_back(rule);
        targetIdx = static_cast<int>(currentAppRules_.size()) - 1;
    }

    // 既存キャッシュを最新アイコンへ更新できるよう破棄（PWA 起動中アイコン反映用）
    const std::wstring iconKey = BuildAppRuleIconKey(rule);
    const auto cit = appRuleIconCache_.find(iconKey);
    if (cit != appRuleIconCache_.end()) {
        if (cit->second != nullptr) {
            DestroyIcon(cit->second);
        }
        appRuleIconCache_.erase(cit);
    }

    appRuleSelectedIndex_ = targetIdx;
    if (listAppRules_ != nullptr && IsWindow(listAppRules_)) {
        RECT rc{};
        GetClientRect(listAppRules_, &rc);
        const int vis = (std::max)(1, (static_cast<int>(rc.bottom - rc.top) - Scale(26) - 2) / (std::max)(1, Scale(28)));
        if (appRuleSelectedIndex_ < appRuleScrollOffset_) {
            appRuleScrollOffset_ = appRuleSelectedIndex_;
        } else if (appRuleSelectedIndex_ >= appRuleScrollOffset_ + vis) {
            appRuleScrollOffset_ = appRuleSelectedIndex_ - vis + 1;
        }
    }
    CancelEditAppRule(true);
    RefreshAppRulesList();

    if (callbacks_.onCommitAppRules) {
        callbacks_.onCommitAppRules(currentAppRulesEnabled_, currentAppRules_);
    }
}

void SettingsWindow::DeleteSelectedAppRule() {
    if (appRuleSelectedIndex_ < 0 || static_cast<size_t>(appRuleSelectedIndex_) >= currentAppRules_.size()) {
        return;
    }
    const bool deletedEditingRow = (appRuleEditingIndex_ == appRuleSelectedIndex_);
    if (deletedEditingRow) {
        appRuleEditingIndex_ = -1;
    } else if (appRuleEditingIndex_ > appRuleSelectedIndex_) {
        appRuleEditingIndex_ -= 1;
    }
    currentAppRules_.erase(currentAppRules_.begin() + appRuleSelectedIndex_);
    appRuleSelectedIndex_ = -1;
    if (deletedEditingRow) {
        CancelEditAppRule(true);
    }
    RefreshAppRulesList();
    if (callbacks_.onCommitAppRules) {
        callbacks_.onCommitAppRules(currentAppRulesEnabled_, currentAppRules_);
    }
}

void SettingsWindow::OpenAppRuleTarget(const RunningAppEntry& target) {
    if (hwnd_ == nullptr || !IsWindow(hwnd_) || target.processNameLower.empty()) {
        return;
    }
    SwitchTab(kTabAppRules, false);
    RefreshRunningAppsDropdown();
    if (!target.exePath.empty()) {
        runningAppPathMap_[target.processNameLower] = target.exePath;
    }

    // すでに登録済みのアプリなら該当行を選択して編集モードで開く
    int existingIdx = -1;
    for (size_t i = 0; i < currentAppRules_.size(); ++i) {
        if (currentAppRules_[i].processName == target.processNameLower &&
            currentAppRules_[i].appId == target.appIdLower) {
            existingIdx = static_cast<int>(i);
            break;
        }
    }

    if (existingIdx >= 0) {
        if (listAppRules_ != nullptr && IsWindow(listAppRules_)) {
            RECT rc{};
            GetClientRect(listAppRules_, &rc);
            const int vis = (std::max)(1, (static_cast<int>(rc.bottom - rc.top) - Scale(26) - 2) / (std::max)(1, Scale(28)));
            if (existingIdx < appRuleScrollOffset_) {
                appRuleScrollOffset_ = existingIdx;
            } else if (existingIdx >= appRuleScrollOffset_ + vis) {
                appRuleScrollOffset_ = existingIdx - vis + 1;
            }
        }
        BeginEditAppRule(existingIdx);
        return;
    }

    // 未登録アプリなら新規追加欄へアプリ名・表示名・AppUserModelID を入力済みでセットする
    CancelEditAppRule(true);
    const bool prevSuppress = suppressControlEvents_;
    suppressControlEvents_ = true;
    pendingEditAppId_ = target.appIdLower;
    const std::wstring procFieldText = !target.displayLabel.empty() ? target.displayLabel : target.processNameLower;
    if (cmbAppRuleProc_ != nullptr) {
        SetWindowTextW(cmbAppRuleProc_, procFieldText.c_str());
    }
    if (edtAppRuleTitle_ != nullptr) {
        SetWindowTextW(edtAppRuleTitle_, target.suggestedDisplay.c_str());
    }
    if (cmbAppRuleTrigger_ != nullptr) {
        SendMessageW(cmbAppRuleTrigger_, CB_SETCURSEL, 0, 0);
    }
    if (cmbAppRuleAction_ != nullptr) {
        SendMessageW(cmbAppRuleAction_, CB_SETCURSEL, 0, 0);
    }
    suppressControlEvents_ = prevSuppress;
    UpdateAppRuleEditorControls();
}

} // namespace ndglass
