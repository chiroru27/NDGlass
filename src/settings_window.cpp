#include "settings_window.h"

#include <windows.h>
#include <objidl.h>
#include <commctrl.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <vsstyle.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "config.h"
#include "dimmer.h"
#include "resource_ids.h"

namespace ndglass {

namespace {

constexpr wchar_t kSettingsWindowClass[] = L"NDGlassSettingsWindow_v3";
constexpr wchar_t kSidebarClass[] = L"NDGlassSettingsSidebar_v2";
constexpr wchar_t kPaneFadeOverlayClass[] = L"NDGlassPaneFadeOverlay_v1";
constexpr wchar_t kRangeSliderClass[] = L"NDGlassDualRangeSlider_v3";
constexpr wchar_t kAutoNdSliderClass[] = L"NDGlassAutoNdLiveSlider_v1";
constexpr wchar_t kConfirmWindowClass[] = L"NDGlassMinConfirmWindow_v3";

constexpr UINT WM_APP_START_MIN_CONFIRM = WM_APP + 50;
constexpr UINT WM_APP_CONFIRM_FORCE_CANCEL = WM_APP + 51;
constexpr UINT WM_APP_UPDATE_CHECK_DONE = WM_APP + 52;
constexpr UINT WM_APP_DOWNLOAD_PROGRESS = WM_APP + 53;
constexpr UINT WM_APP_DOWNLOAD_DONE = WM_APP + 54;
constexpr UINT WM_APP_PANE_FINISH_TRANSITION = WM_APP + 55;

constexpr int kTabGeneral = 0;
constexpr int kTabAutoNd = 1;
constexpr int kTabAbout = 2;

// UClock と完全同一のカード角丸・枠線定数
constexpr int kContentCardRadiusPx = 4;
constexpr COLORREF kContentCardBorderColor = RGB(224, 224, 224);

// コントロール ID
constexpr int kIdSliderStep = 2003;
constexpr int kIdChkSmooth = 2004;
constexpr int kIdChkAutoStart = 2005;
constexpr int kIdChkFullscreenBypass = 2006;
constexpr int kIdCmbTrayStyle = 2007;
constexpr int kIdBtnResetDefaults = 2010;
constexpr int kIdBtnClose = 2011;
constexpr int kIdLblCopyright = 2012;

// タブ 1: オート ND
constexpr int kIdChkAutoNdEnabled = 2030;
constexpr int kIdChkAutoNdLearn = 2031;
constexpr int kIdChkAutoNdLearnTime = 2039;
constexpr int kIdChkAutoNdSlowBrighten = 2040;
constexpr int kIdChkAutoNdSched = 2032;
constexpr int kIdCmbAutoNdStart = 2033;
constexpr int kIdCmbAutoNdEnd = 2034;
constexpr int kIdBtnAutoNdLearnNow = 2037;
constexpr int kIdBtnAutoNdResetLearn = 2038;
constexpr UINT_PTR kAutoNdLiveTimerId = 20;
constexpr UINT kAutoNdLiveTimerMs = 500;

constexpr int kIdAboutIconBox = 2018;
constexpr int kIdAboutVersionLabel = 2019;
constexpr int kIdAboutDescLabel = 2020;
constexpr int kIdLinkGitHub = 2021;
constexpr int kIdBtnCheckUpdate = 2022;
constexpr int kIdBtnDownloadUpdate = 2023;
constexpr int kIdBtnOpenReleases = 2024;
constexpr int kIdAboutStatusText = 2025;
constexpr int kIdBtnOpenIni = 2026;

constexpr int kIdConfirmSave = 2101;
constexpr int kIdConfirmRevert = 2102;
constexpr UINT_PTR kConfirmTimerId = 1;
constexpr int kConfirmCountdownSeconds = 5;

double NowMs() {
    static const double kFreqInvMs = []() {
        LARGE_INTEGER freq{};
        if (QueryPerformanceFrequency(&freq) && freq.QuadPart > 0) {
            return 1000.0 / static_cast<double>(freq.QuadPart);
        }
        return 0.0;
    }();
    LARGE_INTEGER now{};
    if (kFreqInvMs > 0.0 && QueryPerformanceCounter(&now)) {
        return static_cast<double>(now.QuadPart) * kFreqInvMs;
    }
    return static_cast<double>(GetTickCount64());
}

int ClampInt(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

int ScaleByDpi(int logicalPx, UINT dpi) {
    return MulDiv(logicalPx, static_cast<int>(dpi), 96);
}

// UClock とまったく同じシステムフォント生成 (SPI_GETNONCLIENTMETRICS)
HFONT CreateUClockStyleFont(UINT dpi, int num, int denom, int weightOverride, bool underline) {
    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0) != FALSE) {
        LOGFONTW lf = ncm.lfMessageFont;
        lf.lfHeight = -MulDiv(num, static_cast<int>(dpi), denom);
        if (weightOverride > 0) {
            lf.lfWeight = weightOverride;
        }
        lf.lfUnderline = underline ? TRUE : FALSE;
        return CreateFontIndirectW(&lf);
    }
    return CreateFontW(
        -MulDiv(num, static_cast<int>(dpi), denom),
        0, 0, 0, (weightOverride > 0) ? weightOverride : FW_NORMAL, FALSE, underline ? TRUE : FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        L"Yu Gothic UI"
    );
}

const wchar_t* ResolveFluentIconFontName() {
    static const wchar_t* cached = []() -> const wchar_t* {
        Gdiplus::FontFamily fluent(L"Segoe Fluent Icons");
        if (fluent.IsAvailable()) {
            return L"Segoe Fluent Icons";
        }
        return L"Segoe MDL2 Assets";
    }();
    return cached;
}

void AddRoundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float radius) {
    const float maxR = (std::min)(w, h) * 0.5f;
    const float r = std::clamp(radius, 0.0f, maxR);
    if (r <= 0.0f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    const float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

// UClock と完全同一の右ペイン角丸カード描画（背景塗り＋1px アンチエイリアス枠線）
void DrawRoundedCard(
    HDC hdc,
    const RECT& rc,
    COLORREF fillColor,
    COLORREF borderColor,
    int radiusPx,
    bool fillInterior
) {
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (hdc == nullptr || w <= 2 || h <= 2) {
        return;
    }

    Gdiplus::Graphics g(hdc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    const float x = static_cast<float>(rc.left) + 0.5f;
    const float y = static_cast<float>(rc.top) + 0.5f;
    const float fw = static_cast<float>(w) - 1.0f;
    const float fh = static_cast<float>(h) - 1.0f;
    const float r = static_cast<float>((std::max)(0, radiusPx));

    Gdiplus::GraphicsPath path;
    AddRoundedRectPath(path, x, y, fw, fh, r);

    if (fillInterior) {
        Gdiplus::SolidBrush fillBrush(Gdiplus::Color(
            255, GetRValue(fillColor), GetGValue(fillColor), GetBValue(fillColor)));
        g.FillPath(&fillBrush, &path);
    }

    Gdiplus::Pen borderPen(
        Gdiplus::Color(255, GetRValue(borderColor), GetGValue(borderColor), GetBValue(borderColor)),
        1.0f);
    g.DrawPath(&borderPen, &path);
}

// 標準トラックバーを WS_VISIBLE 切替・WM_PRINT なしでオフスクリーン描画する（画面描画漏れを防止）
void PaintTrackBarOffscreen(HWND trackbarHwnd, HDC hdc, HBRUSH bgBrush) {
    RECT clientRc{};
    if (!GetClientRect(trackbarHwnd, &clientRc)) {
        return;
    }
    if (bgBrush != nullptr) {
        FillRect(hdc, &clientRc, bgBrush);
    }

    RECT chanRc{};
    RECT thumbRc{};
    SendMessageW(trackbarHwnd, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&chanRc));
    SendMessageW(trackbarHwnd, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumbRc));

    HTHEME hTheme = OpenThemeData(trackbarHwnd, L"TRACKBAR");
    if (hTheme != nullptr) {
        if (chanRc.right > chanRc.left && chanRc.bottom > chanRc.top) {
            DrawThemeBackground(hTheme, hdc, TKP_TRACK, TRS_NORMAL, &chanRc, nullptr);
        }
        if (thumbRc.right > thumbRc.left && thumbRc.bottom > thumbRc.top) {
            DrawThemeBackground(hTheme, hdc, TKP_THUMBBOTTOM, TUBS_NORMAL, &thumbRc, nullptr);
        }
        CloseThemeData(hTheme);
    } else {
        if (chanRc.right > chanRc.left && chanRc.bottom > chanRc.top) {
            HBRUSH trackBr = CreateSolidBrush(RGB(212, 216, 224));
            if (trackBr != nullptr) {
                FillRect(hdc, &chanRc, trackBr);
                DeleteObject(trackBr);
            }
        }
        if (thumbRc.right > thumbRc.left && thumbRc.bottom > thumbRc.top) {
            HBRUSH thumbBr = CreateSolidBrush(RGB(0, 120, 212));
            if (thumbBr != nullptr) {
                FillRect(hdc, &thumbRc, thumbBr);
                DeleteObject(thumbBr);
            }
        }
    }
}

std::wstring FormatBytesSimple(uint64_t bytes) {
    wchar_t buf[64]{};
    if (bytes >= 1024ULL * 1024ULL) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ULL) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%.0f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        std::swprintf(buf, ARRAYSIZE(buf), L"%llu B", static_cast<unsigned long long>(bytes));
    }
    return buf;
}

// ============================================================================
// 下限変更時の 5 秒カウントダウン安全確認ダイアログ
// ・初期フォーカスは「元に戻す」に固定
// ・Tab / 矢印キーによるフォーカス移動を完全禁止
// ・Enter / Space / Esc はすべて「元に戻す（キャンセル）」扱い
// ・「保存する」はマウスによる直接クリックでのみ確定可能
// ============================================================================

struct ConfirmDialogState {
    HWND dialogHwnd = nullptr;
    HWND saveBtn = nullptr;
    HWND revertBtn = nullptr;
    HWND messageLbl = nullptr;
    HWND noteLbl = nullptr;
    HFONT uiFont = nullptr;
    HFONT smallFont = nullptr;
    HBRUSH bgBrush = nullptr;
    COLORREF bgColor = RGB(250, 250, 250);
    UINT dpi = 96;

    int newMinPercent = 20;
    int oldMinPercent = 20;
    int remainingSeconds = kConfirmCountdownSeconds;

    bool saveMouseDownInside = false;
    bool confirmedByMouse = false;
    bool cancelledByEmergency = false;
    bool done = false;
};

void UpdateConfirmTexts(ConfirmDialogState* st) {
    if (st == nullptr) {
        return;
    }

    wchar_t msg[512] = {};
    std::swprintf(
        msg,
        ARRAYSIZE(msg),
        L"下限値が %d%%（最大 %d%% 減光）に変更されました。\n"
        L"現在この明るさでプレビュー中です。画面が見えますか？\n\n"
        L"この設定を保存しますか？\n"
        L"残り %d 秒で元の下限値（%d%%）へ自動的に戻ります。",
        st->newMinPercent,
        100 - st->newMinPercent,
        st->remainingSeconds,
        st->oldMinPercent
    );
    SetWindowTextW(st->messageLbl, msg);

    wchar_t revertText[64] = {};
    std::swprintf(revertText, ARRAYSIZE(revertText), L"元に戻す (%d)", st->remainingSeconds);
    SetWindowTextW(st->revertBtn, revertText);
}

