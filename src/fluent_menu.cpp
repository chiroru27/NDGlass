#include "fluent_menu.h"

#include <windows.h>
#include <objidl.h>
#include <dwmapi.h>
#include <gdiplus.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <vector>

#include "config.h"

namespace ndglass {

namespace {

std::atomic<int> g_livePeekActiveCount{ 0 };

constexpr wchar_t kFluentMenuClassName[] = L"NDGlassFluentContextMenu_v3";
constexpr wchar_t kLivePeekClassName[] = L"NDGlassLivePeekOverlay_v1";
constexpr UINT_PTR kShiftPollTimerId = 1;
constexpr UINT kShiftPollIntervalMs = 50;
constexpr UINT_PTR kPeekDelayTimerId = 2;
constexpr UINT kPeekHoverDelayMs = 100;
constexpr UINT_PTR kPeekAnimTimerId = 3;
constexpr UINT kPeekFadeIntervalMs = 16;
constexpr UINT kPeekWatchIntervalMs = 120;
constexpr ULONGLONG kPeekFadeDurationMs = 220;
constexpr BYTE kPeekVeilMaxAlpha = 132;

// DWM 属性定数（Windows 11 純正角丸・ダーク属性・繊細な 1px 枠線）
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaBorderColor = 34;
constexpr DWORD kDwmwcpRound = 2;

LRESULT CALLBACK LivePeekWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;

        case WM_NCHITTEST:
            return HTTRANSPARENT;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (hdc != nullptr) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                HBRUSH br = CreateSolidBrush(RGB(14, 16, 22));
                if (br != nullptr) {
                    FillRect(hdc, &rc, br);
                    DeleteObject(br);
                }
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// 背面ベールの表示領域を算出する（タスクバーも含めモニター全体を覆いつつ下端 1px 縮めて「応答不可」発動を防止）
bool ComputeSafeVeilRectForWindow(HWND targetHwnd, RECT& outVeilRc) {
    HMONITOR hMon = (targetHwnd != nullptr && IsWindow(targetHwnd))
        ? MonitorFromWindow(targetHwnd, MONITOR_DEFAULTTONEAREST)
        : MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) {
        return false;
    }
    outVeilRc = mi.rcMonitor;
    outVeilRc.bottom = mi.rcMonitor.bottom - 1;
    return (outVeilRc.right - outVeilRc.left) > 0 && (outVeilRc.bottom - outVeilRc.top) > 0;
}

// 対象ウィンドウの可視実寸（outExtRc: DWM サムネイルと 1:1 対応）と画面内クリップ範囲（outVisRc）を算出する
bool ComputeTargetVisibleRect(HWND targetHwnd, RECT& outExtRc, RECT& outVisRc) {
    if (targetHwnd == nullptr || !IsWindow(targetHwnd) || !IsWindowVisible(targetHwnd) || IsIconic(targetHwnd)) {
        return false;
    }
    if (FAILED(DwmGetWindowAttribute(targetHwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &outExtRc, sizeof(outExtRc)))) {
        if (!GetWindowRect(targetHwnd, &outExtRc)) {
            return false;
        }
    }
    if ((outExtRc.right - outExtRc.left) <= 0 || (outExtRc.bottom - outExtRc.top) <= 0) {
        return false;
    }

    outVisRc = outExtRc;

    HMONITOR hMon = MonitorFromWindow(targetHwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    const bool hasMon = (GetMonitorInfoW(hMon, &mi) != FALSE);

    // 最大化時は所属モニター境界へ収め、隣接モニターへのわずかなはみ出しを防ぐ
    if (hasMon && IsZoomed(targetHwnd)) {
        RECT clipped{};
        if (IntersectRect(&clipped, &outVisRc, &mi.rcMonitor)) {
            outVisRc = clipped;
        }
    }

    // 仮想スクリーン（マルチモニター全体）境界へクリップ
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw > 0 && vh > 0) {
        RECT virtRc{ vx, vy, vx + vw, vy + vh };
        RECT clipped{};
        if (!IntersectRect(&clipped, &outVisRc, &virtRc)) {
            return false;
        }
        outVisRc = clipped;
    }

    // 対象自体がモニター全域と一致する場合も 1px 縮めて Windows 11「応答不可」発動を防ぐ
    if (hasMon &&
        outVisRc.left <= mi.rcMonitor.left &&
        outVisRc.top <= mi.rcMonitor.top &&
        outVisRc.right >= mi.rcMonitor.right &&
        outVisRc.bottom >= mi.rcMonitor.bottom) {
        outVisRc.bottom = mi.rcMonitor.bottom - 1;
    }

    return (outVisRc.right - outVisRc.left) > 0 && (outVisRc.bottom - outVisRc.top) > 0;
}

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
    bool isSubmenu = false;
    FluentMenuState* parentState = nullptr;
    std::unique_ptr<FluentMenuState> childSubmenu;
    int openSubmenuIndex = -1;
    bool submenuFocused = false;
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

