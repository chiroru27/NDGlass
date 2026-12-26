#include "../settings_window.h"
#include "settings_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ndglass {

using namespace settings_internal;

void SettingsWindow::CreateAutoNdTabControls(HWND hwnd, int pageX, int pageY, int pageW) {
    const auto setFont = [](HWND ctrl, HFONT font) {
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    };

    // ========================================================================
    // タブ 1: オート ND（自動調光・統合ライブスライダー・時間帯指定）
    // ========================================================================
    autoNdControls_.clear();
    const auto addAutoNd = [&](HWND h) { autoNdControls_.push_back(h); return h; };
    {
        const int gx = pageX;
        const int gw = pageW;
        const int ix = gx + Scale(16);

        // 最上部マスターチェックボックス（「アプリ別ルール」タブと共通配置）
        chkAutoNdEnabled_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"オート ND を有効にする",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            gx + Scale(4), pageY + Scale(2), gw - Scale(8), Scale(22),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoNdEnabled)), hInstance_, nullptr
        ));
        setFont(chkAutoNdEnabled_, uiFont_);

        // 1. オート ND（自動調光）グループ
        const int mainY = pageY + Scale(28);
        grpAutoNdMain_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"オート ND（自動調光）",
            WS_CHILD | BS_GROUPBOX,
            gx, mainY, gw, Scale(132),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpAutoNdMain_, uiFont_);

        chkAutoNdLearn_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"ユーザー操作による好みの明るさ変更を学習する",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            ix, mainY + Scale(22), gw - Scale(32), Scale(21),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoNdLearn)), hInstance_, nullptr
        ));
        setFont(chkAutoNdLearn_, uiFont_);

        chkAutoNdLearnTime_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"時間帯ごとの補正幅を学習する",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            ix + Scale(20), mainY + Scale(45), gw - Scale(52), Scale(21),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoNdLearnTime)), hInstance_, nullptr
        ));
        setFont(chkAutoNdLearnTime_, uiFont_);

        chkAutoNdSlowBrighten_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"明るく変化するときはゆっくり調光させる",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            ix, mainY + Scale(69), gw - Scale(32), Scale(21),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoNdSlowBrighten)), hInstance_, nullptr
        ));
        setFont(chkAutoNdSlowBrighten_, uiFont_);

        chkAutoNdSched_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"指定した時間帯のみ有効:",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            ix, mainY + Scale(96), Scale(186), Scale(24),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoNdSched)), hInstance_, nullptr
        ));
        setFont(chkAutoNdSched_, uiFont_);

        cmbAutoNdStart_ = addAutoNd(CreateWindowExW(
            0, L"COMBOBOX", L"",
            WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
            ix + Scale(190), mainY + Scale(94), Scale(82), Scale(220),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbAutoNdStart)), hInstance_, nullptr
        ));
        setFont(cmbAutoNdStart_, uiFont_);

        lblAutoNdTilde_ = addAutoNd(CreateWindowExW(
            0, L"STATIC", L"〜",
            WS_CHILD | SS_CENTER | SS_NOPREFIX,
            ix + Scale(274), mainY + Scale(98), Scale(22), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblAutoNdTilde_, uiFont_);

        cmbAutoNdEnd_ = addAutoNd(CreateWindowExW(
            0, L"COMBOBOX", L"",
            WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
            ix + Scale(298), mainY + Scale(94), Scale(82), Scale(220),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbAutoNdEnd)), hInstance_, nullptr
        ));
        setFont(cmbAutoNdEnd_, uiFont_);

        // 00:00 〜 23:30 (30 分刻み 48 項目) を登録
        for (int mins = 0; mins < 24 * 60; mins += 30) {
            wchar_t tbuf[16]{};
            std::swprintf(tbuf, ARRAYSIZE(tbuf), L"%02d:%02d", mins / 60, mins % 60);
            SendMessageW(cmbAutoNdStart_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(tbuf));
            SendMessageW(cmbAutoNdEnd_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(tbuf));
        }

        // 2. 許容光量の調整・学習グループ（リアルタイム画面光量バー＋許容光量つまみ統合）
        const int liveY = pageY + Scale(170);
        grpAutoNdLive_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"許容光量の調整・学習",
            WS_CHILD | BS_GROUPBOX,
            gx, liveY, gw, Scale(226),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpAutoNdLive_, uiFont_);

        lblAutoNdCurrent_ = addAutoNd(CreateWindowExW(
            0, L"STATIC", L"現在の画面光量: --",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, liveY + Scale(22), Scale(156), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblAutoNdCurrent_, uiFont_);

        lblAutoNdTargetValue_ = addAutoNd(CreateWindowExW(
            0, L"STATIC", L"",
            WS_CHILD | SS_RIGHT | SS_NOPREFIX,
            gx + gw - Scale(258), liveY + Scale(22), Scale(242), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblAutoNdTargetValue_, boldFont_);

        autoNdSlider_ = addAutoNd(CreateWindowExW(
            0, kAutoNdSliderClass, L"",
            WS_CHILD,
            gx + Scale(12), liveY + Scale(44), gw - Scale(24), Scale(54),
            hwnd, nullptr, hInstance_, this
        ));

        lblAutoNdLiveStatus_ = addAutoNd(CreateWindowExW(
            0, L"STATIC", L"状態: 停止中",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, liveY + Scale(102), gw - Scale(32), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblAutoNdLiveStatus_, helpFont_);

        const int uBtnH = Scale(28);
        btnAutoNdLearnNow_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"今の光量を基準として学習",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix, liveY + Scale(128), Scale(204), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnAutoNdLearnNow)), hInstance_, nullptr
        ));
        setFont(btnAutoNdLearnNow_, uiFont_);

        btnAutoNdResetLearn_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"学習をリセット",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix + Scale(214), liveY + Scale(128), Scale(126), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnAutoNdResetLearn)), hInstance_, nullptr
        ));
        setFont(btnAutoNdResetLearn_, uiFont_);

        lblAutoNdHint_ = addAutoNd(CreateWindowExW(
            0, L"STATIC",
            L"※ 色付きバー（現在の画面光量）がつまみ（許容光量）を超えると自動で減光し、\r\n"
            L"　下回ると元の明るさへ戻ります（一時 OFF・緊急解除中は一時停止）。",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, liveY + Scale(166), gw - Scale(32), Scale(40),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblAutoNdHint_, helpFont_);
    }
}