LRESULT CALLBACK SaveButtonSubclassProc(
    HWND hwnd,
    UINT msg,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR uIdSubclass,
    DWORD_PTR dwRefData
) {
    auto* st = reinterpret_cast<ConfirmDialogState*>(dwRefData);

    switch (msg) {
        case WM_SETFOCUS:
            if (st != nullptr && st->revertBtn != nullptr) {
                SetFocus(st->revertBtn);
            }
            return 0;

        case WM_GETDLGCODE:
            return 0;

        case WM_KEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
        case WM_CHAR:
        case BM_CLICK:
            return 0;

        case WM_LBUTTONDOWN:
            if (st != nullptr) {
                st->saveMouseDownInside = true;
            }
            SetCapture(hwnd);
            SendMessageW(hwnd, BM_SETSTATE, TRUE, 0);
            return 0;

        case WM_MOUSEMOVE:
            if (st != nullptr && st->saveMouseDownInside) {
                RECT rc = {};
                GetClientRect(hwnd, &rc);
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                SendMessageW(hwnd, BM_SETSTATE, PtInRect(&rc, pt) ? TRUE : FALSE, 0);
            }
            return 0;

        case WM_LBUTTONUP:
            if (st != nullptr && st->saveMouseDownInside) {
                st->saveMouseDownInside = false;
                if (GetCapture() == hwnd) {
                    ReleaseCapture();
                }
                SendMessageW(hwnd, BM_SETSTATE, FALSE, 0);

                RECT rc = {};
                GetClientRect(hwnd, &rc);
                POINT pt = { static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam)) };
                if (PtInRect(&rc, pt)) {
                    st->confirmedByMouse = true;
                    st->done = true;
                    DestroyWindow(st->dialogHwnd);
                }
            }
            return 0;

        case WM_CAPTURECHANGED:
            if (st != nullptr) {
                st->saveMouseDownInside = false;
            }
            SendMessageW(hwnd, BM_SETSTATE, FALSE, 0);
            return 0;

        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, SaveButtonSubclassProc, uIdSubclass);
            break;

        default:
            break;
    }

    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK RevertButtonSubclassProc(
    HWND hwnd,
    UINT msg,
    WPARAM wParam,
    LPARAM lParam,
    UINT_PTR uIdSubclass,
    DWORD_PTR dwRefData
) {
    auto* st = reinterpret_cast<ConfirmDialogState*>(dwRefData);

    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            switch (wParam) {
                case VK_TAB:
                case VK_LEFT:
                case VK_RIGHT:
                case VK_UP:
                case VK_DOWN:
                    return 0;

                case VK_RETURN:
                case VK_SPACE:
                case VK_ESCAPE:
                    if (st != nullptr && !st->done) {
                        st->confirmedByMouse = false;
                        st->done = true;
                        DestroyWindow(st->dialogHwnd);
                    }
                    return 0;

                default:
                    break;
            }
            break;

        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, RevertButtonSubclassProc, uIdSubclass);
            break;

        default:
            break;
    }

    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK ConfirmDialogProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<ConfirmDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_NCCREATE: {
            const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }

        case WM_CREATE: {
            if (st == nullptr) {
                return -1;
            }
            st->dialogHwnd = hwnd;

            st->uiFont = CreateUClockStyleFont(st->dpi, 21, 144, 0, false);
            st->smallFont = CreateUClockStyleFont(st->dpi, 9, 72, 0, false);
            st->bgBrush = CreateSolidBrush(st->bgColor);

            const auto s = [st](int px) { return ScaleByDpi(px, st->dpi); };

            st->messageLbl = CreateWindowExW(
                0, L"STATIC", L"",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                s(20), s(18), s(386), s(112),
                hwnd, nullptr, GetModuleHandleW(nullptr), nullptr
            );
            SendMessageW(st->messageLbl, WM_SETFONT, reinterpret_cast<WPARAM>(st->uiFont), TRUE);

            st->noteLbl = CreateWindowExW(
                0, L"STATIC",
                L"※誤操作防止のため、キーボード操作では保存できません。\n"
                L"　保存するには「保存する」をマウスでクリックしてください。",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                s(20), s(134), s(386), s(38),
                hwnd, nullptr, GetModuleHandleW(nullptr), nullptr
            );
            SendMessageW(st->noteLbl, WM_SETFONT, reinterpret_cast<WPARAM>(st->smallFont), TRUE);

            st->saveBtn = CreateWindowExW(
                0, L"BUTTON", L"保存する",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                s(188), s(186), s(102), s(32),
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdConfirmSave)),
                GetModuleHandleW(nullptr), nullptr
            );
            SendMessageW(st->saveBtn, WM_SETFONT, reinterpret_cast<WPARAM>(st->uiFont), TRUE);

            st->revertBtn = CreateWindowExW(
                0, L"BUTTON", L"元に戻す (5)",
                WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
                s(298), s(186), s(108), s(32),
                hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdConfirmRevert)),
                GetModuleHandleW(nullptr), nullptr
            );
            SendMessageW(st->revertBtn, WM_SETFONT, reinterpret_cast<WPARAM>(st->uiFont), TRUE);

            SetWindowSubclass(st->saveBtn, SaveButtonSubclassProc, 1, reinterpret_cast<DWORD_PTR>(st));
            SetWindowSubclass(st->revertBtn, RevertButtonSubclassProc, 2, reinterpret_cast<DWORD_PTR>(st));

            UpdateConfirmTexts(st);
            SetTimer(hwnd, kConfirmTimerId, 1000, nullptr);
            return 0;
        }

        case WM_ACTIVATE:
            if (LOWORD(wParam) != WA_INACTIVE && st != nullptr && st->revertBtn != nullptr) {
                SetFocus(st->revertBtn);
            }
            return 0;

        case WM_CTLCOLORSTATIC: {
            if (st != nullptr) {
                HDC hdc = reinterpret_cast<HDC>(wParam);
                HWND ctrl = reinterpret_cast<HWND>(lParam);
                SetBkMode(hdc, OPAQUE);
                SetBkColor(hdc, st->bgColor);
                SetTextColor(hdc, (ctrl == st->noteLbl) ? RGB(96, 96, 96) : RGB(24, 24, 24));
                return reinterpret_cast<INT_PTR>(st->bgBrush);
            }
            break;
        }

        case WM_ERASEBKGND: {
            if (st != nullptr && st->bgBrush != nullptr) {
                RECT rc = {};
                GetClientRect(hwnd, &rc);
                FillRect(reinterpret_cast<HDC>(wParam), &rc, st->bgBrush);
                return 1;
            }
            break;
        }

        case WM_COMMAND: {
            if (st == nullptr || st->done) {
                return 0;
            }
            if (LOWORD(wParam) == kIdConfirmRevert) {
                st->confirmedByMouse = false;
                st->done = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }

        case WM_TIMER: {
            if (wParam == kConfirmTimerId && st != nullptr && !st->done) {
                st->remainingSeconds -= 1;
                if (st->remainingSeconds <= 0) {
                    st->confirmedByMouse = false;
                    st->done = true;
                    DestroyWindow(hwnd);
                } else {
                    UpdateConfirmTexts(st);
                }
            }
            return 0;
        }

        case WM_APP_CONFIRM_FORCE_CANCEL: {
            if (st != nullptr && !st->done) {
                st->confirmedByMouse = false;
                st->cancelledByEmergency = (wParam != 0);
                st->done = true;
                DestroyWindow(hwnd);
            }
            return 0;
        }

        case WM_CLOSE: {
            if (st != nullptr && !st->done) {
                st->confirmedByMouse = false;
                st->done = true;
            }
            DestroyWindow(hwnd);
            return 0;
        }

        case WM_DESTROY: {
            KillTimer(hwnd, kConfirmTimerId);
            if (st != nullptr) {
                st->done = true;
                if (st->uiFont != nullptr) { DeleteObject(st->uiFont); st->uiFont = nullptr; }
                if (st->smallFont != nullptr) { DeleteObject(st->smallFont); st->smallFont = nullptr; }
                if (st->bgBrush != nullptr) { DeleteObject(st->bgBrush); st->bgBrush = nullptr; }
            }
            return 0;
        }

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool ShowMinGainConfirmDialog(
    HINSTANCE hInstance,
    HWND parentHwnd,
    int newMinPercent,
    int oldMinPercent,
    UINT dpi,
    HWND* outActiveDialogHwnd,
    bool* outCancelledByEmergency
) {
    static bool classRegistered = false;
    if (!classRegistered) {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ConfirmDialogProc;
        wc.hInstance = hInstance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
        wc.hIconSm = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
        wc.lpszClassName = kConfirmWindowClass;
        RegisterClassExW(&wc);
        classRegistered = true;
    }

    ConfirmDialogState state;
    state.dpi = dpi;
    state.newMinPercent = newMinPercent;
    state.oldMinPercent = oldMinPercent;

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_TOPMOST | WS_EX_DLGMODALFRAME;

    RECT rc = { 0, 0, ScaleByDpi(426, dpi), ScaleByDpi(234, dpi) };
    AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, dpi);
    const int winW = rc.right - rc.left;
    const int winH = rc.bottom - rc.top;

    int x = CW_USEDEFAULT;
    int y = CW_USEDEFAULT;
    RECT parentRc = {};
    if (parentHwnd != nullptr && GetWindowRect(parentHwnd, &parentRc)) {
        x = parentRc.left + ((parentRc.right - parentRc.left) - winW) / 2;
        y = parentRc.top + ((parentRc.bottom - parentRc.top) - winH) / 2;
    }

    if (parentHwnd != nullptr) {
        EnableWindow(parentHwnd, FALSE);
    }

    HWND dlg = CreateWindowExW(
        exStyle,
        kConfirmWindowClass,
        L"下限値の変更確認 - NDGlass",
        style,
        x,
        y,
        winW,
        winH,
        parentHwnd,
        nullptr,
        hInstance,
        &state
    );

    if (outActiveDialogHwnd != nullptr) {
        *outActiveDialogHwnd = dlg;
    }

    if (dlg != nullptr) {
        ShowWindow(dlg, SW_SHOW);
        UpdateWindow(dlg);
        SetForegroundWindow(dlg);
        SetFocus(state.revertBtn);

        MSG msg = {};
        while (!state.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN || msg.message == WM_SYSKEYDOWN) {
                if (msg.hwnd == dlg || IsChild(dlg, msg.hwnd)) {
                    switch (msg.wParam) {
                        case VK_TAB:
                        case VK_LEFT:
                        case VK_RIGHT:
                        case VK_UP:
                        case VK_DOWN:
                            continue;

                        case VK_RETURN:
                        case VK_SPACE:
                        case VK_ESCAPE:
                            state.confirmedByMouse = false;
                            state.done = true;
                            DestroyWindow(dlg);
                            continue;

                        default:
                            break;
                    }
                }
            }

            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (msg.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(msg.wParam));
        }
    }

    if (outActiveDialogHwnd != nullptr) {
        *outActiveDialogHwnd = nullptr;
    }
    if (outCancelledByEmergency != nullptr) {
        *outCancelledByEmergency = state.cancelledByEmergency;
    }

    if (parentHwnd != nullptr && IsWindow(parentHwnd)) {
        EnableWindow(parentHwnd, TRUE);
        SetForegroundWindow(parentHwnd);
    }

    return state.confirmedByMouse;
}

} // namespace

// ============================================================================
// SettingsWindow 本体（UClock と完全同一の UI・アニメーション・3 段 About 構造）
// ============================================================================

SettingsWindow::~SettingsWindow() {
    CloseIfOpen();
    StopWorkerThreads();
}

int SettingsWindow::Scale(int logicalPx) const {
    return ScaleByDpi(logicalPx, dpi_);
}

void SettingsWindow::StopWorkerThreads() {
    updateCancel_.Cancel();
    std::thread t1;
    std::thread t2;
    {
        std::lock_guard<std::mutex> lock(workerMutex_);
        if (checkThread_.joinable()) {
            t1 = std::move(checkThread_);
        }
        if (downloadThread_.joinable()) {
            t2 = std::move(downloadThread_);
        }
    }
    if (t1.joinable()) {
        t1.join();
    }
    if (t2.joinable()) {
        t2.join();
    }
}

void SettingsWindow::OpenOrActivate(
    HINSTANCE hInstance,
    int minGainPercent,
    int maxGainPercent,
    int stepPercent,
    bool smoothTransition,
    bool fullscreenBypass,
    bool autoStartEnabled,
    TrayIconStyle trayIconStyle,
    const AutoNdSettings& autoNdSettings,
    SettingsCallbacks callbacks
) {
    // 5 秒間の下限変更確認ダイアログ表示中は状態を上書きせず確認画面を前面へ戻す
    if (confirmInProgress_) {
        if (activeConfirmHwnd_ != nullptr && IsWindow(activeConfirmHwnd_)) {
            ShowWindow(activeConfirmHwnd_, SW_SHOWNORMAL);
            SetForegroundWindow(activeConfirmHwnd_);
        }
        return;
    }

    hInstance_ = hInstance;
    confirmedMin_ = minGainPercent;
    displayMin_ = minGainPercent;
    currentMax_ = maxGainPercent;
    currentStep_ = stepPercent;
    currentSmooth_ = smoothTransition;
    currentFullscreenBypass_ = fullscreenBypass;
    currentAutoStart_ = autoStartEnabled;
    currentTrayStyle_ = trayIconStyle;
    currentAutoNd_ = autoNdSettings;
    callbacks_ = std::move(callbacks);

    if (hwnd_ != nullptr && IsWindow(hwnd_)) {
        SyncValues(minGainPercent, maxGainPercent, stepPercent, smoothTransition, fullscreenBypass, autoStartEnabled, trayIconStyle, autoNdSettings);
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        SetForegroundWindow(hwnd_);
        return;
    }

    static bool controlsInitialized = false;
    if (!controlsInitialized) {
        INITCOMMONCONTROLSEX icc = {};
        icc.dwSize = sizeof(icc);
        icc.dwICC = ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
        InitCommonControlsEx(&icc);

        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WndProc;
        wc.hInstance = hInstance_;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        wc.hIcon = LoadIconW(hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON));
        wc.hIconSm = LoadIconW(hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON));
        wc.lpszClassName = kSettingsWindowClass;
        RegisterClassExW(&wc);

        WNDCLASSEXW swc = {};
        swc.cbSize = sizeof(swc);
        swc.style = CS_HREDRAW | CS_VREDRAW;
        swc.lpfnWndProc = SidebarProc;
        swc.hInstance = hInstance_;
        swc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        swc.lpszClassName = kSidebarClass;
        RegisterClassExW(&swc);

        WNDCLASSEXW fwc = {};
        fwc.cbSize = sizeof(fwc);
        fwc.style = CS_HREDRAW | CS_VREDRAW;
        fwc.lpfnWndProc = PaneFadeOverlayProc;
        fwc.hInstance = hInstance_;
        fwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        fwc.lpszClassName = kPaneFadeOverlayClass;
        RegisterClassExW(&fwc);

        WNDCLASSEXW rwc = {};
        rwc.cbSize = sizeof(rwc);
        rwc.style = CS_HREDRAW | CS_VREDRAW;
        rwc.lpfnWndProc = RangeSliderProc;
        rwc.hInstance = hInstance_;
        rwc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        rwc.lpszClassName = kRangeSliderClass;
        RegisterClassExW(&rwc);

        WNDCLASSEXW awc = {};
        awc.cbSize = sizeof(awc);
        awc.style = CS_HREDRAW | CS_VREDRAW;
        awc.lpfnWndProc = AutoNdSliderProc;
        awc.hInstance = hInstance_;
        awc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        awc.lpszClassName = kAutoNdSliderClass;
        RegisterClassExW(&awc);

        controlsInitialized = true;
    }

    updateCancel_.Reset();
    dpi_ = GetDpiForSystem();
    if (dpi_ == 0) {
        dpi_ = 96;
    }

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const DWORD exStyle = WS_EX_DLGMODALFRAME | WS_EX_COMPOSITED;

    RECT rc = { 0, 0, Scale(662), Scale(492) };
    AdjustWindowRectExForDpi(&rc, style, FALSE, exStyle, dpi_);
    const int winW = rc.right - rc.left;
    const int winH = rc.bottom - rc.top;

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT workArea{};
    if (GetMonitorInfoW(hMon, &mi)) {
        workArea = mi.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    }
    const int x = workArea.left + ((workArea.right - workArea.left) - winW) / 2;
    const int y = workArea.top + ((workArea.bottom - workArea.top) - winH) / 2;

    hwnd_ = CreateWindowExW(
        exStyle,
        kSettingsWindowClass,
        L"NDGlass - 設定",
        style,
        x,
        y,
        winW,
        winH,
        nullptr,
        nullptr,
        hInstance_,
        this
    );

    if (hwnd_ != nullptr) {
        ShowWindow(hwnd_, SW_SHOWNORMAL);
        UpdateWindow(hwnd_);
        SetForegroundWindow(hwnd_);
    }
}

