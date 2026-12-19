#include "settings_internal.h"
#include "../resource_ids.h"

#include <commctrl.h>
#include <cstdio>

namespace ndglass::settings_internal {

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

} // namespace ndglass::settings_internal
