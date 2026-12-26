#pragma once

#include <windows.h>

#include <functional>
#include <string>
#include <vector>

// Windows 11 純正風 Fluent コンテキストメニュー（DWM 角丸・ダーク/ライト追従・Segoe Fluent Icons・Shift リアルタイム切替）

namespace ndglass {

struct FluentMenuItem {
    bool isSeparator = false;
    bool enabled = true;
    bool checked = false;
    bool accentIcon = false;
    UINT commandId = 0;
    std::wstring iconGlyph;    // Segoe Fluent Icons グリフ (例: L"\uE713")
    HICON customIcon = nullptr; // 本物のアプリアイコン (非所有・設定時は iconGlyph より優先描画)
    HWND previewHwnd = nullptr; // サブメニューホバー時に実寸ライブ Peek する対象ウィンドウ
    std::wstring label;        // メイン項目名
    std::wstring shortcutText; // 右端の薄文字ヒント (例: L"Ctrl+Alt+Shift+0")
    std::vector<FluentMenuItem> subItems; // カスケード展開するサブメニュー項目（空なら通常項目）
};

// コンテキストメニューの実寸ライブ Peek が現在表示中かどうかを返す（オート ND 誤反応防止用）
bool IsFluentLivePeekActive();

// 指定位置に Windows 11 風 Fluent ポップアップメニューを表示し、選択された commandId を返す（キャンセル時は 0）
// buildItems(shiftHeld) は初期表示時およびメニュー表示中の Shift 押下変化時にリアルタイムで呼ばれる
UINT ShowFluentContextMenu(
    HWND ownerHwnd,
    POINT anchorPt,
    const std::function<std::vector<FluentMenuItem>(bool shiftHeld)>& buildItems
);

} // namespace ndglass