void SettingsWindow::SyncValues(
    int minGainPercent,
    int maxGainPercent,
    int stepPercent,
    bool smoothTransition,
    bool fullscreenBypass,
    bool autoStartEnabled,
    TrayIconStyle trayIconStyle,
    const AutoNdSettings& autoNdSettings
) {
    confirmedMin_ = minGainPercent;
    if (dragTarget_ == DragTarget::None) {
        displayMin_ = minGainPercent;
        currentMax_ = maxGainPercent;
    }
    currentStep_ = stepPercent;
    currentSmooth_ = smoothTransition;
    currentFullscreenBypass_ = fullscreenBypass;
    currentAutoStart_ = autoStartEnabled;
    currentTrayStyle_ = trayIconStyle;

    const int draggingTargetApl = currentAutoNd_.targetApl;
    const auto draggingTimeOffsets = currentAutoNd_.timeOffsets;
    currentAutoNd_ = autoNdSettings;
    if (autoNdDragging_) {
        // ドラッグ中はユーザー操作中のつまみ位置とオフセットを維持する
        currentAutoNd_.targetApl = draggingTargetApl;
        currentAutoNd_.timeOffsets = draggingTimeOffsets;
    }

    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }

    suppressControlEvents_ = true;
    SendMessageW(sliderStep_, TBM_SETPOS, TRUE, currentStep_);
    SendMessageW(chkSmooth_, BM_SETCHECK, currentSmooth_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkFullscreenBypass_, BM_SETCHECK, currentFullscreenBypass_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkAutoStart_, BM_SETCHECK, currentAutoStart_ ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(cmbTrayStyle_, CB_SETCURSEL, static_cast<WPARAM>(ClampInt(static_cast<int>(currentTrayStyle_), 0, 3)), 0);
    UpdateLabels();
    UpdateAutoNdUi();
    suppressControlEvents_ = false;
    if (rangeSlider_ != nullptr) {
        InvalidateRect(rangeSlider_, nullptr, FALSE);
    }
}

void SettingsWindow::CancelPendingConfirm(bool causedByEmergencyReset) {
    if (activeConfirmHwnd_ != nullptr && IsWindow(activeConfirmHwnd_)) {
        PostMessageW(
            activeConfirmHwnd_,
            WM_APP_CONFIRM_FORCE_CANCEL,
            causedByEmergencyReset ? 1 : 0,
            0
        );
    }
}

void SettingsWindow::CloseIfOpen() {
    CancelPendingConfirm(false);
    updateCancel_.Cancel();
    if (hwnd_ != nullptr && IsWindow(hwnd_)) {
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
}

// ============================================================================
// 左サイドバー & 右ペインフェードアニメーション（最新 UClock からそのまま移植）
// ============================================================================

int SettingsWindow::GetSidebarItemTopY(int tabIndex) const {
    const int itemH = Scale(36);
    if (tabIndex == kTabAbout) {
        const int navH = contentPaneRect_.bottom - contentPaneRect_.top;
        return navH - itemH - Scale(2);
    }
    if (tabIndex == kTabAutoNd) {
        return Scale(2) + itemH + Scale(4);
    }
    return Scale(2);
}

int SettingsWindow::HitTestSidebar(HWND /*sidebarHwnd*/, int y) const {
    const int itemH = Scale(36);
    for (int t = 0; t <= kTabAbout; ++t) {
        const int top = GetSidebarItemTopY(t);
        if (y >= top && y < top + itemH) {
            return t;
        }
    }
    return -1;
}

void SettingsWindow::StartSidebarBarAnimation(int newTab, bool animate) {
    const int itemH = Scale(36);
    const int barInset = Scale(10);
    const int itemTop = GetSidebarItemTopY(newTab);
    const double newTop = static_cast<double>(itemTop + barInset);
    const double newBottom = static_cast<double>(itemTop + itemH - barInset);

    if (!navIndicatorInit_ || !animate || newTab == activeTab_) {
        activeTab_ = newTab;
        navCurTop_ = navStartTop_ = navTargetTop_ = newTop;
        navCurBottom_ = navStartBottom_ = navTargetBottom_ = newBottom;
        navIndicatorInit_ = true;
        navAnimating_ = false;
        if (sidebarHwnd_ != nullptr) {
            InvalidateRect(sidebarHwnd_, nullptr, FALSE);
        }
        return;
    }

    const int prevTab = activeTab_;
    activeTab_ = newTab;
    navStartTop_ = navCurTop_;
    navStartBottom_ = navCurBottom_;
    navTargetTop_ = newTop;
    navTargetBottom_ = newBottom;
    navAnimStartMs_ = NowMs();
    const bool isLongJump = (prevTab == kTabAbout || newTab == kTabAbout);
    navAnimDurationMs_ = isLongJump ? 450.0 : 380.0;
    navAnimating_ = true;

    if (sidebarHwnd_ != nullptr) {
        InvalidateRect(sidebarHwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::StepSidebarAnimation(double nowMs) {
    if (!navAnimating_) {
        return;
    }

    const double durationMs = (std::max)(1.0, navAnimDurationMs_);
    const double elapsed = nowMs - navAnimStartMs_;
    const double t = std::clamp(elapsed / durationMs, 0.0, 1.0);

    if (t >= 1.0) {
        navCurTop_ = navTargetTop_;
        navCurBottom_ = navTargetBottom_;
        navAnimating_ = false;
    } else {
        constexpr double kHoldMs = 55.0;
        if (elapsed <= kHoldMs) {
            navCurTop_ = navStartTop_;
            navCurBottom_ = navStartBottom_;
        } else {
            const double moveDuration = (std::max)(1.0, durationMs - kHoldMs);
            const double moveT = std::clamp((elapsed - kHoldMs) / moveDuration, 0.0, 1.0);

            auto evalCubicBezier = [](double targetX, double x1, double x2) {
                double lo = 0.0;
                double hi = 1.0;
                double u = targetX;
                for (int iter = 0; iter < 14; ++iter) {
                    u = 0.5 * (lo + hi);
                    const double inv = 1.0 - u;
                    const double bx = 3.0 * inv * inv * u * x1 + 3.0 * inv * u * u * x2 + u * u * u;
                    if (bx < targetX) {
                        lo = u;
                    } else {
                        hi = u;
                    }
                }
                u = 0.5 * (lo + hi);
                const double inv = 1.0 - u;
                return 3.0 * inv * u * u + u * u * u;
            };

            constexpr double kPi = 3.14159265358979323846;
            const double progress = evalCubicBezier(moveT, 0.72, 0.15);
            const double startCenter = (navStartTop_ + navStartBottom_) * 0.5;
            const double targetCenter = (navTargetTop_ + navTargetBottom_) * 0.5;
            const double curCenter = startCenter + (targetCenter - startCenter) * progress;
            const double restH = (std::max)(4.0, navTargetBottom_ - navTargetTop_);
            // 最新 UClock と同一の移動距離連動伸び率（隣接約 1.45 倍〜長距離最大約 1.95 倍）
            const double travel = std::abs(targetCenter - startCenter);
            const double stretch = std::clamp(0.35 + (travel / restH) * 0.04, 0.45, 0.95);
            const double curH = restH * (1.0 + stretch * std::sin(kPi * progress));
            const double halfH = curH * 0.5;
            navCurTop_ = curCenter - halfH;
            navCurBottom_ = curCenter + halfH;
        }
    }

    if (sidebarHwnd_ != nullptr) {
        InvalidateRect(sidebarHwnd_, nullptr, FALSE);
    }
}

bool SettingsWindow::CaptureRightPaneSnapshot() {
    if (hwnd_ == nullptr || pageBgBrush_ == nullptr) {
        return false;
    }

    // 角丸枠線の内側に収まる範囲だけを撮影し、外側の固定カード枠へ影響させない（UClock と同一）
    const int inset = Scale(kContentCardRadiusPx + 1);
    const int paneX = contentPaneRect_.left + inset;
    const int paneY = contentPaneRect_.top + inset;
    const int paneW = (contentPaneRect_.right - contentPaneRect_.left) - inset * 2;
    const int paneH = (contentPaneRect_.bottom - contentPaneRect_.top) - inset * 2;
    if (paneW <= 0 || paneH <= 0) {
        return false;
    }

    HDC wndDc = GetDC(hwnd_);
    if (wndDc == nullptr) {
        return false;
    }

    if (paneSnapBmp_ == nullptr || paneSnapW_ != paneW || paneSnapH_ != paneH) {
        if (paneSnapBmp_ != nullptr) {
            DeleteObject(paneSnapBmp_);
            paneSnapBmp_ = nullptr;
        }
        paneSnapBmp_ = CreateCompatibleBitmap(wndDc, paneW, paneH);
        paneSnapW_ = paneW;
        paneSnapH_ = paneH;
    }

    bool captured = false;
    if (paneSnapBmp_ != nullptr) {
        HDC snapDc = CreateCompatibleDC(wndDc);
        if (snapDc != nullptr) {
            HGDIOBJ oldSnapBmp = SelectObject(snapDc, paneSnapBmp_);
            RECT fullRc{ 0, 0, paneW, paneH };
            FillRect(snapDc, &fullRc, pageBgBrush_);

            const auto& tabCtrls = (activeTab_ == kTabGeneral)
                ? generalControls_
                : ((activeTab_ == kTabAutoNd) ? autoNdControls_ : aboutControls_);
            for (HWND ctrl : tabCtrls) {
                if (ctrl == nullptr || !IsWindow(ctrl)) {
                    continue;
                }
                RECT cr{};
                if (!GetWindowRect(ctrl, &cr)) {
                    continue;
                }
                const int cw = cr.right - cr.left;
                const int ch = cr.bottom - cr.top;
                if (cw <= 0 || ch <= 0) {
                    continue;
                }

                MapWindowPoints(HWND_DESKTOP, hwnd_, reinterpret_cast<LPPOINT>(&cr), 2);
                const int localX = cr.left - paneX;
                const int localY = cr.top - paneY;

                if (ctrl == picAboutIcon_) {
                    // 64x64 オーナードローアイコンを直接オフスクリーンへ描画
                    DRAWITEMSTRUCT dis{};
                    dis.CtlType = ODT_STATIC;
                    dis.CtlID = static_cast<UINT>(kIdAboutIconBox);
                    dis.itemAction = ODA_DRAWENTIRE;
                    dis.hwndItem = ctrl;
                    dis.hDC = snapDc;
                    dis.rcItem = RECT{ localX, localY, localX + cw, localY + ch };
                    SendMessageW(hwnd_, WM_DRAWITEM, static_cast<WPARAM>(kIdAboutIconBox), reinterpret_cast<LPARAM>(&dis));
                } else if (ctrl == rangeSlider_) {
                    // カスタム両端レンジスライダーを直接オフスクリーンへ描画
                    const int saved = SaveDC(snapDc);
                    SetViewportOrgEx(snapDc, localX, localY, nullptr);
                    PaintRangeSlider(ctrl, snapDc);
                    RestoreDC(snapDc, saved);
                } else if (ctrl == autoNdSlider_) {
                    // 統合ライブ画面光量＋目標上限スライダーを直接オフスクリーンへ描画
                    const int saved = SaveDC(snapDc);
                    SetViewportOrgEx(snapDc, localX, localY, nullptr);
                    PaintAutoNdSlider(ctrl, snapDc);
                    RestoreDC(snapDc, saved);
                } else if (ctrl == sliderStep_) {
                    // 標準トラックバーは WS_VISIBLE 切替＋WM_PRINT で画面漏れするためオフスクリーン直接描画
                    const int saved = SaveDC(snapDc);
                    SetViewportOrgEx(snapDc, localX, localY, nullptr);
                    PaintTrackBarOffscreen(ctrl, snapDc, pageBgBrush_);
                    RestoreDC(snapDc, saved);
                } else {
                    const LONG_PTR origStyle = GetWindowLongPtrW(ctrl, GWL_STYLE);
                    const bool tempVisible = ((origStyle & WS_VISIBLE) == 0);
                    if (tempVisible) {
                        SetWindowLongPtrW(ctrl, GWL_STYLE, origStyle | WS_VISIBLE);
                    }
                    const int saved = SaveDC(snapDc);
                    SetViewportOrgEx(snapDc, localX, localY, nullptr);
                    SendMessageW(
                        ctrl,
                        WM_PRINT,
                        reinterpret_cast<WPARAM>(snapDc),
                        PRF_CLIENT | PRF_NONCLIENT | PRF_CHILDREN | PRF_ERASEBKGND
                    );
                    RestoreDC(snapDc, saved);
                    if (tempVisible) {
                        SetWindowLongPtrW(ctrl, GWL_STYLE, origStyle);
                    }
                }
            }

            SelectObject(snapDc, oldSnapBmp);
            DeleteDC(snapDc);
            captured = true;
        }
    }

    ReleaseDC(hwnd_, wndDc);
    return captured;
}

void SettingsWindow::FinishRightPaneTransition() {
    paneFading_ = false;
    paneFadeAlpha_ = 255;
    paneSlideOffsetY_ = 0;

    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }

    SendMessageW(hwnd_, WM_SETREDRAW, FALSE, 0);
    SetActiveTabControlsVisible(true);
    if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_)) {
        ShowWindow(paneFadeHwnd_, SW_HIDE);
    }
    SendMessageW(hwnd_, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(
        hwnd_,
        &contentPaneRect_,
        nullptr,
        RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW
    );
}

void SettingsWindow::StepRightPaneAnimation(double nowMs) {
    if (!paneFading_) {
        return;
    }

    // UClock と完全同一のタイミング＆イージング (45ms クリア → 300ms フェードイン＆32px スライドアップ)
    constexpr double kClearMs = 45.0;
    constexpr double kEnterMs = 300.0;
    const double elapsed = nowMs - paneFadeStartMs_;
    if (elapsed <= kClearMs) {
        paneFadeAlpha_ = 0;
        paneSlideOffsetY_ = Scale(32);
        if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_)) {
            InvalidateRect(paneFadeHwnd_, nullptr, FALSE);
        }
    } else if (elapsed < kClearMs + kEnterMs) {
        const double t = std::clamp((elapsed - kClearMs) / kEnterMs, 0.0, 1.0);
        const double alphaT = (std::min)(1.0, t * 1.4);
        const double invA = 1.0 - alphaT;
        const double alphaEased = 1.0 - invA * invA * invA;

        const double invS = 1.0 - t;
        const double invS2 = invS * invS;
        const double slideEased = 1.0 - invS2 * invS2;

        paneFadeAlpha_ = static_cast<BYTE>(std::clamp(std::round(255.0 * alphaEased), 0.0, 255.0));
        paneSlideOffsetY_ = static_cast<int>(std::round(static_cast<double>(Scale(32)) * (1.0 - slideEased)));
        if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_)) {
            InvalidateRect(paneFadeHwnd_, nullptr, FALSE);
        }
    } else {
        FinishRightPaneTransition();
    }
}

void SettingsWindow::StepAllAnimations() {
    const double nowMs = NowMs();
    StepSidebarAnimation(nowMs);
    StepRightPaneAnimation(nowMs);
    if (hwnd_ != nullptr && IsWindow(hwnd_)) {
        UpdateWindow(hwnd_);
    }
}