    // サブメニュー表示中の実寸位置ライブ Peek（公開 DWM API のみ）
    HWND submenuPeekTargetHwnd = nullptr;
    HWND peekTargetHwnd = nullptr;
    HWND peekPendingHwnd = nullptr;
    HWND peekVeilHwnd = nullptr;
    HWND peekOverlayHwnd = nullptr;
    HTHUMBNAIL peekThumb = nullptr;
    RECT peekLastVisRc{};
    ULONGLONG peekFadeStartTick = 0;
    BYTE peekLastOpacity = 0;
    bool peekFading = false;
    bool peekCounted = false;

    ~FluentMenuState() {
        CloseLivePeek();
        CloseSubmenu();
    }

    void CloseLivePeek() {
        if (peekCounted) {
            g_livePeekActiveCount.fetch_sub(1, std::memory_order_relaxed);
            peekCounted = false;
        }
        if (hwnd != nullptr && IsWindow(hwnd)) {
            KillTimer(hwnd, kPeekDelayTimerId);
            KillTimer(hwnd, kPeekAnimTimerId);
        }
        if (peekThumb != nullptr) {
            DwmUnregisterThumbnail(peekThumb);
            peekThumb = nullptr;
        }
        if (peekOverlayHwnd != nullptr) {
            if (IsWindow(peekOverlayHwnd)) {
                DestroyWindow(peekOverlayHwnd);
            }
            peekOverlayHwnd = nullptr;
        }
        if (peekVeilHwnd != nullptr) {
            if (IsWindow(peekVeilHwnd)) {
                DestroyWindow(peekVeilHwnd);
            }
            peekVeilHwnd = nullptr;
        }
        peekTargetHwnd = nullptr;
        peekPendingHwnd = nullptr;
        peekLastVisRc = RECT{};
        peekFadeStartTick = 0;
        peekLastOpacity = 0;
        peekFading = false;
    }

