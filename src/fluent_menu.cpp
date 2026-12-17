#include "fluent_menu.h"

#include <windows.h>
#include <objidl.h>
#include <dwmapi.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "config.h"

namespace ndglass {

namespace {

constexpr wchar_t kFluentMenuClassName[] = L"NDGlassFluentContextMenu_v3";
constexpr UINT_PTR kShiftPollTimerId = 1;
constexpr UINT kShiftPollIntervalMs = 50;

// DWM 属性定数（Windows 11 純正角丸・ダーク属性・繊細な 1px 枠線）
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaBorderColor = 34;
constexpr DWORD kDwmwcpRound = 2;

int ScalePx(int logicalPx, UINT dpi) {
    return MulDiv(logicalPx, static_cast<int>(dpi), 96);
}

void AddRoundedRect(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    const float radius = (std::min)(r, (std::min)(w, h) * 0.5f);
    const float d = radius * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

// Segoe Fluent Icons が利用可能ならそちらを、無ければ Segoe MDL2 Assets を使う
const wchar_t* ResolveIconFontName() {
    static const wchar_t* cached = []() -> const wchar_t* {
        Gdiplus::FontFamily fluent(L"Segoe Fluent Icons");
        if (fluent.IsAvailable()) {
            return L"Segoe Fluent Icons";
        }
        return L"Segoe MDL2 Assets";
    }();
    return cached;
}

struct MenuItemLayout {
    RECT rect{};
};

struct FluentMenuState {
    HWND hwnd = nullptr;
    UINT dpi = 96;
    bool isDark = false;
    POINT anchorPt{};
    bool openUpward = true;
    bool shiftHeld = false;

    std::function<std::vector<FluentMenuItem>(bool)> buildItems;
    std::vector<FluentMenuItem> items;
    std::vector<MenuItemLayout> layouts;

    int targetX = 0;
    int targetY = 0;
    int clientW = 0;
    int clientH = 0;

    int hoverIndex = -1;
    int pressedIndex = -1;
    bool mouseTracking = false;
    UINT selectedCommand = 0;
    bool done = false;

    void RebuildAndLayout(bool applyWindowBoundsNow) {
        items = buildItems ? buildItems(shiftHeld) : std::vector<FluentMenuItem>{};
        layouts.clear();
        layouts.resize(items.size());

        const auto s = [this](int px) { return ScalePx(px, dpi); };
        const int padX = s(4);
        const int padY = s(4);
        const int itemH = s(34);
        const int sepH = s(9);

        int maxTextWidth = s(228);
        {
            Gdiplus::Bitmap measureBmp(1, 1, PixelFormat32bppARGB);
            Gdiplus::Graphics g(&measureBmp);
            g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

            Gdiplus::FontFamily textFamily(L"Yu Gothic UI");
            Gdiplus::Font textFont(&textFamily, static_cast<Gdiplus::REAL>(s(13)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            Gdiplus::Font shortFont(&textFamily, static_cast<Gdiplus::REAL>(s(11)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            Gdiplus::StringFormat fmt(Gdiplus::StringFormatFlagsNoWrap);

            for (const auto& item : items) {
                if (item.isSeparator) {
                    continue;
                }
                Gdiplus::RectF labelBox{};
                g.MeasureString(item.label.c_str(), -1, &textFont, Gdiplus::PointF(0, 0), &fmt, &labelBox);

                float rowW = static_cast<float>(s(12 + 26 + 14)) + labelBox.Width;
                if (!item.shortcutText.empty()) {
                    Gdiplus::RectF scBox{};
                    g.MeasureString(item.shortcutText.c_str(), -1, &shortFont, Gdiplus::PointF(0, 0), &fmt, &scBox);
                    rowW += static_cast<float>(s(22)) + scBox.Width;
                }
                maxTextWidth = (std::max)(maxTextWidth, static_cast<int>(std::ceil(rowW)));
            }
        }

        clientW = (std::max)(s(254), maxTextWidth + padX * 2);

        int y = padY;
        for (size_t i = 0; i < items.size(); ++i) {
            const int h = items[i].isSeparator ? sepH : itemH;
            layouts[i].rect = RECT{ padX, y, clientW - padX, y + h };
            y += h;
        }
        clientH = y + padY;

        ComputeTargetOrigin();

        if (hoverIndex >= static_cast<int>(items.size()) ||
            (hoverIndex >= 0 && (items[hoverIndex].isSeparator || !items[hoverIndex].enabled))) {
            hoverIndex = -1;
        }
        pressedIndex = -1;

        if (applyWindowBoundsNow && hwnd != nullptr) {
            SetWindowPos(
                hwnd,
                HWND_TOPMOST,
                targetX,
                targetY,
                clientW,
                clientH,
                SWP_NOACTIVATE | SWP_NOOWNERZORDER
            );
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void ComputeTargetOrigin() {
        HMONITOR hMon = MonitorFromPoint(anchorPt, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        RECT bounds = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
        if (GetMonitorInfoW(hMon, &mi)) {
            bounds = mi.rcWork;
        }

        const int margin = ScalePx(6, dpi);
        int x = anchorPt.x;
        int y = openUpward ? (anchorPt.y - clientH - margin) : (anchorPt.y + margin);

        if (x + clientW > bounds.right - margin) {
            x = bounds.right - clientW - margin;
        }
        if (x < bounds.left + margin) {
            x = bounds.left + margin;
        }
        if (y < bounds.top + margin) {
            y = bounds.top + margin;
        }
        if (y + clientH > bounds.bottom - margin) {
            y = bounds.bottom - clientH - margin;
        }

        targetX = x;
        targetY = y;
    }

    int HitTest(int x, int y) const {
        const POINT pt{ x, y };
        for (size_t i = 0; i < items.size(); ++i) {
            if (!items[i].isSeparator && items[i].enabled && PtInRect(&layouts[i].rect, pt)) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void MoveSelection(int direction) {
        if (items.empty()) {
            return;
        }
        const int count = static_cast<int>(items.size());
        int idx = hoverIndex;
        for (int step = 0; step < count; ++step) {
            if (idx < 0) {
                idx = (direction > 0) ? 0 : (count - 1);
            } else {
                idx = (idx + direction + count) % count;
            }
            if (!items[idx].isSeparator && items[idx].enabled) {
                if (hoverIndex != idx) {
                    hoverIndex = idx;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return;
            }
        }
    }

    void Paint(HDC hdc) const {
        if (clientW <= 0 || clientH <= 0) {
            return;
        }

        const auto s = [this](int px) { return ScalePx(px, dpi); };

        // ダブルバッファリング＋ClearType で文字・アイコンをくっきり鮮明に描画
        Gdiplus::Bitmap backBuffer(clientW, clientH, PixelFormat32bppARGB);
        Gdiplus::Graphics g(&backBuffer);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        const Gdiplus::Color bgColor = isDark
            ? Gdiplus::Color(255, 44, 44, 46)
            : Gdiplus::Color(255, 249, 249, 250);
        const Gdiplus::Color hoverColor = isDark
            ? Gdiplus::Color(255, 62, 62, 66)
            : Gdiplus::Color(255, 236, 239, 244);
        const Gdiplus::Color pressColor = isDark
            ? Gdiplus::Color(255, 54, 54, 58)
            : Gdiplus::Color(255, 228, 232, 238);
        const Gdiplus::Color textColor = isDark
            ? Gdiplus::Color(255, 244, 244, 246)
            : Gdiplus::Color(255, 24, 26, 30);
        const Gdiplus::Color mutedColor = isDark
            ? Gdiplus::Color(255, 160, 164, 174)
            : Gdiplus::Color(255, 108, 114, 124);
        const Gdiplus::Color iconColor = isDark
            ? Gdiplus::Color(255, 232, 236, 244)
            : Gdiplus::Color(255, 40, 44, 52);
        const Gdiplus::Color accentColor = isDark
            ? Gdiplus::Color(255, 76, 212, 255)
            : Gdiplus::Color(255, 0, 103, 192);
        const Gdiplus::Color sepColor = isDark
            ? Gdiplus::Color(48, 255, 255, 255)
            : Gdiplus::Color(28, 0, 0, 0);

        g.Clear(bgColor);

        Gdiplus::FontFamily textFamily(L"Yu Gothic UI");
        Gdiplus::Font textFont(&textFamily, static_cast<Gdiplus::REAL>(s(13)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::Font shortFont(&textFamily, static_cast<Gdiplus::REAL>(s(11)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

        Gdiplus::FontFamily iconFamily(ResolveIconFontName());
        Gdiplus::Font iconFont(&iconFamily, static_cast<Gdiplus::REAL>(s(15)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);

        Gdiplus::StringFormat leftFmt(Gdiplus::StringFormatFlagsNoWrap);
        leftFmt.SetAlignment(Gdiplus::StringAlignmentNear);
        leftFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        Gdiplus::StringFormat centerFmt(Gdiplus::StringFormatFlagsNoWrap);
        centerFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        centerFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        Gdiplus::StringFormat rightFmt(Gdiplus::StringFormatFlagsNoWrap);
        rightFmt.SetAlignment(Gdiplus::StringAlignmentFar);
        rightFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);

        for (size_t i = 0; i < items.size(); ++i) {
            const auto& item = items[i];
            const RECT& rc = layouts[i].rect;

            if (item.isSeparator) {
                const float midY = static_cast<float>(rc.top + rc.bottom) * 0.5f;
                Gdiplus::Pen sepPen(sepColor, 1.0f);
                g.DrawLine(&sepPen, static_cast<float>(s(10)), midY, static_cast<float>(clientW - s(10)), midY);
                continue;
            }

            const bool isHovered = (static_cast<int>(i) == hoverIndex);
            const bool isPressed = (static_cast<int>(i) == pressedIndex);

            if (item.enabled && (isHovered || isPressed)) {
                Gdiplus::GraphicsPath hp;
                AddRoundedRect(
                    hp,
                    static_cast<float>(rc.left),
                    static_cast<float>(rc.top) + 1.0f,
                    static_cast<float>(rc.right - rc.left),
                    static_cast<float>(rc.bottom - rc.top) - 2.0f,
                    static_cast<float>(s(4))
                );
                Gdiplus::SolidBrush hb(isPressed ? pressColor : hoverColor);
                g.FillPath(&hb, &hp);
            }

            const float rowTop = static_cast<float>(rc.top);
            const float rowH = static_cast<float>(rc.bottom - rc.top);

            const std::wstring glyphToDraw = !item.iconGlyph.empty()
                ? item.iconGlyph
                : (item.checked ? L"\uE73E" : L"");
            if (!glyphToDraw.empty()) {
                const Gdiplus::Color ic = item.accentIcon
                    ? accentColor
                    : (item.enabled ? iconColor : mutedColor);
                Gdiplus::SolidBrush iconBrush(ic);
                Gdiplus::RectF iconRect(
                    static_cast<float>(rc.left + s(8)),
                    rowTop,
                    static_cast<float>(s(24)),
                    rowH
                );
                g.DrawString(glyphToDraw.c_str(), -1, &iconFont, iconRect, &centerFmt, &iconBrush);
            }

            Gdiplus::SolidBrush labelBrush(item.enabled ? textColor : mutedColor);
            const float textX = static_cast<float>(rc.left + s(38));
            const float textW = static_cast<float>(rc.right - s(12)) - textX;
            Gdiplus::RectF labelRect(textX, rowTop, textW, rowH);
            g.DrawString(item.label.c_str(), -1, &textFont, labelRect, &leftFmt, &labelBrush);

            if (!item.shortcutText.empty()) {
                Gdiplus::SolidBrush scBrush(mutedColor);
                Gdiplus::RectF scRect(textX, rowTop, textW, rowH);
                g.DrawString(item.shortcutText.c_str(), -1, &shortFont, scRect, &rightFmt, &scBrush);
            }
        }

        Gdiplus::Graphics screenG(hdc);
        screenG.DrawImage(&backBuffer, 0, 0);
    }
};

LRESULT CALLBACK FluentMenuWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<FluentMenuState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_NCCREATE: {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }

        case WM_CREATE: {
            if (st == nullptr) {
                return -1;
            }
            st->hwnd = hwnd;

            // Windows 11 純正の角丸・ふんわりドロップシャドウ・繊細な 1px 枠線
            const BOOL darkVal = st->isDark ? TRUE : FALSE;
            DwmSetWindowAttribute(hwnd, kDwmwaUseImmersiveDarkMode, &darkVal, sizeof(darkVal));

            const DWORD cornerPref = kDwmwcpRound;
            DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &cornerPref, sizeof(cornerPref));

            const COLORREF borderColor = st->isDark ? RGB(66, 68, 74) : RGB(214, 218, 224);
            DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &borderColor, sizeof(borderColor));

            // メニュー表示中の Shift 押下変化をリアルタイム監視
            SetTimer(hwnd, kShiftPollTimerId, kShiftPollIntervalMs, nullptr);
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (st != nullptr) {
                st->Paint(hdc);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (st != nullptr) {
                const int x = static_cast<short>(LOWORD(lParam));
                const int y = static_cast<short>(HIWORD(lParam));
                const int idx = st->HitTest(x, y);
                if (idx != st->hoverIndex) {
                    st->hoverIndex = idx;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                if (!st->mouseTracking) {
                    TRACKMOUSEEVENT tme{};
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = hwnd;
                    st->mouseTracking = (TrackMouseEvent(&tme) != FALSE);
                }
            }
            return 0;
        }

        case WM_MOUSELEAVE: {
            if (st != nullptr) {
                st->mouseTracking = false;
                if (st->hoverIndex != -1) {
                    st->hoverIndex = -1;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            if (st != nullptr) {
                const int x = static_cast<short>(LOWORD(lParam));
                const int y = static_cast<short>(HIWORD(lParam));
                st->pressedIndex = st->HitTest(x, y);
                if (st->pressedIndex >= 0) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            if (st != nullptr) {
                const int x = static_cast<short>(LOWORD(lParam));
                const int y = static_cast<short>(HIWORD(lParam));
                const int idx = st->HitTest(x, y);
                if (idx >= 0 && idx == st->pressedIndex) {
                    st->selectedCommand = st->items[idx].commandId;
                    st->done = true;
                    DestroyWindow(hwnd);
                } else if (st->pressedIndex != -1) {
                    st->pressedIndex = -1;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        }

        case WM_RBUTTONUP: {
            if (st != nullptr) {
                const int x = static_cast<short>(LOWORD(lParam));
                const int y = static_cast<short>(HIWORD(lParam));
                const int idx = st->HitTest(x, y);
                if (idx >= 0) {
                    st->selectedCommand = st->items[idx].commandId;
                    st->done = true;
                    DestroyWindow(hwnd);
                }
            }
            return 0;
        }

        case WM_KEYDOWN: {
            if (st != nullptr) {
                switch (wParam) {
                    case VK_ESCAPE:
                        st->selectedCommand = 0;
                        st->done = true;
                        DestroyWindow(hwnd);
                        return 0;

                    case VK_DOWN:
                        st->MoveSelection(1);
                        return 0;

                    case VK_UP:
                        st->MoveSelection(-1);
                        return 0;

                    case VK_RETURN:
                    case VK_SPACE:
                        if (st->hoverIndex >= 0 && st->hoverIndex < static_cast<int>(st->items.size())) {
                            const auto& item = st->items[st->hoverIndex];
                            if (!item.isSeparator && item.enabled) {
                                st->selectedCommand = item.commandId;
                                st->done = true;
                                DestroyWindow(hwnd);
                            }
                        }
                        return 0;

                    default:
                        break;
                }
            }
            return 0;
        }

        case WM_TIMER: {
            if (wParam == kShiftPollTimerId && st != nullptr && !st->done) {
                const bool nowShift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
                if (nowShift != st->shiftHeld) {
                    st->shiftHeld = nowShift;
                    st->RebuildAndLayout(true);
                }
            }
            return 0;
        }

        case WM_ACTIVATE: {
            if (LOWORD(wParam) == WA_INACTIVE && st != nullptr && !st->done) {
                st->done = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }

        case WM_DESTROY: {
            KillTimer(hwnd, kShiftPollTimerId);
            if (st != nullptr) {
                st->done = true;
            }
            return 0;
        }

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

UINT ShowFluentContextMenu(
    HWND ownerHwnd,
    POINT anchorPt,
    const std::function<std::vector<FluentMenuItem>(bool shiftHeld)>& buildItems
) {
    static bool classRegistered = false;
    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.style = CS_HREDRAW | CS_VREDRAW;
        wc.lpfnWndProc = FluentMenuWndProc;
        wc.hInstance = hInst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kFluentMenuClassName;
        RegisterClassExW(&wc);
        classRegistered = true;
    }

    FluentMenuState state;
    state.dpi = GetDpiForSystem();
    if (state.dpi == 0) {
        state.dpi = 96;
    }
    // アプリ側テーマ（設定ウィンドウと統一感のある見やすいテーマ）に追従
    state.isDark = IsSystemDarkMode();
    state.anchorPt = anchorPt;
    state.shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    state.buildItems = buildItems;

    HMONITOR hMon = MonitorFromPoint(anchorPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        const int midY = (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2;
        state.openUpward = (anchorPt.y >= midY);
    }

    state.RebuildAndLayout(false);

    // 純粋な WS_POPUP で即座にフルサイズ表示（自然な角丸・ふんわりドロップシャドウ・キビキビ動作）
    HWND menuHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kFluentMenuClassName,
        L"",
        WS_POPUP,
        state.targetX,
        state.targetY,
        state.clientW,
        state.clientH,
        ownerHwnd,
        nullptr,
        hInst,
        &state
    );

    if (menuHwnd != nullptr) {
        ShowWindow(menuHwnd, SW_SHOW);
        SetForegroundWindow(menuHwnd);
        SetFocus(menuHwnd);
        UpdateWindow(menuHwnd);

        MSG msg{};
        while (!state.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (msg.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(msg.wParam));
        }
    }

    return state.selectedCommand;
}

} // namespace ndglass