LRESULT CALLBACK SettingsWindow::PaneFadeOverlayProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandlePaneFadeMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandlePaneFadeMessage(HWND fadeHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
            if (hwnd_ != nullptr) {
                SendMessageW(hwnd_, WM_APP_PANE_FINISH_TRANSITION, 0, 0);
            }
            return 0;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(fadeHwnd, &ps);
            RECT rc{};
            GetClientRect(fadeHwnd, &rc);
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            if (hdc != nullptr && pageBgBrush_ != nullptr && w > 0 && h > 0) {
                HDC memDc = CreateCompatibleDC(hdc);
                if (paneBackBmp_ == nullptr || paneBackW_ != w || paneBackH_ != h) {
                    if (paneBackBmp_ != nullptr) {
                        DeleteObject(paneBackBmp_);
                        paneBackBmp_ = nullptr;
                    }
                    paneBackBmp_ = CreateCompatibleBitmap(hdc, w, h);
                    paneBackW_ = w;
                    paneBackH_ = h;
                }
                if (memDc != nullptr && paneBackBmp_ != nullptr) {
                    HGDIOBJ oldBmp = SelectObject(memDc, paneBackBmp_);
                    FillRect(memDc, &rc, pageBgBrush_);

                    if (paneSnapBmp_ != nullptr && paneFadeAlpha_ > 0 &&
                        paneSnapW_ == w && paneSnapH_ == h) {
                        const int dy = ClampInt(paneSlideOffsetY_, 0, h);
                        const int drawH = h - dy;
                        if (drawH > 0) {
                            HDC srcDc = CreateCompatibleDC(hdc);
                            if (srcDc != nullptr) {
                                HGDIOBJ oldSrc = SelectObject(srcDc, paneSnapBmp_);
                                BLENDFUNCTION bf{};
                                bf.BlendOp = AC_SRC_OVER;
                                bf.SourceConstantAlpha = paneFadeAlpha_;
                                AlphaBlend(memDc, 0, dy, w, drawH, srcDc, 0, 0, w, drawH, bf);
                                SelectObject(srcDc, oldSrc);
                                DeleteDC(srcDc);
                            }
                        }
                    }

                    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
                    SelectObject(memDc, oldBmp);
                }
                if (memDc != nullptr) {
                    DeleteDC(memDc);
                }
            }
            EndPaint(fadeHwnd, &ps);
            return 0;
        }

        default:
            break;
    }
    return DefWindowProcW(fadeHwnd, msg, wParam, lParam);
}