    bool UpdateLivePeekGeometry(BYTE thumbOpacity) {
        if (peekOverlayHwnd == nullptr || !IsWindow(peekOverlayHwnd) || peekThumb == nullptr) {
            return false;
        }
        RECT extRc{};
        RECT visRc{};
        if (!ComputeTargetVisibleRect(peekTargetHwnd, extRc, visRc)) {
            CloseLivePeek();
            return false;
        }

        const int visW = visRc.right - visRc.left;
        const int visH = visRc.bottom - visRc.top;
        const bool rectChanged =
            (visRc.left != peekLastVisRc.left) ||
            (visRc.top != peekLastVisRc.top) ||
            (visRc.right != peekLastVisRc.right) ||
            (visRc.bottom != peekLastVisRc.bottom);

        HWND menuAnchorHwnd = (parentState != nullptr && parentState->hwnd != nullptr && IsWindow(parentState->hwnd))
            ? parentState->hwnd
            : hwnd;

        if (rectChanged) {
            SetWindowPos(
                peekOverlayHwnd,
                menuAnchorHwnd,
                visRc.left,
                visRc.top,
                visW,
                visH,
                SWP_NOACTIVATE
            );
            RECT veilRc{};
            if (peekVeilHwnd != nullptr && IsWindow(peekVeilHwnd) && ComputeSafeVeilRectForWindow(peekTargetHwnd, veilRc)) {
                SetWindowPos(
                    peekVeilHwnd,
                    peekOverlayHwnd,
                    veilRc.left,
                    veilRc.top,
                    veilRc.right - veilRc.left,
                    veilRc.bottom - veilRc.top,
                    SWP_NOACTIVATE
                );
            }
            peekLastVisRc = visRc;
        }

        SIZE srcSz{};
        if (FAILED(DwmQueryThumbnailSourceSize(peekThumb, &srcSz)) || srcSz.cx <= 0 || srcSz.cy <= 0) {
            CloseLivePeek();
            return false;
        }

        // 位置も不透明度も変化していない監視ティックでは DWM 再送信をスキップする
        if (!rectChanged && thumbOpacity == peekLastOpacity) {
            return true;
        }

        DWM_THUMBNAIL_PROPERTIES props{};
        props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
        props.rcDestination = RECT{ 0, 0, visW, visH };
        props.fVisible = TRUE;
        props.opacity = thumbOpacity;
        props.fSourceClientAreaOnly = FALSE;

        // 画面外へはみ出してクリップされた場合のみ、GetWindowRect 基準の等倍オフセットで rcSource を指定する
        if (!EqualRect(&visRc, &extRc)) {
            RECT winRc{};
            if (GetWindowRect(peekTargetHwnd, &winRc)) {
                props.dwFlags |= DWM_TNP_RECTSOURCE;
                props.rcSource = RECT{
                    visRc.left - winRc.left,
                    visRc.top - winRc.top,
                    visRc.right - winRc.left,
                    visRc.bottom - winRc.top
                };
            }
        }
        if (FAILED(DwmUpdateThumbnailProperties(peekThumb, &props))) {
            CloseLivePeek();
            return false;
        }
        peekLastOpacity = thumbOpacity;
        return true;
    }

    void StartLivePeekForWindow(HWND targetHwnd) {
        CloseLivePeek();
        if (hwnd == nullptr || !IsWindow(hwnd) || targetHwnd == nullptr) {
            return;
        }

        RECT winRc{};
        RECT visRc{};
        RECT veilRc{};
        if (!ComputeTargetVisibleRect(targetHwnd, winRc, visRc) ||
            !ComputeSafeVeilRectForWindow(targetHwnd, veilRc)) {
            return;
        }

        const int veilW = veilRc.right - veilRc.left;
        const int veilH = veilRc.bottom - veilRc.top;

        HINSTANCE hInst = GetModuleHandleW(nullptr);
        // 1. モニター全体の半透明ベール（下端 1px 縮めて Windows 11 の「応答不可」発動を完全防止）
        peekVeilHwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED,
            kLivePeekClassName,
            L"",
            WS_POPUP,
            veilRc.left, veilRc.top, veilW, veilH,
            nullptr,
            nullptr,
            hInst,
            nullptr
        );
        if (peekVeilHwnd == nullptr) {
            CloseLivePeek();
            return;
        }
        SetLayeredWindowAttributes(peekVeilHwnd, 0, 0, LWA_ALPHA);