// ============================================================================
// オート ND 統合ライブ画面光量バー ＋ 目標上限スライダー（スケール 0 〜 100、設定上限 10 〜 95）
// ============================================================================

float SettingsWindow::AutoNdAplToX(int width, double apl) const {
    const float pad = static_cast<float>(Scale(16));
    const float usable = (std::max)(1.0f, static_cast<float>(width) - pad * 2.0f);
    const float ratio = static_cast<float>(std::clamp(apl / static_cast<double>(kAutoNdScaleMax), 0.0, 1.0));
    return pad + usable * ratio;
}

int SettingsWindow::AutoNdXToApl(HWND sliderHwnd, int x) const {
    RECT rc{};
    GetClientRect(sliderHwnd, &rc);
    const float pad = static_cast<float>(Scale(16));
    const float usable = (std::max)(1.0f, static_cast<float>(rc.right - rc.left) - pad * 2.0f);
    const float ratio = (static_cast<float>(x) - pad) / usable;
    const int apl = static_cast<int>(std::lround(ratio * static_cast<float>(kAutoNdScaleMax)));
    return ClampInt(apl, kMinAutoNdTargetApl, kMaxAutoNdTargetApl);
}

bool SettingsWindow::HitTestAutoNdThumb(HWND sliderHwnd, int x, int y) const {
    RECT rc{};
    GetClientRect(sliderHwnd, &rc);
    const int width = rc.right - rc.left;
    const float trackY = static_cast<float>(Scale(18));
    const float thumbX = AutoNdAplToX(width, static_cast<double>(GetEffectiveAutoNdTargetApl(currentAutoNd_)));
    const float dx = std::fabs(static_cast<float>(x) - thumbX);
    const float dy = std::fabs(static_cast<float>(y) - trackY);
    return (dx <= static_cast<float>(Scale(15)) && dy <= static_cast<float>(Scale(18)));
}