void SettingsWindow::PaintSidebar(HWND sidebarHwnd, HDC hdc) {
    RECT rc{};
    GetClientRect(sidebarHwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    HDC memDc = CreateCompatibleDC(hdc);
    if (navBackBmp_ == nullptr || navBackW_ != w || navBackH_ != h) {
        if (navBackBmp_ != nullptr) {
            DeleteObject(navBackBmp_);
            navBackBmp_ = nullptr;
        }
        navBackBmp_ = CreateCompatibleBitmap(hdc, w, h);
        navBackW_ = w;
        navBackH_ = h;
    }

    if (memDc != nullptr && navBackBmp_ != nullptr) {
        HGDIOBJ oldBmp = SelectObject(memDc, navBackBmp_);
        FillRect(memDc, &rc, GetSysColorBrush(COLOR_BTNFACE));

        const int itemH = Scale(36);
        const int sepH = Scale(11);
        constexpr COLORREF kAccentBlue = RGB(0, 120, 212);        // #0078D4 (Windows 11 / UClock 標準)
        constexpr COLORREF kNDGlassCyan = RGB(74, 202, 244);      // #4ACAF4 (NDGlass アイコンシアン)
        constexpr COLORREF kNDGlassPurple = RGB(126, 72, 232);    // #7E48E8 (NDGlass 光学パープル)
        constexpr COLORREF kNDGlassInfoBlue = RGB(91, 136, 236);  // #5B88EC (バー中間色の青紫・i マーク用)
        SetBkMode(memDc, TRANSPARENT);

        {
            const int lineY = GetSidebarItemTopY(kTabAbout) - sepH / 2;
            RECT sepRc{ Scale(10), lineY, w - Scale(10), lineY + 1 };
            HBRUSH sepBr = CreateSolidBrush(RGB(218, 218, 218));
            if (sepBr != nullptr) {
                FillRect(memDc, &sepRc, sepBr);
                DeleteObject(sepBr);
            }
        }

        struct NavSpec {
            int tabIdx;
            const wchar_t* glyph;
            const wchar_t* label;
        };
        const NavSpec specs[3] = {
            { kTabGeneral, L"\uE713", L"全般" },
            { kTabAutoNd, L"\uE706", L"オート ND" },
            { kTabAbout, L"\uE946", L"NDGlass について" },
        };

        for (const auto& item : specs) {
            const bool selected = (item.tabIdx == activeTab_);
            const bool hovered = (!selected && item.tabIdx == sidebarHover_);
            const int itemTop = GetSidebarItemTopY(item.tabIdx);
            RECT pillRc{
                Scale(2),
                itemTop + Scale(2),
                w - Scale(2),
                itemTop + itemH - Scale(2)
            };

            const COLORREF pillBg = selected ? RGB(226, 226, 226) : RGB(233, 233, 233);
            if (selected || hovered) {
                HBRUSH bgBr = CreateSolidBrush(pillBg);
                HGDIOBJ oldPen = SelectObject(memDc, GetStockObject(NULL_PEN));
                HGDIOBJ oldBr = SelectObject(memDc, bgBr);
                RoundRect(
                    memDc,
                    pillRc.left, pillRc.top, pillRc.right, pillRc.bottom,
                    Scale(kContentCardRadiusPx * 2),
                    Scale(kContentCardRadiusPx * 2)
                );
                SelectObject(memDc, oldBr);
                SelectObject(memDc, oldPen);
                DeleteObject(bgBr);
            }

            RECT iconRc{
                pillRc.left + Scale(12),
                pillRc.top,
                pillRc.left + Scale(32),
                pillRc.bottom
            };
            HGDIOBJ oldIconF = SelectObject(memDc, fluentIconFont_ ? fluentIconFont_ : uiFont_);
            const COLORREF iconCol = (item.tabIdx == kTabAbout && selected)
                ? kNDGlassInfoBlue
                : (selected ? kAccentBlue : RGB(82, 82, 82));
            SetTextColor(memDc, iconCol);
            DrawTextW(memDc, item.glyph, -1, &iconRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(memDc, oldIconF);

            RECT textRc{
                iconRc.right + Scale(6),
                pillRc.top,
                pillRc.right - Scale(8),
                pillRc.bottom
            };
            HGDIOBJ oldTextF = SelectObject(memDc, uiFont_);
            SetTextColor(memDc, selected ? RGB(20, 20, 20) : RGB(42, 42, 42));
            DrawTextW(memDc, item.label, -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(memDc, oldTextF);
        }

        // UClock と完全に同じ「移動距離連動で伸びて着地するアクセントバー」
        if (navIndicatorInit_) {
            const int barW = (std::max)(3, Scale(3));
            const int barLeft = Scale(4);
            const int barTop = static_cast<int>(std::round(navCurTop_));
            const int barBottom = (std::max)(barTop + barW, static_cast<int>(std::round(navCurBottom_)));

            if (activeTab_ == kTabAbout) {
                HRGN barRgn = CreateRoundRectRgn(barLeft, barTop, barLeft + barW + 1, barBottom + 1, barW, barW);
                const int savedClip = SaveDC(memDc);
                if (barRgn != nullptr) {
                    SelectClipRgn(memDc, barRgn);
                }
                TRIVERTEX verts[2]{};
                verts[0].x = barLeft;
                verts[0].y = barTop;
                verts[0].Red = static_cast<COLOR16>((kNDGlassCyan & 0xFFu) << 8);
                verts[0].Green = static_cast<COLOR16>(((kNDGlassCyan >> 8) & 0xFFu) << 8);
                verts[0].Blue = static_cast<COLOR16>(((kNDGlassCyan >> 16) & 0xFFu) << 8);
                verts[0].Alpha = 0xFF00;
                verts[1].x = barLeft + barW;
                verts[1].y = barBottom;
                verts[1].Red = static_cast<COLOR16>((kNDGlassPurple & 0xFFu) << 8);
                verts[1].Green = static_cast<COLOR16>(((kNDGlassPurple >> 8) & 0xFFu) << 8);
                verts[1].Blue = static_cast<COLOR16>(((kNDGlassPurple >> 16) & 0xFFu) << 8);
                verts[1].Alpha = 0xFF00;
                GRADIENT_RECT gRect{ 0, 1 };
                GradientFill(memDc, verts, 2, &gRect, 1, GRADIENT_FILL_RECT_V);
                RestoreDC(memDc, savedClip);
                if (barRgn != nullptr) {
                    DeleteObject(barRgn);
                }
            } else {
                HPEN barPen = CreatePen(PS_SOLID, 1, kAccentBlue);
                HBRUSH barBr = CreateSolidBrush(kAccentBlue);
                HGDIOBJ oldPen = SelectObject(memDc, barPen);
                HGDIOBJ oldBr = SelectObject(memDc, barBr);
                RoundRect(memDc, barLeft, barTop, barLeft + barW, barBottom, barW, barW);
                SelectObject(memDc, oldBr);
                SelectObject(memDc, oldPen);
                DeleteObject(barBr);
                DeleteObject(barPen);
            }
        }

        BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, oldBmp);
    }
    if (memDc != nullptr) {
        DeleteDC(memDc);
    }
}

LRESULT CALLBACK SettingsWindow::SidebarProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandleSidebarMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleSidebarMessage(HWND sidebarHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_GETDLGCODE:
            return DLGC_WANTARROWS;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(sidebarHwnd, &ps);
            PaintSidebar(sidebarHwnd, hdc);
            EndPaint(sidebarHwnd, &ps);
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, (sidebarHover_ >= 0) ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_MOUSEMOVE: {
            const int y = static_cast<short>(HIWORD(lParam));
            const int hit = HitTestSidebar(sidebarHwnd, y);
            if (hit != sidebarHover_) {
                sidebarHover_ = hit;
                InvalidateRect(sidebarHwnd, nullptr, FALSE);
            }
            if (!sidebarMouseTracking_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = sidebarHwnd;
                sidebarMouseTracking_ = (TrackMouseEvent(&tme) != FALSE);
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            sidebarMouseTracking_ = false;
            if (sidebarHover_ != -1) {
                sidebarHover_ = -1;
                InvalidateRect(sidebarHwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            SetFocus(sidebarHwnd);
            const int y = static_cast<short>(HIWORD(lParam));
            const int hit = HitTestSidebar(sidebarHwnd, y);
            if (hit >= 0 && hit != activeTab_) {
                SwitchTab(hit, true);
            }
            return 0;
        }

        case WM_KEYDOWN: {
            int nextTab = activeTab_;
            if (wParam == VK_UP) {
                nextTab = (std::max)(kTabGeneral, activeTab_ - 1);
            } else if (wParam == VK_DOWN) {
                nextTab = (std::min)(kTabAbout, activeTab_ + 1);
            } else if (wParam == VK_HOME) {
                nextTab = kTabGeneral;
            } else if (wParam == VK_END) {
                nextTab = kTabAbout;
            } else {
                break;
            }
            if (nextTab != activeTab_) {
                SwitchTab(nextTab, true);
            }
            return 0;
        }

        default:
            break;
    }
    return DefWindowProcW(sidebarHwnd, msg, wParam, lParam);
}

// ============================================================================
// 1 本の両端レンジスライダー（0% ～ 100%）の描画と操作
// ============================================================================

float SettingsWindow::RangePercentToX(int width, int percent) const {
    const float pad = static_cast<float>(Scale(16));
    const float usable = (std::max)(1.0f, static_cast<float>(width) - pad * 2.0f);
    const float ratio = static_cast<float>(ClampInt(percent, 0, 100)) / 100.0f;
    return pad + usable * ratio;
}

int SettingsWindow::RangeXToPercent(HWND sliderHwnd, int x) const {
    RECT rc = {};
    GetClientRect(sliderHwnd, &rc);
    const float pad = static_cast<float>(Scale(16));
    const float usable = (std::max)(1.0f, static_cast<float>(rc.right - rc.left) - pad * 2.0f);
    const float ratio = (static_cast<float>(x) - pad) / usable;
    const int percent = static_cast<int>(std::lround(ratio * 100.0f));
    return ClampInt(percent, 0, 100);
}

SettingsWindow::DragTarget SettingsWindow::HitTestRangeThumb(HWND sliderHwnd, int x, int y) const {
    RECT rc = {};
    GetClientRect(sliderHwnd, &rc);
    const int width = rc.right - rc.left;
    const float trackY = static_cast<float>(Scale(18));
    const float minX = RangePercentToX(width, displayMin_);
    const float maxX = RangePercentToX(width, currentMax_);

    const float dy = std::fabs(static_cast<float>(y) - trackY);
    if (dy > static_cast<float>(Scale(18))) {
        return DragTarget::None;
    }

    const float hitRadius = static_cast<float>(Scale(15));
    const float distMin = std::fabs(static_cast<float>(x) - minX);
    const float distMax = std::fabs(static_cast<float>(x) - maxX);

    if (distMin <= hitRadius && distMax <= hitRadius) {
        if (distMin < distMax) return DragTarget::MinThumb;
        if (distMax < distMin) return DragTarget::MaxThumb;
        return (static_cast<float>(x) <= (minX + maxX) * 0.5f) ? DragTarget::MinThumb : DragTarget::MaxThumb;
    }
    if (distMin <= hitRadius) return DragTarget::MinThumb;
    if (distMax <= hitRadius) return DragTarget::MaxThumb;
    return DragTarget::None;
}

void SettingsWindow::PaintRangeSlider(HWND sliderHwnd, HDC hdc) {
    RECT rc = {};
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
    if (rangeBackBmp_ == nullptr || rangeBackW_ != w || rangeBackH_ != h) {
        if (rangeBackBmp_ != nullptr) {
            DeleteObject(rangeBackBmp_);
            rangeBackBmp_ = nullptr;
        }
        rangeBackBmp_ = CreateCompatibleBitmap(hdc, w, h);
        rangeBackW_ = w;
        rangeBackH_ = h;
    }
    if (rangeBackBmp_ == nullptr) {
        DeleteDC(memDc);
        return;
    }
    HGDIOBJ oldBmp = SelectObject(memDc, rangeBackBmp_);
    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        const Gdiplus::Color bgColor(255, GetRValue(pageBgColor_), GetGValue(pageBgColor_), GetBValue(pageBgColor_));
        const Gdiplus::Color trackColor(255, 212, 216, 224);
        const Gdiplus::Color accentColor(255, 0, 120, 212);
        const Gdiplus::Color thumbFill(255, 255, 255, 255);
        const Gdiplus::Color thumbBorder(255, 186, 192, 204);
        const Gdiplus::Color tickColor(255, 148, 154, 166);
        const Gdiplus::Color tickTextColor(255, 92, 98, 108);

        g.Clear(bgColor);

        const float trackY = static_cast<float>(Scale(18));
        const float trackH = static_cast<float>((std::max)(4, Scale(5)));
        const float x0 = RangePercentToX(w, 0);
        const float x100 = RangePercentToX(w, 100);
        const float xMin = RangePercentToX(w, displayMin_);
        const float xMax = RangePercentToX(w, currentMax_);

        {
            Gdiplus::GraphicsPath trackPath;
            AddRoundedRectPath(trackPath, x0, trackY - trackH * 0.5f, x100 - x0, trackH, trackH * 0.5f);
            Gdiplus::SolidBrush trackBrush(trackColor);
            g.FillPath(&trackBrush, &trackPath);
        }

        if (xMax > xMin) {
            Gdiplus::GraphicsPath activePath;
            AddRoundedRectPath(activePath, xMin, trackY - trackH * 0.5f, xMax - xMin, trackH, trackH * 0.5f);
            Gdiplus::SolidBrush activeBrush(accentColor);
            g.FillPath(&activeBrush, &activePath);
        }

        {
            Gdiplus::Pen tickPen(tickColor, 1.0f);
            Gdiplus::FontFamily fontFamily(L"Yu Gothic UI");
            Gdiplus::Font tickFont(&fontFamily, static_cast<Gdiplus::REAL>(Scale(10)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            Gdiplus::SolidBrush textBrush(tickTextColor);
            Gdiplus::StringFormat fmt;

            const float tickTop = trackY + static_cast<float>(Scale(10));
            const float tickBot = tickTop + static_cast<float>(Scale(4));
            const float labelY = tickBot + static_cast<float>(Scale(2));

            constexpr int kTicks[] = { 0, 25, 50, 75, 100 };
            for (int p : kTicks) {
                const float tx = RangePercentToX(w, p);
                g.DrawLine(&tickPen, tx, tickTop, tx, tickBot);

                wchar_t label[16] = {};
                std::swprintf(label, ARRAYSIZE(label), L"%d%%", p);
                Gdiplus::RectF textRect(tx - static_cast<float>(Scale(20)), labelY, static_cast<float>(Scale(40)), static_cast<float>(Scale(16)));
                if (p == 0) {
                    fmt.SetAlignment(Gdiplus::StringAlignmentNear);
                    textRect.X = tx - static_cast<float>(Scale(4));
                } else if (p == 100) {
                    fmt.SetAlignment(Gdiplus::StringAlignmentFar);
                    textRect.X = tx - static_cast<float>(Scale(36));
                } else {
                    fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
                }
                g.DrawString(label, -1, &tickFont, textRect, &fmt, &textBrush);
            }
        }

        const auto drawThumb = [&](float cx, DragTarget kind) {
            const bool isActive = (dragTarget_ == kind);
            const bool isHover = (hoverTarget_ == kind);
            const float outerR = static_cast<float>(Scale(9));
            const float innerR = isActive
                ? static_cast<float>(Scale(4))
                : (isHover ? static_cast<float>(Scale(6)) : static_cast<float>(Scale(5)));

            Gdiplus::SolidBrush shadowBrush(Gdiplus::Color(35, 0, 0, 0));
            g.FillEllipse(&shadowBrush, cx - outerR, trackY - outerR + 1.0f, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::SolidBrush outerBrush(thumbFill);
            g.FillEllipse(&outerBrush, cx - outerR, trackY - outerR, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::Pen borderPen(thumbBorder, 1.0f);
            g.DrawEllipse(&borderPen, cx - outerR, trackY - outerR, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::SolidBrush innerBrush(accentColor);
            g.FillEllipse(&innerBrush, cx - innerR, trackY - innerR, innerR * 2.0f, innerR * 2.0f);
        };

        if (dragTarget_ == DragTarget::MinThumb) {
            drawThumb(xMax, DragTarget::MaxThumb);
            drawThumb(xMin, DragTarget::MinThumb);
        } else {
            drawThumb(xMin, DragTarget::MinThumb);
            drawThumb(xMax, DragTarget::MaxThumb);
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteDC(memDc);
}

LRESULT CALLBACK SettingsWindow::RangeSliderProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandleRangeSliderMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleRangeSliderMessage(HWND sliderHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(sliderHwnd, &ps);
            PaintRangeSlider(sliderHwnd, hdc);
            EndPaint(sliderHwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
        case WM_PRINT:
            PaintRangeSlider(sliderHwnd, reinterpret_cast<HDC>(wParam));
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                const bool interactive = (dragTarget_ != DragTarget::None || hoverTarget_ != DragTarget::None);
                SetCursor(LoadCursorW(nullptr, interactive ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            if (confirmInProgress_) {
                return 0;
            }
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));

            DragTarget target = HitTestRangeThumb(sliderHwnd, x, y);
            if (target == DragTarget::None) {
                const int clickedPercent = RangeXToPercent(sliderHwnd, x);
                const int dMin = std::abs(clickedPercent - displayMin_);
                const int dMax = std::abs(clickedPercent - currentMax_);
                target = (dMin <= dMax) ? DragTarget::MinThumb : DragTarget::MaxThumb;
            }

            dragTarget_ = target;
            hoverTarget_ = target;
            SetCapture(sliderHwnd);

            const int p = RangeXToPercent(sliderHwnd, x);
            if (dragTarget_ == DragTarget::MinThumb) {
                displayMin_ = ClampInt(p, kHardMinGainPercent, (std::min)(kMaxAllowedMinGainPercent, currentMax_ - 1));
            } else if (dragTarget_ == DragTarget::MaxThumb) {
                const int minAllowed = (std::max)(kMinAllowedMaxGainPercent, confirmedMin_ + 1);
                currentMax_ = ClampInt(p, minAllowed, kHardMaxGainPercent);
            }
            UpdateLabels();
            InvalidateRect(sliderHwnd, nullptr, FALSE);
            return 0;
        }

        case WM_MOUSEMOVE: {
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));

            if (dragTarget_ != DragTarget::None) {
                const int p = RangeXToPercent(sliderHwnd, x);
                if (dragTarget_ == DragTarget::MinThumb) {
                    const int nextMin = ClampInt(p, kHardMinGainPercent, (std::min)(kMaxAllowedMinGainPercent, currentMax_ - 1));
                    if (nextMin != displayMin_) {
                        displayMin_ = nextMin;
                        UpdateLabels();
                        InvalidateRect(sliderHwnd, nullptr, FALSE);
                    }
                } else if (dragTarget_ == DragTarget::MaxThumb) {
                    const int minAllowed = (std::max)(kMinAllowedMaxGainPercent, confirmedMin_ + 1);
                    const int nextMax = ClampInt(p, minAllowed, kHardMaxGainPercent);
                    if (nextMax != currentMax_) {
                        currentMax_ = nextMax;
                        UpdateLabels();
                        InvalidateRect(sliderHwnd, nullptr, FALSE);
                    }
                }
            } else {
                const DragTarget nextHover = HitTestRangeThumb(sliderHwnd, x, y);
                if (nextHover != hoverTarget_) {
                    hoverTarget_ = nextHover;
                    InvalidateRect(sliderHwnd, nullptr, FALSE);
                }
                if (!rangeMouseTracking_) {
                    TRACKMOUSEEVENT tme = {};
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = sliderHwnd;
                    rangeMouseTracking_ = (TrackMouseEvent(&tme) != FALSE);
                }
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            rangeMouseTracking_ = false;
            if (dragTarget_ == DragTarget::None && hoverTarget_ != DragTarget::None) {
                hoverTarget_ = DragTarget::None;
                InvalidateRect(sliderHwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP: {
            if (dragTarget_ != DragTarget::None) {
                const DragTarget released = dragTarget_;
                dragTarget_ = DragTarget::None;
                if (GetCapture() == sliderHwnd) {
                    ReleaseCapture();
                }
                InvalidateRect(sliderHwnd, nullptr, FALSE);

                if (released == DragTarget::MinThumb) {
                    if (displayMin_ != confirmedMin_ && !confirmInProgress_) {
                        PostMessageW(hwnd_, WM_APP_START_MIN_CONFIRM, static_cast<WPARAM>(displayMin_), 0);
                    }
                } else if (released == DragTarget::MaxThumb) {
                    if (callbacks_.onCommitLimits) {
                        callbacks_.onCommitLimits(confirmedMin_, currentMax_);
                    }
                }
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            if (dragTarget_ != DragTarget::None) {
                dragTarget_ = DragTarget::None;
                displayMin_ = confirmedMin_;
                UpdateLabels();
                InvalidateRect(sliderHwnd, nullptr, FALSE);
            }
            return 0;

        default:
            break;
    }

    return DefWindowProcW(sliderHwnd, msg, wParam, lParam);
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

        const Gdiplus::Color bgColor(255, GetRValue(pageBgColor_), GetGValue(pageBgColor_), GetBValue(pageBgColor_));
        const Gdiplus::Color trackColor(255, 220, 224, 232);
        const Gdiplus::Color liveNormalColor(255, 64, 186, 236);   // 快適範囲: NDGlass シアン
        const Gdiplus::Color liveOverColor(255, 240, 152, 36);     // 上限超過: アンバー
        const Gdiplus::Color accentColor(255, 0, 120, 212);
        const Gdiplus::Color thumbFill(255, 255, 255, 255);
        const Gdiplus::Color thumbBorder(255, 176, 184, 198);
        const Gdiplus::Color tickColor(255, 148, 154, 166);
        const Gdiplus::Color tickTextColor(255, 92, 98, 108);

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
                SetCursor(LoadCursorW(nullptr, (autoNdDragging_ || autoNdHoverThumb_) ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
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

// ============================================================================
// 設定ウィンドウ本体の構築・タブ切替・更新確認処理
// ============================================================================

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandleMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void SettingsWindow::CreateControls(HWND hwnd) {
    hwnd_ = hwnd;

    // UClock と完全に同じシステムフォントサイズ・ウェイト (10.5pt / 9pt / 15pt / 12.5pt Fluent Icons)
    uiFont_ = CreateUClockStyleFont(dpi_, 21, 144, 0, false);
    boldFont_ = CreateUClockStyleFont(dpi_, 21, 144, FW_SEMIBOLD, false);
    helpFont_ = CreateUClockStyleFont(dpi_, 9, 72, 0, false);
    titleFont_ = CreateUClockStyleFont(dpi_, 15, 72, FW_SEMIBOLD, false);
    linkFont_ = CreateUClockStyleFont(dpi_, 9, 72, 0, true);
    fluentIconFont_ = CreateFontW(
        -MulDiv(25, static_cast<int>(dpi_), 144),
        0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
        ResolveFluentIconFontName()
    );
    pageBgBrush_ = CreateSolidBrush(pageBgColor_);
    bigAppIcon_ = static_cast<HICON>(LoadImageW(
        hInstance_, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
        Scale(64), Scale(64), LR_DEFAULTCOLOR
    ));

    const auto setFont = [](HWND ctrl, HFONT font) {
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    };

    const int margin = Scale(12);
    const int navW = Scale(156);
    const int navGap = Scale(10);
    const int paneX = margin + navW + navGap;
    const int paneY = Scale(12);
    const int paneW = Scale(472);
    const int paneH = Scale(414);
    contentPaneRect_ = RECT{ paneX, paneY, paneX + paneW, paneY + paneH };

    // 左サイドバー
    sidebarHwnd_ = CreateWindowExW(
        0, kSidebarClass, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP,
        margin, paneY, navW, paneH,
        hwnd, nullptr, hInstance_, this
    );

    const int pageX = paneX + Scale(14);
    const int pageY = paneY + Scale(12);
    const int pageW = paneW - Scale(28);

    // ========================================================================
    // タブ 0: 全般
    // ========================================================================
    generalControls_.clear();
    const auto addGen = [&](HWND h) { generalControls_.push_back(h); return h; };

    grpRange_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"明るさの調整範囲",
        WS_CHILD | BS_GROUPBOX,
        pageX, pageY, pageW, Scale(132),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(grpRange_, uiFont_);

    lblRangeValue_ = addGen(CreateWindowExW(
        0, L"STATIC", L"",
        WS_CHILD | SS_RIGHT | SS_NOPREFIX,
        pageX + Scale(16), pageY + Scale(20), pageW - Scale(32), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblRangeValue_, boldFont_);

    rangeSlider_ = addGen(CreateWindowExW(
        0, kRangeSliderClass, L"",
        WS_CHILD,
        pageX + Scale(12), pageY + Scale(42), pageW - Scale(24), Scale(54),
        hwnd, nullptr, hInstance_, this
    ));

    lblRangeHint_ = addGen(CreateWindowExW(
        0, L"STATIC", L"※ 左つまみ（下限）を離すとプレビューし、5 秒間の確認画面が出ます。",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        pageX + Scale(16), pageY + Scale(102), pageW - Scale(32), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblRangeHint_, helpFont_);

    const int behY = pageY + Scale(140);
    grpBehavior_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"操作・動作設定",
        WS_CHILD | BS_GROUPBOX,
        pageX, behY, pageW, Scale(176),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(grpBehavior_, uiFont_);

    lblStepTitle_ = addGen(CreateWindowExW(
        0, L"STATIC", L"ホイール / タッチパッド 1 ノッチの変化量",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        pageX + Scale(16), behY + Scale(22), Scale(280), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblStepTitle_, uiFont_);

    lblStepValue_ = addGen(CreateWindowExW(
        0, L"STATIC", L"",
        WS_CHILD | SS_RIGHT | SS_NOPREFIX,
        pageX + pageW - Scale(136), behY + Scale(22), Scale(120), Scale(20),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblStepValue_, boldFont_);

    sliderStep_ = addGen(CreateWindowExW(
        0, TRACKBAR_CLASSW, L"",
        WS_CHILD | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
        pageX + Scale(12), behY + Scale(44), pageW - Scale(24), Scale(26),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSliderStep)), hInstance_, nullptr
    ));
    SendMessageW(sliderStep_, TBM_SETRANGE, TRUE, MAKELPARAM(1, 25));
    SendMessageW(sliderStep_, TBM_SETPAGESIZE, 0, 5);
    SendMessageW(sliderStep_, TBM_SETPOS, TRUE, currentStep_);

    chkSmooth_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"明るさの変化をなめらかにする",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        pageX + Scale(16), behY + Scale(78), pageW - Scale(32), Scale(24),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkSmooth)), hInstance_, nullptr
    ));
    setFont(chkSmooth_, uiFont_);
    SendMessageW(chkSmooth_, BM_SETCHECK, currentSmooth_ ? BST_CHECKED : BST_UNCHECKED, 0);

    chkFullscreenBypass_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"フルスクリーン時（動画・ゲーム等）は自動で一時解除する",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        pageX + Scale(16), behY + Scale(108), pageW - Scale(32), Scale(24),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkFullscreenBypass)), hInstance_, nullptr
    ));
    setFont(chkFullscreenBypass_, uiFont_);
    SendMessageW(chkFullscreenBypass_, BM_SETCHECK, currentFullscreenBypass_ ? BST_CHECKED : BST_UNCHECKED, 0);

    chkAutoStart_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"Windows 起動時に NDGlass を自動起動する",
        WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        pageX + Scale(16), behY + Scale(138), pageW - Scale(32), Scale(24),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoStart)), hInstance_, nullptr
    ));
    setFont(chkAutoStart_, uiFont_);
    SendMessageW(chkAutoStart_, BM_SETCHECK, currentAutoStart_ ? BST_CHECKED : BST_UNCHECKED, 0);

    const int styleY = pageY + Scale(324);
    grpStyle_ = addGen(CreateWindowExW(
        0, L"BUTTON", L"スタイル設定",
        WS_CHILD | BS_GROUPBOX,
        pageX, styleY, pageW, Scale(64),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(grpStyle_, uiFont_);

    lblTrayStyle_ = addGen(CreateWindowExW(
        0, L"STATIC", L"トレイアイコン:",
        WS_CHILD | SS_LEFT | SS_NOPREFIX,
        pageX + Scale(16), styleY + Scale(27), Scale(116), Scale(22),
        hwnd, nullptr, hInstance_, nullptr
    ));
    setFont(lblTrayStyle_, uiFont_);

    cmbTrayStyle_ = addGen(CreateWindowExW(
        0, L"COMBOBOX", L"",
        WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        pageX + Scale(136), styleY + Scale(24), Scale(144), Scale(160),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbTrayStyle)), hInstance_, nullptr
    ));
    setFont(cmbTrayStyle_, uiFont_);
    SendMessageW(cmbTrayStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"オリジナル"));
    SendMessageW(cmbTrayStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"システム"));
    SendMessageW(cmbTrayStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ライト"));
    SendMessageW(cmbTrayStyle_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"ダーク"));
    SendMessageW(cmbTrayStyle_, CB_SETCURSEL, static_cast<WPARAM>(ClampInt(static_cast<int>(currentTrayStyle_), 0, 3)), 0);

    // ========================================================================
    // タブ 1: オート ND（自動調光・統合ライブスライダー・時間帯指定）
    // ========================================================================
    autoNdControls_.clear();
    const auto addAutoNd = [&](HWND h) { autoNdControls_.push_back(h); return h; };
    {
        const int gx = pageX;
        const int gw = pageW;
        const int ix = gx + Scale(16);

        // 1. オート ND（自動調光）グループ
        grpAutoNdMain_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"オート ND（自動調光）",
            WS_CHILD | BS_GROUPBOX,
            gx, pageY, gw, Scale(154),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpAutoNdMain_, uiFont_);

        chkAutoNdEnabled_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"オート ND を有効にする",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            ix, pageY + Scale(22), gw - Scale(32), Scale(21),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoNdEnabled)), hInstance_, nullptr
        ));
        setFont(chkAutoNdEnabled_, uiFont_);

        chkAutoNdLearn_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"ユーザー操作による好みの明るさ変更を学習する",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            ix, pageY + Scale(46), gw - Scale(32), Scale(21),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoNdLearn)), hInstance_, nullptr
        ));
        setFont(chkAutoNdLearn_, uiFont_);

        chkAutoNdLearnTime_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"時間帯ごとの明るさ変更を学習する",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            ix + Scale(20), pageY + Scale(69), gw - Scale(52), Scale(21),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoNdLearnTime)), hInstance_, nullptr
        ));
        setFont(chkAutoNdLearnTime_, uiFont_);

        chkAutoNdSlowBrighten_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"明るさを上げるときはゆっくり変化させる",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            ix, pageY + Scale(93), gw - Scale(32), Scale(21),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoNdSlowBrighten)), hInstance_, nullptr
        ));
        setFont(chkAutoNdSlowBrighten_, uiFont_);

        chkAutoNdSched_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"指定した時間帯のみ有効:",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            ix, pageY + Scale(120), Scale(186), Scale(24),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkAutoNdSched)), hInstance_, nullptr
        ));
        setFont(chkAutoNdSched_, uiFont_);

        cmbAutoNdStart_ = addAutoNd(CreateWindowExW(
            0, L"COMBOBOX", L"",
            WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
            ix + Scale(190), pageY + Scale(118), Scale(82), Scale(220),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbAutoNdStart)), hInstance_, nullptr
        ));
        setFont(cmbAutoNdStart_, uiFont_);

        lblAutoNdTilde_ = addAutoNd(CreateWindowExW(
            0, L"STATIC", L"〜",
            WS_CHILD | SS_CENTER | SS_NOPREFIX,
            ix + Scale(274), pageY + Scale(122), Scale(22), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblAutoNdTilde_, uiFont_);

        cmbAutoNdEnd_ = addAutoNd(CreateWindowExW(
            0, L"COMBOBOX", L"",
            WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
            ix + Scale(298), pageY + Scale(118), Scale(82), Scale(220),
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

        // 2. 明るさ上限の調整・学習グループ（リアルタイム画面光量バー＋目標上限つまみ統合）
        const int liveY = pageY + Scale(162);
        grpAutoNdLive_ = addAutoNd(CreateWindowExW(
            0, L"BUTTON", L"明るさ上限の調整・学習",
            WS_CHILD | BS_GROUPBOX,
            gx, liveY, gw, Scale(226),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpAutoNdLive_, uiFont_);

        lblAutoNdCurrent_ = addAutoNd(CreateWindowExW(
            0, L"STATIC", L"現在の画面光量: --",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, liveY + Scale(22), Scale(182), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblAutoNdCurrent_, uiFont_);

        lblAutoNdTargetValue_ = addAutoNd(CreateWindowExW(
            0, L"STATIC", L"",
            WS_CHILD | SS_RIGHT | SS_NOPREFIX,
            gx + gw - Scale(240), liveY + Scale(22), Scale(224), Scale(20),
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
            0, L"BUTTON", L"今の明るさを基準として学習",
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
            L"※ 色付きバー（現在の画面）がつまみ（目標上限）を超えると自動で減光し、\r\n"
            L"　下回ると元の明るさへ戻ります（一時 OFF・緊急解除中は一時停止）。",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, liveY + Scale(166), gw - Scale(32), Scale(40),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblAutoNdHint_, helpFont_);
    }

    // ========================================================================
    // タブ 2: NDGlass について（UClock の「UClock について」と完全同一の 3 段構成）
    // ========================================================================
    aboutControls_.clear();
    const auto addAbout = [&](HWND h) { aboutControls_.push_back(h); return h; };
    {
        int y = pageY + Scale(4);
        const int gx = pageX;
        const int gw = pageW;
        const int ix = gx + Scale(16);

        // 1. アプリ情報ヘッダー（グループ枠なしのシンプルなレイアウト・64x64 大アイコン）
        const int hdrX = gx + Scale(4);
        const int hdrW = gw - Scale(8);
        const int iconSz = Scale(64);
        picAboutIcon_ = addAbout(CreateWindowExW(
            0, L"STATIC", L"",
            WS_CHILD | SS_OWNERDRAW,
            hdrX, y, iconSz, iconSz,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutIconBox)), hInstance_, nullptr
        ));

        const int infoX = hdrX + iconSz + Scale(16);
        const int infoW = (hdrX + hdrW) - infoX;
        lblAboutTitle_ = addAbout(CreateWindowExW(
            0, L"STATIC", L"NDGlass",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            infoX, y + Scale(10), infoW, Scale(26),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblAboutTitle_, titleFont_);

        const std::wstring verSub = std::wstring(L"バージョン ") + kAppVersion + L"  \u2022  MIT License";
        lblAboutVer_ = addAbout(CreateWindowExW(
            0, L"STATIC", verSub.c_str(),
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            infoX, y + Scale(40), infoW, Scale(18),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutVersionLabel)), hInstance_, nullptr
        ));
        setFont(lblAboutVer_, helpFont_);

        lblAboutDesc_ = addAbout(CreateWindowExW(
            0, L"STATIC",
            L"DisplayHDR 環境でも色味を変えず画面全体の光量だけを調整できる、軽量・完全ポータブルな可変 ND フィルターツールです。",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            hdrX, y + Scale(74), hdrW, Scale(34),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutDescLabel)), hInstance_, nullptr
        ));
        setFont(lblAboutDesc_, helpFont_);

        const std::wstring ghLinkText = std::wstring(L"GitHub: ") + kRepoUrl;
        lblLinkGitHub_ = addAbout(CreateWindowExW(
            0, L"STATIC", ghLinkText.c_str(),
            WS_CHILD | SS_LEFT | SS_NOTIFY | SS_NOPREFIX,
            hdrX, y + Scale(114), hdrW, Scale(18),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLinkGitHub)), hInstance_, nullptr
        ));
        setFont(lblLinkGitHub_, linkFont_);

        y += Scale(142);

        // 2. アップデート確認グループ（UClock と完全同一のボタン配置・文言）
        grpUpdate_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"アップデート確認（GitHub Releases）",
            WS_CHILD | BS_GROUPBOX,
            gx, y, gw, Scale(136),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpUpdate_, uiFont_);

        int iy = y + Scale(28);
        const int uBtnH = Scale(28);
        btnCheckUpdate_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"最新版を確認",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix, iy, Scale(120), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnCheckUpdate)), hInstance_, nullptr
        ));
        setFont(btnCheckUpdate_, uiFont_);

        btnDownloadUpdate_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"最新版を DL...",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON | WS_DISABLED,
            ix + Scale(128), iy, Scale(124), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnDownloadUpdate)), hInstance_, nullptr
        ));
        setFont(btnDownloadUpdate_, uiFont_);

        btnOpenReleases_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"リリースページを開く",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix + Scale(260), iy, Scale(152), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnOpenReleases)), hInstance_, nullptr
        ));
        setFont(btnOpenReleases_, uiFont_);

        iy += Scale(38);
        lblUpdateStatus_ = addAbout(CreateWindowExW(
            0, L"STATIC",
            L"「最新版を確認」を押すと、GitHub の最新リリースを確認します。\r\n"
            L"（自動通信は行わず、ボタンを押したときだけ確認します）",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, iy, gw - Scale(32), Scale(54),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdAboutStatusText)), hInstance_, nullptr
        ));
        setFont(lblUpdateStatus_, helpFont_);

        y += Scale(148);

        // 3. 設定ファイルグループ（UClock と完全同一構造）
        grpIniFile_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"設定ファイル",
            WS_CHILD | BS_GROUPBOX,
            gx, y, gw, Scale(94),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpIniFile_, uiFont_);

        iy = y + Scale(28);
        btnOpenIni_ = addAbout(CreateWindowExW(
            0, L"BUTTON", L"設定ファイル (NDGlass.ini) を開く",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix, iy, Scale(224), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnOpenIni)), hInstance_, nullptr
        ));
        setFont(btnOpenIni_, uiFont_);

        iy += Scale(34);
        lblIniHint_ = addAbout(CreateWindowExW(
            0, L"STATIC",
            L"※ 詳細設定の編集やバックアップ用に NDGlass.ini を既定のエディタで開きます。",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, iy, gw - Scale(32), Scale(18),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblIniHint_, helpFont_);
    }

    // ========================================================================
    // 下部共通フッターバー（UClock 統一配置）
    // ========================================================================
    const int footerY = paneY + paneH + Scale(12);
    const int btnH = Scale(30);
    btnResetDefaults_ = CreateWindowExW(
        0, L"BUTTON", L"既定に戻す",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        margin, footerY, Scale(100), btnH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnResetDefaults)), hInstance_, nullptr
    );
    setFont(btnResetDefaults_, uiFont_);

    btnClose_ = CreateWindowExW(
        0, L"BUTTON", L"閉じる",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        paneX + paneW - Scale(96), footerY, Scale(96), btnH,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnClose)), hInstance_, nullptr
    );
    setFont(btnClose_, uiFont_);

    const std::wstring footerCopy = std::wstring(L"NDGlass v") + kAppVersion + L"  \u00A9 2026 chiroru";
    lblCopyright_ = CreateWindowExW(
        0, L"STATIC", footerCopy.c_str(),
        WS_CHILD | WS_VISIBLE | SS_RIGHT | SS_NOPREFIX,
        margin, footerY + btnH + Scale(8), (paneX + paneW) - margin, Scale(18),
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLblCopyright)), hInstance_, nullptr
    );
    setFont(lblCopyright_, helpFont_);

    // 右ペイン切替フェードイン用の高速キャンバス（角丸枠線の内側に配置・初期非表示・UClock と同一）
    const int fadeInset = Scale(kContentCardRadiusPx + 1);
    paneFadeHwnd_ = CreateWindowExW(
        0,
        kPaneFadeOverlayClass,
        L"",
        WS_CHILD,
        paneX + fadeInset,
        paneY + fadeInset,
        paneW - fadeInset * 2,
        paneH - fadeInset * 2,
        hwnd,
        nullptr,
        hInstance_,
        this
    );

    UpdateLabels();
    suppressControlEvents_ = true;
    UpdateAutoNdUi();
    suppressControlEvents_ = false;
    SwitchTab(kTabGeneral, false);
}