        // 2. 対象ウィンドウの実寸位置オーバーレイ（DWM ライブサムネイル表示専用・完全クリック透過）
        const int visW = visRc.right - visRc.left;
        const int visH = visRc.bottom - visRc.top;
        peekOverlayHwnd = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
            kLivePeekClassName,
            L"",
            WS_POPUP,
            visRc.left, visRc.top, visW, visH,
            nullptr,
            nullptr,
            hInst,
            nullptr
        );
        if (peekOverlayHwnd == nullptr) {
            CloseLivePeek();
            return;
        }

        // 角丸の見た目を Windows 11 ウィンドウと調和させる（最大化時は直角）
        const DWORD cornerPref = IsZoomed(targetHwnd) ? 1u : kDwmwcpRound;
        DwmSetWindowAttribute(peekOverlayHwnd, kDwmwaWindowCornerPreference, &cornerPref, sizeof(cornerPref));

        if (FAILED(DwmRegisterThumbnail(peekOverlayHwnd, targetHwnd, &peekThumb)) || peekThumb == nullptr) {
            peekThumb = nullptr;
            CloseLivePeek();
            return;
        }

        peekTargetHwnd = targetHwnd;
        peekLastVisRc = visRc;
        peekFadeStartTick = GetTickCount64();
        peekFading = true;
        if (!peekCounted) {
            g_livePeekActiveCount.fetch_add(1, std::memory_order_relaxed);
            peekCounted = true;
        }

        HWND menuAnchorHwnd = (parentState != nullptr && parentState->hwnd != nullptr && IsWindow(parentState->hwnd))
            ? parentState->hwnd
            : hwnd;

        // Z オーダーを必ず「サブメニュー → 親メニュー → 実寸 Peek → 背面ベール → 通常ウィンドウ」に維持
        SetWindowPos(peekOverlayHwnd, menuAnchorHwnd, visRc.left, visRc.top, visW, visH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetWindowPos(peekVeilHwnd, peekOverlayHwnd, veilRc.left, veilRc.top, veilW, veilH, SWP_NOACTIVATE | SWP_SHOWWINDOW);

        if (!UpdateLivePeekGeometry(1)) {
            return;
        }
        SetLayeredWindowAttributes(peekVeilHwnd, 0, 0, LWA_ALPHA);
        SetTimer(hwnd, kPeekAnimTimerId, kPeekFadeIntervalMs, nullptr);
    }

    void TickLivePeek() {
        if (peekOverlayHwnd == nullptr || peekThumb == nullptr) {
            CloseLivePeek();
            return;
        }

        BYTE thumbOpacity = 255;
        if (peekFading) {
            const ULONGLONG elapsed = GetTickCount64() - peekFadeStartTick;
            const double t = std::clamp(static_cast<double>(elapsed) / static_cast<double>(kPeekFadeDurationMs), 0.0, 1.0);
            const double inv = 1.0 - t;
            const double eased = 1.0 - inv * inv * inv; // Ease-Out Cubic（ふわっと滑らかに出現）
            const BYTE veilAlpha = static_cast<BYTE>(std::lround(static_cast<double>(kPeekVeilMaxAlpha) * eased));
            thumbOpacity = static_cast<BYTE>(std::clamp(std::lround(255.0 * eased), 1L, 255L));
            if (peekVeilHwnd != nullptr && IsWindow(peekVeilHwnd)) {
                SetLayeredWindowAttributes(peekVeilHwnd, 0, veilAlpha, LWA_ALPHA);
            }
            if (t >= 1.0) {
                peekFading = false;
                if (hwnd != nullptr && IsWindow(hwnd)) {
                    SetTimer(hwnd, kPeekAnimTimerId, kPeekWatchIntervalMs, nullptr);
                }
            }
        }

        UpdateLivePeekGeometry(thumbOpacity);
    }

    void ScheduleLivePeek(HWND targetHwnd) {
        if (targetHwnd == nullptr || !IsWindow(targetHwnd)) {
            CloseLivePeek();
            return;
        }
        if (peekTargetHwnd == targetHwnd && peekOverlayHwnd != nullptr) {
            return;
        }
        if (peekPendingHwnd == targetHwnd) {
            return;
        }
        CloseLivePeek();
        peekPendingHwnd = targetHwnd;
        if (hwnd != nullptr && IsWindow(hwnd)) {
            SetTimer(hwnd, kPeekDelayTimerId, kPeekHoverDelayMs, nullptr);
        }
    }

    void MeasureAndLayoutItems(int minWidthPx) {
        layouts.clear();
        layouts.resize(items.size());

        const auto s = [this](int px) { return ScalePx(px, dpi); };
        const int padX = s(4);
        const int padY = s(4);
        const int itemH = s(34);
        const int sepH = s(9);

        int maxTextWidth = s(minWidthPx);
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
                } else if (!item.subItems.empty()) {
                    rowW += static_cast<float>(s(22));
                }
                maxTextWidth = (std::max)(maxTextWidth, static_cast<int>(std::ceil(rowW)));
            }
        }

        clientW = (std::max)(s(minWidthPx + 26), maxTextWidth + padX * 2);

        int y = padY;
        for (size_t i = 0; i < items.size(); ++i) {
            const int h = items[i].isSeparator ? sepH : itemH;
            layouts[i].rect = RECT{ padX, y, clientW - padX, y + h };
            y += h;
        }
        clientH = y + padY;
    }

    void CloseSubmenu() {
        if (childSubmenu) {
            childSubmenu->CloseLivePeek();
            HWND subHwnd = childSubmenu->hwnd;
            childSubmenu->hwnd = nullptr;
            if (subHwnd != nullptr && IsWindow(subHwnd)) {
                DestroyWindow(subHwnd);
            }
            childSubmenu.reset();
        }
        const bool hadOpen = (openSubmenuIndex != -1);
        openSubmenuIndex = -1;
        submenuFocused = false;
        if (hadOpen && hwnd != nullptr && IsWindow(hwnd)) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }

    void OpenSubmenuForIndex(int idx, bool selectFirst);

    void RebuildAndLayout(bool applyWindowBoundsNow) {
        CloseSubmenu();
        items = buildItems ? buildItems(shiftHeld) : std::vector<FluentMenuItem>{};
        MeasureAndLayoutItems(228);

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

        HDC memDc = CreateCompatibleDC(hdc);
        if (memDc == nullptr) {
            return;
        }
        HBITMAP memBmp = CreateCompatibleBitmap(hdc, clientW, clientH);
        if (memBmp == nullptr) {
            DeleteDC(memDc);
            return;
        }
        HGDIOBJ oldBmp = SelectObject(memDc, memBmp);

        struct DeferredMenuIcon {
            int x = 0;
            int y = 0;
            int size = 16;
            HICON hIcon = nullptr;
        };
        std::vector<DeferredMenuIcon> customIcons;

        {
            Gdiplus::Graphics g(memDc);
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

                const bool isHovered = (static_cast<int>(i) == hoverIndex) || (static_cast<int>(i) == openSubmenuIndex);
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

                if (item.customIcon != nullptr) {
                    const int iconSz = s(16);
                    const int iconX = rc.left + s(8) + (s(24) - iconSz) / 2;
                    const int iconY = rc.top + ((rc.bottom - rc.top) - iconSz) / 2;
                    customIcons.push_back(DeferredMenuIcon{ iconX, iconY, iconSz, item.customIcon });
                } else {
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
                } else if (!item.subItems.empty()) {
                    Gdiplus::Font chevFont(&iconFamily, static_cast<Gdiplus::REAL>(s(10)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
                    Gdiplus::SolidBrush chevBrush(isHovered ? textColor : mutedColor);
                    Gdiplus::RectF chevRect(textX, rowTop, textW, rowH);
                    g.DrawString(L"\uE76C", -1, &chevFont, chevRect, &rightFmt, &chevBrush);
                }
            }
        }

        for (const auto& ci : customIcons) {
            DrawIconEx(memDc, ci.x, ci.y, ci.hIcon, ci.size, ci.size, 0, nullptr, DI_NORMAL);
        }

        BitBlt(hdc, 0, 0, clientW, clientH, memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, oldBmp);
        DeleteObject(memBmp);
        DeleteDC(memDc);
    }
};

