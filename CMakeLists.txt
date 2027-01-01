cmake_minimum_required(VERSION 3.20)
project(NDGlass VERSION 1.3.1 LANGUAGES CXX)

# C++17 を使用
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# MSVC のランタイムを静的リンク（単一 EXE として配布・実行しやすくするため）
if(MSVC)
    cmake_policy(SET CMP0091 NEW)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# UClock と同様に実行ファイルを build/bin/<Config> へまとめて出力
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

# NDGlass 本体（コンソールなし Win32 GUI 常駐アプリ）
add_executable(NDGlass WIN32
    src/main.cpp
    src/dimmer.cpp
    src/auto_nd.cpp
    src/solar_calc.cpp
    src/config.cpp
    src/tray.cpp
    src/fluent_menu.cpp
    src/hook.cpp
    src/touchpad_watcher.cpp
    src/update_checker.cpp
    src/settings/settings_window.cpp
    src/settings/settings_confirm_dialog.cpp
    src/settings/settings_tab_auto_nd.cpp
    src/settings/settings_tab_timeline.cpp
    src/settings/settings_tab_app_rules.cpp
    src/settings/settings_tab_power_save.cpp
    src/NDGlass.rc
    src/NDGlass.manifest
)
target_compile_definitions(NDGlass PRIVATE
    UNICODE
    _UNICODE
)
target_link_libraries(NDGlass PRIVATE
    Magnification
    Shell32
    User32
    Gdi32
    Gdiplus
    Comctl32
    Comdlg32
    Dwmapi
    UxTheme
    Advapi32
    Ole32
    Uuid
    Hid
    Msimg32
    Winhttp
    d3d11
    dxgi
    runtimeobject
)

# コンパイラオプション（UTF-8 ソース指定・高警告レベル）
if(MSVC)
    target_compile_options(NDGlass PRIVATE /utf-8 /W4)
endif()

# 6 機能対応の自動テスト（外部依存ゼロ・NDGlass.exe 本体には影響なし）
enable_testing()
add_executable(NDGlassTests
    tests/unit_tests.cpp
    src/dimmer.cpp
    src/auto_nd.cpp
    src/solar_calc.cpp
    src/config.cpp
)
target_include_directories(NDGlassTests PRIVATE src)
target_compile_definitions(NDGlassTests PRIVATE
    UNICODE
    _UNICODE
)
target_link_libraries(NDGlassTests PRIVATE
    Magnification
    Shell32
    User32
    Gdi32
    Dwmapi
    Advapi32
    Ole32
    Uuid
    d3d11
    dxgi
    runtimeobject
)
if(MSVC)
    target_compile_options(NDGlassTests PRIVATE /utf-8 /W4)
endif()
add_test(NAME NDGlassUnitTests COMMAND NDGlassTests)