void SettingsWindow::SetActiveTabControlsVisible(bool visible) {
    const int genCmd = (visible && activeTab_ == kTabGeneral) ? SW_SHOW : SW_HIDE;
    const int autoCmd = (visible && activeTab_ == kTabAutoNd) ? SW_SHOW : SW_HIDE;
    const int aboutCmd = (visible && activeTab_ == kTabAbout) ? SW_SHOW : SW_HIDE;
    for (HWND h : generalControls_) {
        ShowWindow(h, genCmd);
    }
    for (HWND h : autoNdControls_) {
        ShowWindow(h, autoCmd);
    }
    for (HWND h : aboutControls_) {
        ShowWindow(h, aboutCmd);
    }
}

void SettingsWindow::SyncAutoNdLiveTimer() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        autoNdLiveTimerActive_ = false;
        return;
    }
    const bool needLive = (activeTab_ == kTabAutoNd);
    if (needLive) {
        if (!autoNdLiveTimerActive_) {
            SetTimer(hwnd_, kAutoNdLiveTimerId, kAutoNdLiveTimerMs, nullptr);
            autoNdLiveTimerActive_ = true;
        }
    } else if (autoNdLiveTimerActive_) {
        KillTimer(hwnd_, kAutoNdLiveTimerId);
        autoNdLiveTimerActive_ = false;
        if (callbacks_.onEndAutoNdPreview) {
            callbacks_.onEndAutoNdPreview();
        }
    }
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
        case AutoNdLiveState::Running:
            if (liveAutoNdHasSample_ &&
                liveAutoNdApl_ > ComputeAutoNdOverThreshold(GetEffectiveAutoNdTargetApl(currentAutoNd_))) {
                std::swprintf(stateStr, ARRAYSIZE(stateStr), L"稼働中（上限超過・自動減光）");
            } else {
                std::swprintf(stateStr, ARRAYSIZE(stateStr), L"稼働中（快適範囲内）");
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
    const int roundedOff = static_cast<int>(std::lround(GetCurrentAutoNdTimeOffset(currentAutoNd_)));
    wchar_t valBuf[96]{};
    if (roundedOff != 0) {
        std::swprintf(valBuf, ARRAYSIZE(valBuf), L"目標上限: %d（時間帯 %+d）", effTarget, roundedOff);
    } else {
        std::swprintf(valBuf, ARRAYSIZE(valBuf), L"目標上限: %d", effTarget);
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
    SendMessageW(chkAutoNdEnabled_, BM_SETCHECK, currentAutoNd_.enabled ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkAutoNdLearn_, BM_SETCHECK, currentAutoNd_.learnFromWheel ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkAutoNdLearnTime_, BM_SETCHECK, currentAutoNd_.learnTimeOfDay ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(chkAutoNdLearnTime_, currentAutoNd_.learnFromWheel ? TRUE : FALSE);
    SendMessageW(chkAutoNdSlowBrighten_, BM_SETCHECK, currentAutoNd_.slowBrighten ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(chkAutoNdSched_, BM_SETCHECK, currentAutoNd_.scheduleEnabled ? BST_CHECKED : BST_UNCHECKED, 0);

    const int startIdx = ClampInt(currentAutoNd_.startMinutes / 30, 0, 47);
    const int endIdx = ClampInt(currentAutoNd_.endMinutes / 30, 0, 47);
    SendMessageW(cmbAutoNdStart_, CB_SETCURSEL, static_cast<WPARAM>(startIdx), 0);
    SendMessageW(cmbAutoNdEnd_, CB_SETCURSEL, static_cast<WPARAM>(endIdx), 0);

    EnableWindow(cmbAutoNdStart_, currentAutoNd_.scheduleEnabled ? TRUE : FALSE);
    EnableWindow(cmbAutoNdEnd_, currentAutoNd_.scheduleEnabled ? TRUE : FALSE);

    UpdateAutoNdTargetDisplay();
    RefreshAutoNdLiveMeter();
}

void SettingsWindow::SwitchTab(int tabIndex, bool animate) {
    const int targetTab = ClampInt(tabIndex, kTabGeneral, kTabAbout);
    const bool tabChanged = (targetTab != activeTab_);

    // 「NDGlass について」タブには初期化対象がないため「既定に戻す」を無効化（UClock と同一）
    EnableWindow(btnResetDefaults_, (targetTab != kTabAbout) ? TRUE : FALSE);

    if (animate && tabChanged) {
        paneFading_ = false;
        // 新しいページを表示する前に本物コントロールを隠し、即座に背景色キャンバスを表示する
        SetActiveTabControlsVisible(false);
        paneFadeAlpha_ = 0;
        paneSlideOffsetY_ = Scale(32);
        if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_)) {
            SetWindowPos(
                paneFadeHwnd_,
                HWND_TOP,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW
            );
            InvalidateRect(paneFadeHwnd_, nullptr, FALSE);
            UpdateWindow(paneFadeHwnd_);
        }

        StartSidebarBarAnimation(targetTab, true);
        if (activeTab_ == kTabAutoNd) {
            RefreshAutoNdLiveMeter();
        }
        SyncAutoNdLiveTimer();

        if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_) && CaptureRightPaneSnapshot()) {
            paneFadeStartMs_ = NowMs();
            paneFading_ = true;
        } else {
            FinishRightPaneTransition();
        }
        return;
    }

    paneFading_ = false;
    if (paneFadeHwnd_ != nullptr && IsWindow(paneFadeHwnd_)) {
        ShowWindow(paneFadeHwnd_, SW_HIDE);
    }

    StartSidebarBarAnimation(targetTab, false);
    if (activeTab_ == kTabAutoNd) {
        RefreshAutoNdLiveMeter();
    }
    SyncAutoNdLiveTimer();
    SetActiveTabControlsVisible(true);
    if (hwnd_ != nullptr) {
        InvalidateRect(hwnd_, &contentPaneRect_, FALSE);
    }
}