LRESULT CALLBACK FluentMenuWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

void FluentMenuState::OpenSubmenuForIndex(int idx, bool selectFirst) {
    if (isSubmenu || idx < 0 || idx >= static_cast<int>(items.size()) ||
        items[idx].isSeparator || !items[idx].enabled || items[idx].subItems.empty()) {
        CloseSubmenu();
        return;
    }

    if (openSubmenuIndex == idx && childSubmenu && childSubmenu->hwnd != nullptr && IsWindow(childSubmenu->hwnd)) {
        if (selectFirst && childSubmenu->hoverIndex < 0) {
            childSubmenu->MoveSelection(1);
        }
        return;
    }

    CloseSubmenu();

    auto sub = std::make_unique<FluentMenuState>();
    sub->dpi = dpi;
    sub->isDark = isDark;
    sub->isSubmenu = true;
    sub->parentState = this;
    sub->items = items[idx].subItems;
    sub->MeasureAndLayoutItems(196);

    RECT parentRc{};
    GetWindowRect(hwnd, &parentRc);
    const RECT& rowRc = layouts[idx].rect;

    HMONITOR hMon = MonitorFromRect(&parentRc, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT bounds = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    if (GetMonitorInfoW(hMon, &mi)) {
        bounds = mi.rcWork;
    }

    const int margin = ScalePx(6, dpi);
    const int overlap = ScalePx(2, dpi);
    // 右側に収まれば右側へ、タスクトレイ右端で収まらなければ左側へ自動展開する
    int subX = parentRc.right - overlap;
    if (subX + sub->clientW > bounds.right - margin) {
        subX = parentRc.left - sub->clientW + overlap;
    }
    if (subX < bounds.left + margin) {
        subX = bounds.left + margin;
    }

    int subY = parentRc.top + rowRc.top - ScalePx(4, dpi);
    if (subY + sub->clientH > bounds.bottom - margin) {
        subY = bounds.bottom - sub->clientH - margin;
    }
    if (subY < bounds.top + margin) {
        subY = bounds.top + margin;
    }

    sub->targetX = subX;
    sub->targetY = subY;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    HWND subHwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kFluentMenuClassName,
        L"",
        WS_POPUP,
        sub->targetX,
        sub->targetY,
        sub->clientW,
        sub->clientH,
        hwnd,
        nullptr,
        hInst,
        sub.get()
    );
    if (subHwnd == nullptr) {
        return;
    }

    openSubmenuIndex = idx;
    childSubmenu = std::move(sub);
    if (items[idx].previewHwnd != nullptr && IsWindow(items[idx].previewHwnd)) {
        childSubmenu->submenuPeekTargetHwnd = items[idx].previewHwnd;
    }
    if (selectFirst) {
        childSubmenu->MoveSelection(1);
    }
    ShowWindow(subHwnd, SW_SHOWNOACTIVATE);
    UpdateWindow(subHwnd);
    InvalidateRect(hwnd, nullptr, FALSE);
}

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

            // メニュー表示中の Shift 押下変化をリアルタイム監視（親メニューのみ）
            if (!st->isSubmenu) {
                SetTimer(hwnd, kShiftPollTimerId, kShiftPollIntervalMs, nullptr);
            }
            return 0;
        }

        case WM_MOUSEACTIVATE:
            if (st != nullptr && st->isSubmenu) {
                // サブメニュー操作で親メニューのアクティブ状態が失われないよう抑止する
                return MA_NOACTIVATE;
            }
            break;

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
                if (!st->isSubmenu) {
                    st->submenuFocused = false;
                    if (idx >= 0 && !st->items[idx].subItems.empty()) {
                        st->OpenSubmenuForIndex(idx, false);
                    } else if (idx >= 0 && st->openSubmenuIndex != -1) {
                        st->CloseSubmenu();
                    }
                } else {
                    if (st->parentState != nullptr) {
                        st->parentState->submenuFocused = true;
                    }
                    if (st->submenuPeekTargetHwnd != nullptr) {
                        st->ScheduleLivePeek(st->submenuPeekTargetHwnd);
                    }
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
                if (st->isSubmenu) {
                    st->CloseLivePeek();
                }
                if (!st->isSubmenu && st->openSubmenuIndex >= 0) {
                    // サブメニューへカーソル移動しても親項目のハイライトを保つ
                    if (st->hoverIndex != st->openSubmenuIndex) {
                        st->hoverIndex = st->openSubmenuIndex;
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                } else if (st->hoverIndex != -1) {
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
                const int idx = st->HitTest(x, y);
                if (!st->isSubmenu && idx >= 0 && !st->items[idx].subItems.empty()) {
                    st->OpenSubmenuForIndex(idx, false);
                    return 0;
                }
                st->pressedIndex = idx;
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
                if (idx >= 0 && idx == st->pressedIndex && st->items[idx].subItems.empty()) {
                    FluentMenuState* root = st->isSubmenu ? st->parentState : st;
                    if (root != nullptr) {
                        root->selectedCommand = st->items[idx].commandId;
                        root->done = true;
                        DestroyWindow(root->hwnd);
                    }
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
                if (idx >= 0 && st->items[idx].subItems.empty()) {
                    FluentMenuState* root = st->isSubmenu ? st->parentState : st;
                    if (root != nullptr) {
                        root->selectedCommand = st->items[idx].commandId;
                        root->done = true;
                        DestroyWindow(root->hwnd);
                    }
                }
            }
            return 0;
        }

        case WM_KEYDOWN: {
            if (st != nullptr && !st->isSubmenu) {
                switch (wParam) {
                    case VK_ESCAPE:
                        if (st->openSubmenuIndex >= 0) {
                            st->CloseSubmenu();
                        } else {
                            st->selectedCommand = 0;
                            st->done = true;
                            DestroyWindow(hwnd);
                        }
                        return 0;

                    case VK_RIGHT:
                        if (st->hoverIndex >= 0 && st->hoverIndex < static_cast<int>(st->items.size()) &&
                            !st->items[st->hoverIndex].subItems.empty()) {
                            st->OpenSubmenuForIndex(st->hoverIndex, true);
                            st->submenuFocused = true;
                        }
                        return 0;

                    case VK_LEFT:
                        if (st->openSubmenuIndex >= 0) {
                            st->CloseSubmenu();
                        }
                        return 0;

                    case VK_DOWN:
                        if (st->submenuFocused && st->childSubmenu) {
                            st->childSubmenu->MoveSelection(1);
                        } else {
                            st->CloseSubmenu();
                            st->MoveSelection(1);
                        }
                        return 0;

                    case VK_UP:
                        if (st->submenuFocused && st->childSubmenu) {
                            st->childSubmenu->MoveSelection(-1);
                        } else {
                            st->CloseSubmenu();
                            st->MoveSelection(-1);
                        }
                        return 0;

                    case VK_RETURN:
                    case VK_SPACE:
                        if (st->submenuFocused && st->childSubmenu) {
                            const int si = st->childSubmenu->hoverIndex;
                            if (si >= 0 && si < static_cast<int>(st->childSubmenu->items.size())) {
                                const auto& subItem = st->childSubmenu->items[si];
                                if (!subItem.isSeparator && subItem.enabled) {
                                    st->selectedCommand = subItem.commandId;
                                    st->done = true;
                                    DestroyWindow(hwnd);
                                }
                            }
                        } else if (st->hoverIndex >= 0 && st->hoverIndex < static_cast<int>(st->items.size())) {
                            const auto& item = st->items[st->hoverIndex];
                            if (!item.isSeparator && item.enabled) {
                                if (!item.subItems.empty()) {
                                    st->OpenSubmenuForIndex(st->hoverIndex, true);
                                    st->submenuFocused = true;
                                } else {
                                    st->selectedCommand = item.commandId;
                                    st->done = true;
                                    DestroyWindow(hwnd);
                                }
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
            if (wParam == kShiftPollTimerId && st != nullptr && !st->isSubmenu && !st->done) {
                const bool nowShift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
                if (nowShift != st->shiftHeld) {
                    st->shiftHeld = nowShift;
                    st->RebuildAndLayout(true);
                }
            } else if (wParam == kPeekDelayTimerId && st != nullptr && st->isSubmenu && !st->done) {
                KillTimer(hwnd, kPeekDelayTimerId);
                HWND pending = st->peekPendingHwnd;
                st->peekPendingHwnd = nullptr;
                if (pending != nullptr) {
                    st->StartLivePeekForWindow(pending);
                }
            } else if (wParam == kPeekAnimTimerId && st != nullptr && st->isSubmenu && !st->done) {
                st->TickLivePeek();
            }
            return 0;
        }

        case WM_ACTIVATE: {
            if (LOWORD(wParam) == WA_INACTIVE && st != nullptr && !st->isSubmenu && !st->done) {
                HWND activated = reinterpret_cast<HWND>(lParam);
                HWND subHwnd = (st->childSubmenu != nullptr) ? st->childSubmenu->hwnd : nullptr;
                if (activated == nullptr || activated != subHwnd) {
                    st->done = true;
                    DestroyWindow(hwnd);
                }
            }
            return 0;
        }

        case WM_DESTROY: {
            if (st != nullptr) {
                st->CloseLivePeek();
                if (!st->isSubmenu) {
                    KillTimer(hwnd, kShiftPollTimerId);
                    st->CloseSubmenu();
                    st->done = true;
                }
            }
            return 0;
        }

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

bool IsFluentLivePeekActive() {
    return g_livePeekActiveCount.load(std::memory_order_relaxed) > 0;
}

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

        WNDCLASSEXW pwc{};
        pwc.cbSize = sizeof(pwc);
        pwc.lpfnWndProc = LivePeekWndProc;
        pwc.hInstance = hInst;
        pwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        pwc.lpszClassName = kLivePeekClassName;
        RegisterClassExW(&pwc);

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
