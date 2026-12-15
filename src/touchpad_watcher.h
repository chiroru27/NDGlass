#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <functional>

// 高精度タッチパッド (Precision Touchpad) の 2 本指縦スクロールを Raw Input で安全に監視する
// （UClock と同等の HID Digitizer / TouchPad 直接解析方式・レジストリ書き込み一切なし）

namespace ndglass {

class TouchpadWatcher {
public:
    TouchpadWatcher() = default;
    ~TouchpadWatcher();

    TouchpadWatcher(const TouchpadWatcher&) = delete;
    TouchpadWatcher& operator=(const TouchpadWatcher&) = delete;

    // 監視スレッドを開始する
    // isTargetHovered: カーソルがトレイアイコン上にあるか判定するコールバック
    // onWheelDelta: WHEEL_DELTA (120) スケール相当のスクロール量を受け取るコールバック
    void Start(
        HINSTANCE hInstance,
        std::function<bool()> isTargetHovered,
        std::function<void(int)> onWheelDelta
    );

    // 監視スレッドを安全に停止し、Raw Input 登録を解除する
    void Stop();
};

} // namespace ndglass