void SettingsWindow::PaintAutoNdSlider(HWND sliderHwnd, HDC hdc) {
    RECT rc{};
    GetClientRect(sliderHwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    HDC memDc = CreateCompatibleDC(hdc);
    if (memDc == nullptr) {
        return;
    }
    if (autoNdBackBmp_ == nullptr || autoNdBackW_ != w || autoNdBackH_ != h) {
        if (autoNdBackBmp_ != nullptr) {
            DeleteObject(autoNdBackBmp_);
            autoNdBackBmp_ = nullptr;
        }
        autoNdBackBmp_ = CreateCompatibleBitmap(hdc, w, h);
        autoNdBackW_ = w;
        autoNdBackH_ = h;
    }
    if (autoNdBackBmp_ == nullptr) {
        DeleteDC(memDc);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(memDc, autoNdBackBmp_);
    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        const bool isEnabled = currentAutoNd_.enabled;
        const Gdiplus::Color bgColor(255, GetRValue(pageBgColor_), GetGValue(pageBgColor_), GetBValue(pageBgColor_));
        const Gdiplus::Color trackColor = isEnabled
            ? Gdiplus::Color(255, 220, 224, 232)
            : Gdiplus::Color(255, 228, 230, 234);
        const Gdiplus::Color liveNormalColor = isEnabled
            ? Gdiplus::Color(255, 64, 186, 236)   // 許容内: NDGlass シアン
            : Gdiplus::Color(255, 198, 202, 210);
        const Gdiplus::Color liveOverColor = isEnabled
            ? Gdiplus::Color(255, 240, 152, 36)   // 超過: アンバー
            : Gdiplus::Color(255, 198, 202, 210);
        const Gdiplus::Color accentColor = isEnabled
            ? Gdiplus::Color(255, 0, 120, 212)
            : Gdiplus::Color(255, 174, 180, 190);
        const Gdiplus::Color thumbFill = isEnabled
            ? Gdiplus::Color(255, 255, 255, 255)
            : Gdiplus::Color(255, 244, 245, 247);
        const Gdiplus::Color thumbBorder = isEnabled
            ? Gdiplus::Color(255, 176, 184, 198)
            : Gdiplus::Color(255, 202, 206, 214);
        const Gdiplus::Color tickColor = isEnabled
            ? Gdiplus::Color(255, 148, 154, 166)
            : Gdiplus::Color(255, 196, 200, 208);
        const Gdiplus::Color tickTextColor = isEnabled
            ? Gdiplus::Color(255, 92, 98, 108)
            : Gdiplus::Color(255, 160, 164, 172);

        g.Clear(bgColor);

        const float trackY = static_cast<float>(Scale(18));
        const float trackH = static_cast<float>((std::max)(8, Scale(9)));
        const int effectiveTarget = GetEffectiveAutoNdTargetApl(currentAutoNd_);
        const float x0 = AutoNdAplToX(w, 0.0);
        const float xMax = AutoNdAplToX(w, static_cast<double>(kAutoNdScaleMax));
        const float xTarget = AutoNdAplToX(w, static_cast<double>(effectiveTarget));

        // 1. 背景トラック
        {
            Gdiplus::GraphicsPath trackPath;
            AddRoundedRectPath(trackPath, x0, trackY - trackH * 0.5f, xMax - x0, trackH, trackH * 0.5f);
            Gdiplus::SolidBrush trackBrush(trackColor);
            g.FillPath(&trackBrush, &trackPath);
        }

        // 2. 現在の実効画面光量バー（減光後の明るさをリアルタイム表示）
        if (liveAutoNdHasSample_ && liveAutoNdApl_ > 0.5) {
            const float xLive = AutoNdAplToX(w, liveAutoNdApl_);
            const float fillW = (std::max)(trackH, xLive - x0);
            const bool overTarget = liveAutoNdApl_ > ComputeAutoNdOverThreshold(effectiveTarget);
            Gdiplus::GraphicsPath livePath;
            AddRoundedRectPath(livePath, x0, trackY - trackH * 0.5f, (std::min)(xMax - x0, fillW), trackH, trackH * 0.5f);
            Gdiplus::SolidBrush liveBrush(overTarget ? liveOverColor : liveNormalColor);
            g.FillPath(&liveBrush, &livePath);
        }

        // 3. 目盛り（0 / 35 / 70 / 100）
        {
            Gdiplus::Pen tickPen(tickColor, 1.0f);
            Gdiplus::FontFamily fontFamily(L"Yu Gothic UI");
            Gdiplus::Font tickFont(&fontFamily, static_cast<Gdiplus::REAL>(Scale(10)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            Gdiplus::SolidBrush textBrush(tickTextColor);
            Gdiplus::StringFormat fmt;

            const float tickTop = trackY + static_cast<float>(Scale(11));
            const float tickBot = tickTop + static_cast<float>(Scale(4));
            const float labelY = tickBot + static_cast<float>(Scale(2));

            struct TickSpec { int val; const wchar_t* label; };
            constexpr TickSpec kTicks[] = {
                { 0, L"0 (暗)" },
                { 35, L"35" },
                { 70, L"70" },
                { 100, L"100 (明)" },
            };
            for (const auto& tk : kTicks) {
                const float tx = AutoNdAplToX(w, static_cast<double>(tk.val));
                g.DrawLine(&tickPen, tx, tickTop, tx, tickBot);

                Gdiplus::RectF textRect(tx - static_cast<float>(Scale(28)), labelY, static_cast<float>(Scale(56)), static_cast<float>(Scale(16)));
                if (tk.val == 0) {
                    fmt.SetAlignment(Gdiplus::StringAlignmentNear);
                    textRect.X = tx - static_cast<float>(Scale(4));
                } else if (tk.val == 100) {
                    fmt.SetAlignment(Gdiplus::StringAlignmentFar);
                    textRect.X = tx - static_cast<float>(Scale(52));
                } else {
                    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
                }
                g.DrawString(tk.label, -1, &tickFont, textRect, &fmt, &textBrush);
            }
        }

        // 4. 目標上限つまみ（全般タブのデュアルスライダーと統一デザイン）
        {
            const float outerR = static_cast<float>(Scale(9));
            const float innerR = autoNdDragging_
                ? static_cast<float>(Scale(4))
                : (autoNdHoverThumb_ ? static_cast<float>(Scale(6)) : static_cast<float>(Scale(5)));

            Gdiplus::SolidBrush shadowBrush(Gdiplus::Color(40, 0, 0, 0));
            g.FillEllipse(&shadowBrush, xTarget - outerR, trackY - outerR + 1.0f, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::SolidBrush outerBrush(thumbFill);
            g.FillEllipse(&outerBrush, xTarget - outerR, trackY - outerR, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::Pen borderPen(thumbBorder, 1.0f);
            g.DrawEllipse(&borderPen, xTarget - outerR, trackY - outerR, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::SolidBrush innerBrush(accentColor);
            g.FillEllipse(&innerBrush, xTarget - innerR, trackY - innerR, innerR * 2.0f, innerR * 2.0f);
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteDC(memDc);
}

LRESULT CALLBACK SettingsWindow::AutoNdSliderProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandleAutoNdSliderMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void SettingsWindow::ApplyAutoNdSliderTarget(int desiredEffective) {
    AutoNdSettings orig = currentAutoNd_;
    orig.timeOffsets = autoNdDragOrigOffsets_;
    const double origOffset = GetCurrentAutoNdTimeOffset(orig);
    const double rawBase = static_cast<double>(desiredEffective) - origOffset;
    const int clampedBase = ClampInt(
        static_cast<int>(std::lround(rawBase)),
        kMinAutoNdTargetApl,
        kMaxAutoNdTargetApl
    );

    currentAutoNd_.targetApl = clampedBase;
    currentAutoNd_.timeOffsets = autoNdDragOrigOffsets_;

    // 全体基準が端 (10 / 95) に突き当たってなお残差がある場合のみ、全スロットを平行シフトして端まで届かせる
    const double residual = static_cast<double>(desiredEffective) - (static_cast<double>(clampedBase) + origOffset);
    if (currentAutoNd_.learnTimeOfDay && std::fabs(residual) >= 0.5) {
        for (double& off : currentAutoNd_.timeOffsets) {
            const double shifted = std::clamp(off + residual, -kMaxAutoNdTimeOffset, kMaxAutoNdTimeOffset);
            const double rounded = std::round(shifted * 10.0) / 10.0;
            off = (std::fabs(rounded) < 0.05) ? 0.0 : rounded;
        }
    }
}

LRESULT SettingsWindow::HandleAutoNdSliderMessage(HWND sliderHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(sliderHwnd, &ps);
            PaintAutoNdSlider(sliderHwnd, hdc);
            EndPaint(sliderHwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
        case WM_PRINT:
            PaintAutoNdSlider(sliderHwnd, reinterpret_cast<HDC>(wParam));
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                const bool interactive = currentAutoNd_.enabled && (autoNdDragging_ || autoNdHoverThumb_);
                SetCursor(LoadCursorW(nullptr, interactive ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            if (!currentAutoNd_.enabled) {
                return 0;
            }
            const int x = static_cast<short>(LOWORD(lParam));
            autoNdDragOrigTarget_ = currentAutoNd_.targetApl;
            autoNdDragOrigOffsets_ = currentAutoNd_.timeOffsets;
            autoNdDragging_ = true;
            autoNdHoverThumb_ = true;
            SetCapture(sliderHwnd);

            ApplyAutoNdSliderTarget(AutoNdXToApl(sliderHwnd, x));
            UpdateAutoNdTargetDisplay();
            InvalidateRect(sliderHwnd, nullptr, FALSE);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!currentAutoNd_.enabled) {
                return 0;
            }
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));
            if (autoNdDragging_) {
                const int prevEffective = GetEffectiveAutoNdTargetApl(currentAutoNd_);
                const int desiredEffective = AutoNdXToApl(sliderHwnd, x);
                if (desiredEffective != prevEffective) {
                    ApplyAutoNdSliderTarget(desiredEffective);
                    UpdateAutoNdTargetDisplay();
                }
            } else {
                const bool hover = HitTestAutoNdThumb(sliderHwnd, x, y);
                if (hover != autoNdHoverThumb_) {
                    autoNdHoverThumb_ = hover;
                    InvalidateRect(sliderHwnd, nullptr, FALSE);
                }
                if (!autoNdMouseTracking_) {
                    TRACKMOUSEEVENT tme{};
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = sliderHwnd;
                    autoNdMouseTracking_ = (TrackMouseEvent(&tme) != FALSE);
                }
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            autoNdMouseTracking_ = false;
            if (!autoNdDragging_ && autoNdHoverThumb_) {
                autoNdHoverThumb_ = false;
                InvalidateRect(sliderHwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP: {
            if (autoNdDragging_) {
                autoNdDragging_ = false;
                if (GetCapture() == sliderHwnd) {
                    ReleaseCapture();
                }
                UpdateAutoNdTargetDisplay();
                InvalidateRect(sliderHwnd, nullptr, FALSE);
                if (callbacks_.onCommitAutoNd) {
                    callbacks_.onCommitAutoNd(currentAutoNd_);
                }
                RefreshAutoNdLiveMeter();
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            if (autoNdDragging_) {
                autoNdDragging_ = false;
                currentAutoNd_.targetApl = autoNdDragOrigTarget_;
                currentAutoNd_.timeOffsets = autoNdDragOrigOffsets_;
                UpdateAutoNdTargetDisplay();
                InvalidateRect(sliderHwnd, nullptr, FALSE);
            }
            return 0;

        default:
            break;
    }

    return DefWindowProcW(sliderHwnd, msg, wParam, lParam);
}

void SettingsWindow::RefreshAutoNdLiveMeter() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }
    if (callbacks_.onQueryAutoNdLive) {
        double apl = 0.0;
        AutoNdLiveState state = AutoNdLiveState::Disabled;
        liveAutoNdHasSample_ = callbacks_.onQueryAutoNdLive(apl, state);
        liveAutoNdApl_ = apl;
        liveAutoNdState_ = state;
    }

    wchar_t curBuf[96]{};
    if (liveAutoNdHasSample_) {
        std::swprintf(curBuf, ARRAYSIZE(curBuf), L"現在の画面光量: %.0f", liveAutoNdApl_);
    } else {
        std::swprintf(curBuf, ARRAYSIZE(curBuf), L"現在の画面光量: 計測待機中");
    }
    const std::wstring curText(curBuf);
    if (curText != lastLiveCurrentText_) {
        lastLiveCurrentText_ = curText;
        SetWindowTextW(lblAutoNdCurrent_, curText.c_str());
    }

    wchar_t learnStr[64]{};
    if (currentAutoNd_.learnedCount > 0) {
        std::swprintf(learnStr, ARRAYSIZE(learnStr), L"学習 %d 回", currentAutoNd_.learnedCount);
    } else {
        std::swprintf(learnStr, ARRAYSIZE(learnStr), L"既定値");
    }

    wchar_t stateStr[96]{};
    switch (liveAutoNdState_) {
        case AutoNdLiveState::Disabled:
            std::swprintf(stateStr, ARRAYSIZE(stateStr), L"停止中（オート ND OFF）");
            break;
        case AutoNdLiveState::OutsideSchedule:
            std::swprintf(
                stateStr,
                ARRAYSIZE(stateStr),
                L"時間帯外・待機中（%02d:%02d 〜 %02d:%02d）",
                currentAutoNd_.startMinutes / 60, currentAutoNd_.startMinutes % 60,
                currentAutoNd_.endMinutes / 60, currentAutoNd_.endMinutes % 60
            );
            break;
        case AutoNdLiveState::PausedByDimmerOff:
            std::swprintf(stateStr, ARRAYSIZE(stateStr), L"一時停止中（フィルター一時 OFF）");
            break;
        case AutoNdLiveState::PausedByReset:
            std::swprintf(stateStr, ARRAYSIZE(stateStr), L"一時停止中（リセット後）");
            break;
        case AutoNdLiveState::PausedByFullscreen:
            std::swprintf(stateStr, ARRAYSIZE(stateStr), L"一時停止中（フルスクリーン）");
            break;
        case AutoNdLiveState::PausedByAppRule:
            std::swprintf(stateStr, ARRAYSIZE(stateStr), L"一時停止中（アプリ別ルール）");
            break;
        case AutoNdLiveState::PausedByIdleDim:
            std::swprintf(stateStr, ARRAYSIZE(stateStr), L"一時停止中（省エネ減光中）");
            break;
        case AutoNdLiveState::Running:
            if (liveAutoNdHasSample_ &&
                liveAutoNdApl_ > ComputeAutoNdOverThreshold(GetEffectiveAutoNdTargetApl(currentAutoNd_))) {
                std::swprintf(stateStr, ARRAYSIZE(stateStr), L"稼働中（自動減光中）");
            } else {
                std::swprintf(stateStr, ARRAYSIZE(stateStr), L"稼働中（許容内）");
            }
            break;
    }

    wchar_t status[256]{};
    std::swprintf(status, ARRAYSIZE(status), L"状態: %s  \u2022  %s", stateStr, learnStr);
    const std::wstring statusText(status);
    if (statusText != lastLiveStatusText_) {
        lastLiveStatusText_ = statusText;
        SetWindowTextW(lblAutoNdLiveStatus_, statusText.c_str());
    }

    UpdateAutoNdTargetDisplay();

    const int effTarget = GetEffectiveAutoNdTargetApl(currentAutoNd_);
    const bool sliderVisualChanged =
        (liveAutoNdHasSample_ != lastLiveRenderedHasSample_) ||
        (effTarget != lastLiveRenderedTarget_) ||
        (liveAutoNdHasSample_ && std::fabs(liveAutoNdApl_ - lastLiveRenderedApl_) >= 0.4);
    if (sliderVisualChanged && autoNdSlider_ != nullptr) {
        lastLiveRenderedHasSample_ = liveAutoNdHasSample_;
        lastLiveRenderedApl_ = liveAutoNdApl_;
        lastLiveRenderedTarget_ = effTarget;
        InvalidateRect(autoNdSlider_, nullptr, FALSE);
    }
}

void SettingsWindow::UpdateAutoNdTargetDisplay() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }
    const int effTarget = GetEffectiveAutoNdTargetApl(currentAutoNd_);
    const double curOff = GetCurrentAutoNdTimeOffset(currentAutoNd_);
    const int tenths = static_cast<int>(std::lround(curOff * 10.0));
    wchar_t valBuf[96]{};
    if (tenths != 0) {
        const std::wstring offStr = FormatSignedTenthWide(curOff);
        std::swprintf(valBuf, ARRAYSIZE(valBuf), L"許容光量: %d（時間帯補正 %s）", effTarget, offStr.c_str());
    } else {
        std::swprintf(valBuf, ARRAYSIZE(valBuf), L"許容光量: %d", effTarget);
    }
    const std::wstring targetText(valBuf);
    if (targetText != lastLiveTargetText_) {
        lastLiveTargetText_ = targetText;
        SetWindowTextW(lblAutoNdTargetValue_, targetText.c_str());
    }
    if (effTarget != lastLiveRenderedTarget_ && autoNdSlider_ != nullptr) {
        lastLiveRenderedTarget_ = effTarget;
        InvalidateRect(autoNdSlider_, nullptr, FALSE);
    }
}

void SettingsWindow::UpdateAutoNdUi() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }
    const bool en = currentAutoNd_.enabled;
    SetCheckboxIfChanged(chkAutoNdEnabled_, en);
    SetCheckboxIfChanged(chkAutoNdLearn_, currentAutoNd_.learnFromWheel);
    SetCheckboxIfChanged(chkAutoNdLearnTime_, currentAutoNd_.learnTimeOfDay);
    SetCheckboxIfChanged(chkAutoNdSlowBrighten_, currentAutoNd_.slowBrighten);
    SetCheckboxIfChanged(chkAutoNdSched_, currentAutoNd_.scheduleEnabled);

    const int startIdx = ClampInt(currentAutoNd_.startMinutes / 30, 0, 47);
    const int endIdx = ClampInt(currentAutoNd_.endMinutes / 30, 0, 47);
    SetComboSelIfChanged(cmbAutoNdStart_, startIdx);
    SetComboSelIfChanged(cmbAutoNdEnd_, endIdx);

    // オート ND が OFF のときは下の全コントロールをグレーアウト＆操作無効化する
    EnableWindowIfChanged(grpAutoNdMain_, en);
    EnableWindowIfChanged(chkAutoNdLearn_, en);
    EnableWindowIfChanged(chkAutoNdLearnTime_, en && currentAutoNd_.learnFromWheel);
    EnableWindowIfChanged(chkAutoNdSlowBrighten_, en);
    EnableWindowIfChanged(chkAutoNdSched_, en);
    EnableWindowIfChanged(cmbAutoNdStart_, en && currentAutoNd_.scheduleEnabled);
    EnableWindowIfChanged(lblAutoNdTilde_, en && currentAutoNd_.scheduleEnabled);
    EnableWindowIfChanged(cmbAutoNdEnd_, en && currentAutoNd_.scheduleEnabled);

    EnableWindowIfChanged(grpAutoNdLive_, en);
    EnableWindowIfChanged(lblAutoNdCurrent_, en);
    EnableWindowIfChanged(lblAutoNdTargetValue_, en);
    EnableWindowIfChanged(autoNdSlider_, en);
    EnableWindowIfChanged(lblAutoNdLiveStatus_, en);
    EnableWindowIfChanged(btnAutoNdLearnNow_, en);
    EnableWindowIfChanged(btnAutoNdResetLearn_, en);
    EnableWindowIfChanged(lblAutoNdHint_, en);

    if (!en) {
        autoNdDragging_ = false;
        autoNdHoverThumb_ = false;
    }
    if (autoNdSlider_ != nullptr) {
        InvalidateRect(autoNdSlider_, nullptr, FALSE);
    }

    UpdateAutoNdTargetDisplay();
    RefreshAutoNdLiveMeter();
    UpdateTimelineUi();
}

} // namespace ndglass