void SettingsWindow::PaintMainBackground(HWND hwnd, HDC hdc) const {
    RECT clientRc{};
    GetClientRect(hwnd, &clientRc);
    FillRect(hdc, &clientRc, GetSysColorBrush(COLOR_BTNFACE));
    DrawRoundedCard(
        hdc,
        contentPaneRect_,
        pageBgColor_,
        kContentCardBorderColor,
        Scale(kContentCardRadiusPx),
        true
    );
}

void SettingsWindow::UpdateLabels() {
    wchar_t buf[128] = {};
    std::swprintf(buf, ARRAYSIZE(buf), L"下限 %d%%  〜  上限 %d%%", displayMin_, currentMax_);
    SetWindowTextW(lblRangeValue_, buf);

    const int stepPos = static_cast<int>(SendMessageW(sliderStep_, TBM_GETPOS, 0, 0));
    std::swprintf(buf, ARRAYSIZE(buf), L"%d%% / 1ノッチ", stepPos);
    SetWindowTextW(lblStepValue_, buf);
}

void SettingsWindow::HandleMinSliderReleased(int candidateMin) {
    if (confirmInProgress_) {
        return;
    }

    const int safeCandidate = ClampInt(candidateMin, kHardMinGainPercent, (std::min)(kMaxAllowedMinGainPercent, currentMax_ - 1));
    if (safeCandidate == confirmedMin_) {
        displayMin_ = confirmedMin_;
        UpdateLabels();
        if (rangeSlider_ != nullptr) {
            InvalidateRect(rangeSlider_, nullptr, FALSE);
        }
        return;
    }

    confirmInProgress_ = true;

    if (callbacks_.onPreviewMin) {
        callbacks_.onPreviewMin(safeCandidate);
    }

    bool cancelledByEmergency = false;
    const bool accepted = ShowMinGainConfirmDialog(
        hInstance_,
        hwnd_,
        safeCandidate,
        confirmedMin_,
        dpi_,
        &activeConfirmHwnd_,
        &cancelledByEmergency
    );

    confirmInProgress_ = false;

    if (accepted) {
        confirmedMin_ = safeCandidate;
        displayMin_ = confirmedMin_;
        if (IsWindow(hwnd_)) {
            UpdateLabels();
            if (rangeSlider_ != nullptr) {
                InvalidateRect(rangeSlider_, nullptr, FALSE);
            }
        }
        if (callbacks_.onCommitLimits) {
            callbacks_.onCommitLimits(confirmedMin_, currentMax_);
        }
    } else {
        displayMin_ = confirmedMin_;
        if (IsWindow(hwnd_)) {
            UpdateLabels();
            if (rangeSlider_ != nullptr) {
                InvalidateRect(rangeSlider_, nullptr, FALSE);
            }
        }
        if (!cancelledByEmergency && callbacks_.onRevertPreview) {
            callbacks_.onRevertPreview();
        }
    }
}

void SettingsWindow::HandleResetDefaults() {
    if (activeTab_ == kTabAutoNd) {
        currentAutoNd_ = AutoNdSettings{};
        suppressControlEvents_ = true;
        UpdateAutoNdUi();
        suppressControlEvents_ = false;
        if (callbacks_.onCommitAutoNd) {
            callbacks_.onCommitAutoNd(currentAutoNd_);
        }
        return;
    }

    currentMax_ = kDefaultMaxGainPercent;
    currentStep_ = kDefaultStepPercent;
    currentSmooth_ = true;
    currentFullscreenBypass_ = false;
    currentTrayStyle_ = TrayIconStyle::Original;
    suppressControlEvents_ = true;
    SendMessageW(sliderStep_, TBM_SETPOS, TRUE, currentStep_);
    SendMessageW(chkSmooth_, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(chkFullscreenBypass_, BM_SETCHECK, BST_UNCHECKED, 0);
    SendMessageW(cmbTrayStyle_, CB_SETCURSEL, static_cast<WPARAM>(TrayIconStyle::Original), 0);
    suppressControlEvents_ = false;

    if (callbacks_.onCommitStep) {
        callbacks_.onCommitStep(currentStep_);
    }
    if (callbacks_.onCommitSmoothTransition) {
        callbacks_.onCommitSmoothTransition(true);
    }
    if (callbacks_.onCommitFullscreenBypass) {
        callbacks_.onCommitFullscreenBypass(false);
    }
    if (callbacks_.onCommitTrayIconStyle) {
        callbacks_.onCommitTrayIconStyle(TrayIconStyle::Original);
    }

    if (confirmedMin_ > kDefaultMinGainPercent) {
        displayMin_ = kDefaultMinGainPercent;
        UpdateLabels();
        if (rangeSlider_ != nullptr) {
            InvalidateRect(rangeSlider_, nullptr, FALSE);
        }
        if (callbacks_.onCommitLimits) {
            callbacks_.onCommitLimits(confirmedMin_, currentMax_);
        }
        PostMessageW(hwnd_, WM_APP_START_MIN_CONFIRM, static_cast<WPARAM>(kDefaultMinGainPercent), 0);
    } else {
        confirmedMin_ = kDefaultMinGainPercent;
        displayMin_ = kDefaultMinGainPercent;
        UpdateLabels();
        if (rangeSlider_ != nullptr) {
            InvalidateRect(rangeSlider_, nullptr, FALSE);
        }
        if (callbacks_.onCommitLimits) {
            callbacks_.onCommitLimits(confirmedMin_, currentMax_);
        }
    }
}

void SettingsWindow::UpdateAboutUiState() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }
    EnableWindow(btnCheckUpdate_, (!checkingUpdate_ && !downloadingUpdate_) ? TRUE : FALSE);
    const bool canDownload = !checkingUpdate_ && !downloadingUpdate_ &&
        lastUpdateResult_.success && lastUpdateResult_.hasUpdate && !lastUpdateResult_.assetDownloadUrl.empty();
    EnableWindow(btnDownloadUpdate_, canDownload ? TRUE : FALSE);
}

void SettingsWindow::StartUpdateCheck() {
    if (checkingUpdate_ || downloadingUpdate_) {
        return;
    }
    checkingUpdate_ = true;
    SetWindowTextW(lblUpdateStatus_, L"GitHub から最新リリース情報を確認しています...");
    UpdateAboutUiState();

    updateCancel_.Reset();
    HWND targetHwnd = hwnd_;
    std::lock_guard<std::mutex> lock(workerMutex_);
    if (checkThread_.joinable()) {
        checkThread_.join();
    }
    checkThread_ = std::thread([this, targetHwnd]() {
        auto result = std::make_unique<UpdateCheckResult>(CheckLatestReleaseSync(kAppVersion, &updateCancel_));
        if (!updateCancel_.IsCancelled() && IsWindow(targetHwnd)) {
            PostMessageW(targetHwnd, WM_APP_UPDATE_CHECK_DONE, 0, reinterpret_cast<LPARAM>(result.release()));
        }
    });
}

void SettingsWindow::StartUpdateDownload() {
    if (checkingUpdate_ || downloadingUpdate_ || lastUpdateResult_.assetDownloadUrl.empty()) {
        return;
    }

    std::wstring destPath;
    if (!PromptSaveZipPath(hwnd_, lastUpdateResult_.assetName, destPath)) {
        return;
    }

    downloadingUpdate_ = true;
    lastDownloadSavedPath_ = destPath;
    SetWindowTextW(lblUpdateStatus_, L"最新 ZIP をダウンロードしています...");
    UpdateAboutUiState();

    updateCancel_.Reset();
    const std::wstring url = lastUpdateResult_.assetDownloadUrl;
    HWND targetHwnd = hwnd_;

    std::lock_guard<std::mutex> lock(workerMutex_);
    if (downloadThread_.joinable()) {
        downloadThread_.join();
    }
    downloadThread_ = std::thread([this, targetHwnd, url, destPath]() {
        std::wstring err;
        const bool ok = DownloadFileWithProgressSync(
            url,
            destPath,
            updateCancel_,
            [this, targetHwnd](int pct, uint64_t recv, uint64_t total) {
                if (!updateCancel_.IsCancelled() && IsWindow(targetHwnd)) {
                    {
                        std::lock_guard<std::mutex> lk(workerMutex_);
                        pendingDownloadPercent_ = pct;
                        pendingDownloadReceived_ = recv;
                        pendingDownloadTotal_ = total;
                    }
                    PostMessageW(targetHwnd, WM_APP_DOWNLOAD_PROGRESS, 0, 0);
                }
            },
            err
        );

        if (!updateCancel_.IsCancelled() && IsWindow(targetHwnd)) {
            {
                std::lock_guard<std::mutex> lk(workerMutex_);
                pendingDownloadError_ = err;
            }
            PostMessageW(targetHwnd, WM_APP_DOWNLOAD_DONE, ok ? 1 : 0, 0);
        }
    });
}

LRESULT SettingsWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE:
            CreateControls(hwnd);
            return 0;

        case WM_ERASEBKGND:
            PaintMainBackground(hwnd, reinterpret_cast<HDC>(wParam));
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            if (hdc != nullptr) {
                DrawRoundedCard(
                    hdc,
                    contentPaneRect_,
                    pageBgColor_,
                    kContentCardBorderColor,
                    Scale(kContentCardRadiusPx),
                    false
                );
            }
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_DRAWITEM: {
            const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
            if (dis != nullptr && dis->CtlID == kIdAboutIconBox) {
                FillRect(dis->hDC, &dis->rcItem, pageBgBrush_);
                if (bigAppIcon_ != nullptr) {
                    const int w = dis->rcItem.right - dis->rcItem.left;
                    const int h = dis->rcItem.bottom - dis->rcItem.top;
                    DrawIconEx(dis->hDC, dis->rcItem.left, dis->rcItem.top, bigAppIcon_, w, h, 0, nullptr, DI_NORMAL);
                }
                return TRUE;
            }
            break;
        }

        case WM_TIMER:
            if (wParam == kAutoNdLiveTimerId) {
                if (activeTab_ == kTabAutoNd && !paneFading_) {
                    RefreshAutoNdLiveMeter();
                }
                return 0;
            }
            break;

        case WM_APP_PANE_FINISH_TRANSITION:
            if (paneFading_) {
                FinishRightPaneTransition();
            }
            return 0;

        case WM_ENTERSIZEMOVE:
            if (IsAnimating()) {
                // ドラッグ開始時はモーダルループへ入るため進行中のアニメを綺麗に完了させる（UClock と同一）
                if (navAnimating_) {
                    navCurTop_ = navTargetTop_;
                    navCurBottom_ = navTargetBottom_;
                    navAnimating_ = false;
                    if (sidebarHwnd_ != nullptr) {
                        InvalidateRect(sidebarHwnd_, nullptr, FALSE);
                    }
                }
                if (paneFading_) {
                    FinishRightPaneTransition();
                }
            }
            break;

        case WM_HSCROLL: {
            HWND targetSlider = reinterpret_cast<HWND>(lParam);
            const UINT code = LOWORD(wParam);
            if (targetSlider == sliderStep_) {
                currentStep_ = static_cast<int>(SendMessageW(sliderStep_, TBM_GETPOS, 0, 0));
                UpdateLabels();
                if (code == TB_ENDTRACK && callbacks_.onCommitStep) {
                    callbacks_.onCommitStep(currentStep_);
                }
            }
            return 0;
        }

        case WM_APP_START_MIN_CONFIRM:
            HandleMinSliderReleased(static_cast<int>(wParam));
            return 0;

        case WM_APP_UPDATE_CHECK_DONE: {
            std::unique_ptr<UpdateCheckResult> res(reinterpret_cast<UpdateCheckResult*>(lParam));
            checkingUpdate_ = false;
            if (res) {
                lastUpdateResult_ = *res;
                if (!res->success) {
                    SetWindowTextW(lblUpdateStatus_, res->errorMessage.c_str());
                } else if (res->hasUpdate) {
                    const std::wstring text =
                        L"新しいバージョン " + res->latestTag + L" が公開されています（現在 v" + kAppVersion + L"）。\r\n"
                        L"「最新版を DL...」から ZIP を保存して差し替えられます。";
                    SetWindowTextW(lblUpdateStatus_, text.c_str());
                } else {
                    const std::wstring text =
                        L"現在のバージョン（v" + std::wstring(kAppVersion) + L"）は最新です（最新タグ: " + res->latestTag + L"）。";
                    SetWindowTextW(lblUpdateStatus_, text.c_str());
                }
            }
            UpdateAboutUiState();
            return 0;
        }

        case WM_APP_DOWNLOAD_PROGRESS: {
            int pct = 0;
            uint64_t recv = 0;
            uint64_t total = 0;
            {
                std::lock_guard<std::mutex> lk(workerMutex_);
                pct = pendingDownloadPercent_;
                recv = pendingDownloadReceived_;
                total = pendingDownloadTotal_;
            }
            if (pct >= 0) {
                const std::wstring txt = L"ダウンロード中: " + std::to_wstring(pct) + L"% (" +
                    FormatBytesSimple(recv) + L" / " + FormatBytesSimple(total) + L")";
                SetWindowTextW(lblUpdateStatus_, txt.c_str());
            } else {
                const std::wstring txt = L"ダウンロード中: " + FormatBytesSimple(recv);
                SetWindowTextW(lblUpdateStatus_, txt.c_str());
            }
            return 0;
        }

        case WM_APP_DOWNLOAD_DONE: {
            const bool ok = (wParam != 0);
            std::wstring err;
            {
                std::lock_guard<std::mutex> lk(workerMutex_);
                err = pendingDownloadError_;
            }
            downloadingUpdate_ = false;
            UpdateAboutUiState();
            if (ok) {
                SetWindowTextW(lblUpdateStatus_, L"ダウンロードが完了しました。\r\nZIP を展開して NDGlass.exe を差し替えてください。");
                const std::wstring param = L"/select,\"" + lastDownloadSavedPath_ + L"\"";
                ShellExecuteW(nullptr, L"open", L"explorer.exe", param.c_str(), nullptr, SW_SHOWNORMAL);
            } else {
                SetWindowTextW(lblUpdateStatus_, err.empty() ? L"ダウンロードに失敗しました。" : err.c_str());
            }
            return 0;
        }

        case WM_COMMAND: {
            if (suppressControlEvents_) {
                return 0;
            }
            switch (LOWORD(wParam)) {
                case kIdChkSmooth:
                    currentSmooth_ = (SendMessageW(chkSmooth_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitSmoothTransition) {
                        callbacks_.onCommitSmoothTransition(currentSmooth_);
                    }
                    return 0;

                case kIdChkFullscreenBypass:
                    currentFullscreenBypass_ = (SendMessageW(chkFullscreenBypass_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitFullscreenBypass) {
                        callbacks_.onCommitFullscreenBypass(currentFullscreenBypass_);
                    }
                    return 0;

                case kIdChkAutoStart:
                    currentAutoStart_ = (SendMessageW(chkAutoStart_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitAutoStart) {
                        callbacks_.onCommitAutoStart(currentAutoStart_);
                    }
                    return 0;

                case kIdCmbTrayStyle:
                    if (HIWORD(wParam) == CBN_SELCHANGE) {
                        const LRESULT sel = SendMessageW(cmbTrayStyle_, CB_GETCURSEL, 0, 0);
                        if (sel >= 0 && sel <= 3) {
                            currentTrayStyle_ = static_cast<TrayIconStyle>(sel);
                            if (callbacks_.onCommitTrayIconStyle) {
                                callbacks_.onCommitTrayIconStyle(currentTrayStyle_);
                            }
                        }
                    }
                    return 0;

                case kIdChkAutoNdEnabled:
                    currentAutoNd_.enabled = (SendMessageW(chkAutoNdEnabled_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    RefreshAutoNdLiveMeter();
                    return 0;

                case kIdChkAutoNdLearn:
                    currentAutoNd_.learnFromWheel = (SendMessageW(chkAutoNdLearn_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    EnableWindow(chkAutoNdLearnTime_, currentAutoNd_.learnFromWheel ? TRUE : FALSE);
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    return 0;

                case kIdChkAutoNdLearnTime:
                    currentAutoNd_.learnTimeOfDay = (SendMessageW(chkAutoNdLearnTime_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    UpdateAutoNdTargetDisplay();
                    RefreshAutoNdLiveMeter();
                    return 0;

                case kIdChkAutoNdSlowBrighten:
                    currentAutoNd_.slowBrighten = (SendMessageW(chkAutoNdSlowBrighten_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    return 0;

                case kIdChkAutoNdSched:
                    currentAutoNd_.scheduleEnabled = (SendMessageW(chkAutoNdSched_, BM_GETCHECK, 0, 0) == BST_CHECKED);
                    EnableWindow(cmbAutoNdStart_, currentAutoNd_.scheduleEnabled ? TRUE : FALSE);
                    EnableWindow(cmbAutoNdEnd_, currentAutoNd_.scheduleEnabled ? TRUE : FALSE);
                    if (callbacks_.onCommitAutoNd) {
                        callbacks_.onCommitAutoNd(currentAutoNd_);
                    }
                    RefreshAutoNdLiveMeter();
                    return 0;

                case kIdCmbAutoNdStart:
                    if (HIWORD(wParam) == CBN_SELCHANGE) {
                        const LRESULT sel = SendMessageW(cmbAutoNdStart_, CB_GETCURSEL, 0, 0);
                        if (sel >= 0 && sel < 48) {
                            currentAutoNd_.startMinutes = static_cast<int>(sel) * 30;
                            if (callbacks_.onCommitAutoNd) {
                                callbacks_.onCommitAutoNd(currentAutoNd_);
                            }
                            RefreshAutoNdLiveMeter();
                        }
                    }
                    return 0;

                case kIdCmbAutoNdEnd:
                    if (HIWORD(wParam) == CBN_SELCHANGE) {
                        const LRESULT sel = SendMessageW(cmbAutoNdEnd_, CB_GETCURSEL, 0, 0);
                        if (sel >= 0 && sel < 48) {
                            currentAutoNd_.endMinutes = static_cast<int>(sel) * 30;
                            if (callbacks_.onCommitAutoNd) {
                                callbacks_.onCommitAutoNd(currentAutoNd_);
                            }
                            RefreshAutoNdLiveMeter();
                        }
                    }
                    return 0;

                case kIdBtnAutoNdLearnNow:
                    if (callbacks_.onLearnAutoNdNow) {
                        AutoNdSettings updated = currentAutoNd_;
                        if (callbacks_.onLearnAutoNdNow(updated)) {
                            currentAutoNd_ = updated;
                            suppressControlEvents_ = true;
                            UpdateAutoNdUi();
                            suppressControlEvents_ = false;
                        }
                    }
                    return 0;

                case kIdBtnAutoNdResetLearn:
                    if (callbacks_.onResetAutoNdLearning) {
                        AutoNdSettings updated = currentAutoNd_;
                        callbacks_.onResetAutoNdLearning(updated);
                        currentAutoNd_ = updated;
                        suppressControlEvents_ = true;
                        UpdateAutoNdUi();
                        suppressControlEvents_ = false;
                    }
                    return 0;

                case kIdBtnCheckUpdate:
                    StartUpdateCheck();
                    return 0;

                case kIdBtnDownloadUpdate:
                    StartUpdateDownload();
                    return 0;

                case kIdBtnOpenReleases: {
                    const std::wstring url = lastUpdateResult_.releaseUrl.empty()
                        ? std::wstring(kReleasesUrl)
                        : lastUpdateResult_.releaseUrl;
                    ShellExecuteW(nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    return 0;
                }

                case kIdLinkGitHub:
                    if (HIWORD(wParam) == STN_CLICKED) {
                        ShellExecuteW(nullptr, L"open", kRepoUrl, nullptr, nullptr, SW_SHOWNORMAL);
                    }
                    return 0;

                case kIdBtnOpenIni:
                    if (callbacks_.onOpenIniFile) {
                        callbacks_.onOpenIniFile();
                    }
                    return 0;

                case kIdBtnResetDefaults:
                    HandleResetDefaults();
                    return 0;

                case kIdBtnClose:
                case IDCANCEL:
                    DestroyWindow(hwnd);
                    return 0;

                default:
                    break;
            }
            break;
        }

        case WM_SETCURSOR:
            if (reinterpret_cast<HWND>(wParam) == lblLinkGitHub_) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
            break;

        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND ctrl = reinterpret_cast<HWND>(lParam);
            const int id = GetDlgCtrlID(ctrl);

            if (id == kIdLblCopyright) {
                SetBkMode(hdc, TRANSPARENT);
                SetTextColor(hdc, RGB(115, 115, 115));
                return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));
            }
            if (id == kIdBtnResetDefaults || id == kIdBtnClose) {
                SetBkMode(hdc, TRANSPARENT);
                return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_BTNFACE));
            }

            SetBkMode(hdc, TRANSPARENT);
            SetBkColor(hdc, pageBgColor_);
            if (id == kIdLinkGitHub) {
                SetTextColor(hdc, RGB(0, 102, 204));
            } else if (id == kIdAboutVersionLabel || id == kIdAboutDescLabel ||
                       ctrl == lblRangeHint_ ||
                       ctrl == lblAutoNdHint_ || ctrl == lblAutoNdLiveStatus_ ||
                       ctrl == lblUpdateStatus_ || ctrl == lblIniHint_) {
                SetTextColor(hdc, RGB(96, 96, 96));
            } else {
                SetTextColor(hdc, RGB(24, 24, 24));
            }
            return reinterpret_cast<INT_PTR>(pageBgBrush_);
        }

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kAutoNdLiveTimerId);
            autoNdLiveTimerActive_ = false;
            if (callbacks_.onEndAutoNdPreview) {
                callbacks_.onEndAutoNdPreview();
            }
            CancelPendingConfirm(false);
            StopWorkerThreads();
            if (navBackBmp_ != nullptr) { DeleteObject(navBackBmp_); navBackBmp_ = nullptr; navBackW_ = navBackH_ = 0; }
            if (paneSnapBmp_ != nullptr) { DeleteObject(paneSnapBmp_); paneSnapBmp_ = nullptr; paneSnapW_ = paneSnapH_ = 0; }
            if (paneBackBmp_ != nullptr) { DeleteObject(paneBackBmp_); paneBackBmp_ = nullptr; paneBackW_ = paneBackH_ = 0; }
            if (rangeBackBmp_ != nullptr) { DeleteObject(rangeBackBmp_); rangeBackBmp_ = nullptr; rangeBackW_ = rangeBackH_ = 0; }
            if (autoNdBackBmp_ != nullptr) { DeleteObject(autoNdBackBmp_); autoNdBackBmp_ = nullptr; autoNdBackW_ = autoNdBackH_ = 0; }
            lastLiveCurrentText_.clear();
            lastLiveTargetText_.clear();
            lastLiveStatusText_.clear();
            lastLiveRenderedApl_ = -1.0;
            lastLiveRenderedTarget_ = -1;
            lastLiveRenderedHasSample_ = false;
            sidebarMouseTracking_ = false;
            rangeMouseTracking_ = false;
            autoNdMouseTracking_ = false;
            navIndicatorInit_ = false;
            navAnimating_ = false;
            paneFading_ = false;
            if (uiFont_ != nullptr) { DeleteObject(uiFont_); uiFont_ = nullptr; }
            if (boldFont_ != nullptr) { DeleteObject(boldFont_); boldFont_ = nullptr; }
            if (helpFont_ != nullptr) { DeleteObject(helpFont_); helpFont_ = nullptr; }
            if (titleFont_ != nullptr) { DeleteObject(titleFont_); titleFont_ = nullptr; }
            if (linkFont_ != nullptr) { DeleteObject(linkFont_); linkFont_ = nullptr; }
            if (fluentIconFont_ != nullptr) { DeleteObject(fluentIconFont_); fluentIconFont_ = nullptr; }
            if (pageBgBrush_ != nullptr) { DeleteObject(pageBgBrush_); pageBgBrush_ = nullptr; }
            if (bigAppIcon_ != nullptr) { DestroyIcon(bigAppIcon_); bigAppIcon_ = nullptr; }
            generalControls_.clear();
            autoNdControls_.clear();
            aboutControls_.clear();
            hwnd_ = nullptr;
            sidebarHwnd_ = nullptr;
            paneFadeHwnd_ = nullptr;
            rangeSlider_ = nullptr;
            autoNdSlider_ = nullptr;
            activeTab_ = kTabGeneral;
            dragTarget_ = DragTarget::None;
            hoverTarget_ = DragTarget::None;
            autoNdDragging_ = false;
            autoNdHoverThumb_ = false;
            return 0;

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace ndglass
