#include "../settings_window.h"
#include "settings_internal.h"

#include <commdlg.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ndglass {

using namespace settings_internal;

void SettingsWindow::CreateTimelineTabControls(HWND hwnd, int pageX, int pageY, int pageW) {
    const auto setFont = [](HWND ctrl, HFONT font) {
        SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    };

    // ========================================================================
    // タブ 2: タイムライン（24 時間 EQ 学習カーブ・エクスポート／インポート）
    // ========================================================================
    timelineControls_.clear();
    const auto addTimeline = [&](HWND h) { timelineControls_.push_back(h); return h; };
    {
        const int gx = pageX;
        const int gw = pageW;
        const int ix = gx + Scale(16);
        const int uBtnH = Scale(28);

        grpTimelineChart_ = addTimeline(CreateWindowExW(
            0, L"BUTTON", L"光量タイムライン",
            WS_CHILD | WS_CLIPSIBLINGS | BS_GROUPBOX,
            gx, pageY, gw, Scale(258),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpTimelineChart_, uiFont_);

        lblTimelineHeader_ = addTimeline(CreateWindowExW(
            0, L"STATIC", L"",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, pageY + Scale(22), gw - Scale(32), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblTimelineHeader_, boldFont_);

        timelineChart_ = addTimeline(CreateWindowExW(
            0, kTimelineChartClass, L"",
            WS_CHILD | WS_CLIPSIBLINGS,
            gx + Scale(12), pageY + Scale(44), gw - Scale(24), Scale(188),
            hwnd, nullptr, hInstance_, this
        ));
        if (timelineChart_ != nullptr) {
            SetWindowPos(timelineChart_, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }

        lblTimelineHint_ = addTimeline(CreateWindowExW(
            0, L"STATIC",
            L"※ 各ポイントを上下ドラッグで微調整・ダブルクリックで ±0 にリセットできます。",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, pageY + Scale(235), gw - Scale(32), Scale(18),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblTimelineHint_, helpFont_);

        // 日の出・日の入り連動（オフライン計算）
        const int solarY = pageY + Scale(268);
        grpTimelineSolar_ = addTimeline(CreateWindowExW(
            0, L"BUTTON", L"日の出・日の入り連動",
            WS_CHILD | BS_GROUPBOX,
            gx, solarY, gw, Scale(90),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpTimelineSolar_, uiFont_);

        chkTimelineSolar_ = addTimeline(CreateWindowExW(
            0, L"BUTTON", L"太陽の動きに合わせて調整する",
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
            ix, solarY + Scale(22), Scale(220), Scale(22),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdChkTimelineSolar)), hInstance_, nullptr
        ));
        setFont(chkTimelineSolar_, uiFont_);

        lblTimelineSolarTimes_ = addTimeline(CreateWindowExW(
            0, L"STATIC", L"",
            WS_CHILD | SS_RIGHT | SS_NOPREFIX,
            gx + gw - Scale(196), solarY + Scale(24), Scale(180), Scale(18),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblTimelineSolarTimes_, helpFont_);

        lblTimelineSolarCity_ = addTimeline(CreateWindowExW(
            0, L"STATIC", L"地域:",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, solarY + Scale(56), Scale(36), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblTimelineSolarCity_, uiFont_);

        cmbTimelineSolarCity_ = addTimeline(CreateWindowExW(
            0, L"COMBOBOX", L"",
            WS_CHILD | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
            ix + Scale(38), solarY + Scale(53), Scale(102), Scale(220),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdCmbTimelineSolarCity)), hInstance_, nullptr
        ));
        setFont(cmbTimelineSolarCity_, uiFont_);
        const SolarCityPreset* presets = GetSolarCityPresets();
        for (int i = 0; i < kSolarPresetCount; ++i) {
            SendMessageW(cmbTimelineSolarCity_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(presets[i].name));
        }
        SendMessageW(cmbTimelineSolarCity_, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"カスタム"));

        lblTimelineSolarLat_ = addTimeline(CreateWindowExW(
            0, L"STATIC", L"緯度:",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix + Scale(148), solarY + Scale(56), Scale(36), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblTimelineSolarLat_, uiFont_);

        edtTimelineSolarLat_ = addTimeline(CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
            ix + Scale(186), solarY + Scale(53), Scale(66), Scale(23),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdEdtTimelineSolarLat)), hInstance_, nullptr
        ));
        setFont(edtTimelineSolarLat_, uiFont_);

        lblTimelineSolarLon_ = addTimeline(CreateWindowExW(
            0, L"STATIC", L"経度:",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix + Scale(260), solarY + Scale(56), Scale(36), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblTimelineSolarLon_, uiFont_);

        edtTimelineSolarLon_ = addTimeline(CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
            ix + Scale(298), solarY + Scale(53), Scale(74), Scale(23),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdEdtTimelineSolarLon)), hInstance_, nullptr
        ));
        setFont(edtTimelineSolarLon_, uiFont_);

        const int sumY = pageY + Scale(368);
        grpTimelineSummary_ = addTimeline(CreateWindowExW(
            0, L"BUTTON", L"学習サマリー・プロファイル",
            WS_CHILD | BS_GROUPBOX,
            gx, sumY, gw, Scale(90),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(grpTimelineSummary_, uiFont_);

        lblTimelineStats_ = addTimeline(CreateWindowExW(
            0, L"STATIC", L"",
            WS_CHILD | SS_LEFT | SS_NOPREFIX,
            ix, sumY + Scale(23), gw - Scale(32), Scale(20),
            hwnd, nullptr, hInstance_, nullptr
        ));
        setFont(lblTimelineStats_, helpFont_);

        btnTimelineExport_ = addTimeline(CreateWindowExW(
            0, L"BUTTON", L"エクスポート...",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix, sumY + Scale(50), Scale(122), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnTimelineExport)), hInstance_, nullptr
        ));
        setFont(btnTimelineExport_, uiFont_);

        btnTimelineImport_ = addTimeline(CreateWindowExW(
            0, L"BUTTON", L"インポート...",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix + Scale(130), sumY + Scale(50), Scale(122), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnTimelineImport)), hInstance_, nullptr
        ));
        setFont(btnTimelineImport_, uiFont_);

        btnTimelineResetCurve_ = addTimeline(CreateWindowExW(
            0, L"BUTTON", L"補正をリセット",
            WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
            ix + Scale(260), sumY + Scale(50), Scale(136), uBtnH,
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdBtnTimelineResetCurve)), hInstance_, nullptr
        ));
        setFont(btnTimelineResetCurve_, uiFont_);
    }
}

// ============================================================================
// 24 時間タイムライン EQ グラフの描画・操作および JSON エクスポート／インポート
// ============================================================================

namespace {

// アニメーション補間中もサブピクセル滑らかに描画するための実時刻 ⇔ 春分基準時刻マッピング
double MapRealMinuteToEquinoxAnim(double realMinute, double sr, double noon, double ss) {
    double m = std::fmod(realMinute, 1440.0);
    if (m < 0.0) {
        m += 1440.0;
    }
    if (m <= sr) {
        return (m / (std::max)(1.0, sr)) * 360.0;
    }
    if (m <= noon) {
        return 360.0 + ((m - sr) / (std::max)(1.0, noon - sr)) * 360.0;
    }
    if (m <= ss) {
        return 720.0 + ((m - noon) / (std::max)(1.0, ss - noon)) * 360.0;
    }
    return 1080.0 + ((m - ss) / (std::max)(1.0, 1440.0 - ss)) * 360.0;
}

double MapEquinoxMinuteToRealAnim(double eqMinute, double sr, double noon, double ss) {
    double e = std::fmod(eqMinute, 1440.0);
    if (e < 0.0) {
        e += 1440.0;
    }
    if (e <= 360.0) {
        return (e / 360.0) * sr;
    }
    if (e <= 720.0) {
        return sr + ((e - 360.0) / 360.0) * (noon - sr);
    }
    if (e <= 1080.0) {
        return noon + ((e - 720.0) / 360.0) * (ss - noon);
    }
    return ss + ((e - 1080.0) / 360.0) * (1440.0 - ss);
}

double EvalCosineTimeOffset(const std::array<double, kAutoNdTimeSlotCount>& offsets, double eqMinute) {
    double m = std::fmod(eqMinute, 1440.0);
    if (m < 0.0) {
        m += 1440.0;
    }
    constexpr double kSlotMinutes = 1440.0 / static_cast<double>(kAutoNdTimeSlotCount);
    const double slotF = m / kSlotMinutes;
    const int idx0 = static_cast<int>(slotF) % kAutoNdTimeSlotCount;
    const int idx1 = (idx0 + 1) % kAutoNdTimeSlotCount;
    const double frac = slotF - std::floor(slotF);
    const double w = 0.5 * (1.0 - std::cos(3.14159265358979323846 * frac));
    return offsets[static_cast<size_t>(idx0)] * (1.0 - w) + offsets[static_cast<size_t>(idx1)] * w;
}

// 各操作ポイント（0..7 + 24:00 ミラー）をグラフ上に描画する実時刻（分）を算出する
double GetTimelineSlotDisplayMinute(const AutoNdSettings& settings, int slotWithMirror) {
    if (slotWithMirror == kAutoNdTimeSlotCount) {
        return 1440.0;
    }
    const double eqMin = static_cast<double>((slotWithMirror % kAutoNdTimeSlotCount) * 180);
    if (!settings.seasonalSolarEnabled) {
        return eqMin;
    }
    return MapEquinoxMinuteToRealMinute(eqMin, GetAutoNdSolarTimesToday(settings));
}

int64_t MakeClockKey(const SYSTEMTIME& st) {
    return (static_cast<int64_t>(st.wYear) << 24) |
           (static_cast<int64_t>(st.wMonth) << 20) |
           (static_cast<int64_t>(st.wDay) << 14) |
           (static_cast<int64_t>(st.wHour) << 8) |
           static_cast<int64_t>(st.wMinute);
}

std::string FormatTenthAscii(double v) {
    if (!std::isfinite(v)) {
        return "0.0";
    }
    const double clamped = std::clamp(v, -kMaxAutoNdTimeOffset, kMaxAutoNdTimeOffset);
    const int tenths = static_cast<int>(std::lround(clamped * 10.0));
    if (tenths == 0) {
        return "0.0";
    }
    const int absT = (tenths < 0) ? -tenths : tenths;
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%s%d.%d", (tenths < 0) ? "-" : "", absT / 10, absT % 10);
    return std::string(buf);
}

bool PromptSaveTimelinePath(HWND owner, std::wstring& outPath) {
    wchar_t fileBuf[MAX_PATH] = L"NDGlass-timeline.json";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"NDGlass タイムライン (*.json)\0*.json\0すべてのファイル (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = ARRAYSIZE(fileBuf);
    ofn.lpstrDefExt = L"json";
    ofn.lpstrTitle = L"タイムラインの学習データをエクスポート";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetSaveFileNameW(&ofn) == FALSE) {
        return false;
    }
    outPath = fileBuf;
    return !outPath.empty();
}

bool PromptOpenTimelinePath(HWND owner, std::wstring& outPath) {
    wchar_t fileBuf[MAX_PATH]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"NDGlass タイムライン (*.json)\0*.json\0すべてのファイル (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = ARRAYSIZE(fileBuf);
    ofn.lpstrTitle = L"タイムラインの学習データをインポート";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&ofn) == FALSE) {
        return false;
    }
    outPath = fileBuf;
    return !outPath.empty();
}

void SkipJsonWs(const std::string& s, size_t& pos) {
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\r' || s[pos] == '\n')) {
        ++pos;
    }
}

bool FindJsonKeyValuePos(const std::string& s, const char* key, size_t& outPos) {
    const std::string quoted = std::string("\"") + key + "\"";
    size_t searchFrom = 0;
    while (searchFrom < s.size()) {
        const size_t found = s.find(quoted, searchFrom);
        if (found == std::string::npos) {
            return false;
        }
        size_t pos = found + quoted.size();
        SkipJsonWs(s, pos);
        if (pos < s.size() && s[pos] == ':') {
            ++pos;
            SkipJsonWs(s, pos);
            outPos = pos;
            return true;
        }
        searchFrom = found + quoted.size();
    }
    return false;
}

bool ParseJsonNumberStrict(const std::string& s, size_t& pos, double& outVal) {
    SkipJsonWs(s, pos);
    if (pos >= s.size()) {
        return false;
    }
    int sign = 1;
    if (s[pos] == '-') {
        sign = -1;
        ++pos;
    } else if (s[pos] == '+') {
        ++pos;
    }
    int intPart = 0;
    bool hasDigit = false;
    while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
        hasDigit = true;
        if (intPart < 1000000) {
            intPart = intPart * 10 + (s[pos] - '0');
        }
        ++pos;
    }
    double fracPart = 0.0;
    double scale = 0.1;
    if (pos < s.size() && s[pos] == '.') {
        ++pos;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            hasDigit = true;
            if (scale >= 1e-6) {
                fracPart += static_cast<double>(s[pos] - '0') * scale;
                scale *= 0.1;
            }
            ++pos;
        }
    }
    if (!hasDigit) {
        return false;
    }
    outVal = static_cast<double>(sign) * (static_cast<double>(intPart) + fracPart);
    return std::isfinite(outVal);
}

bool ParseTimelineProfileJson(const std::string& raw, AutoNdSettings& inOutSettings, std::wstring& outError) {
    std::string text = raw;
    // UTF-8 BOM が付いている場合は除去
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    // format フィールドが存在する場合は NDGlass.TimelineProfile であることを確認
    size_t fmtPos = 0;
    if (FindJsonKeyValuePos(text, "format", fmtPos)) {
        if (fmtPos >= text.size() || text[fmtPos] != '"') {
            outError = L"プロファイル形式（format）が不正です。";
            return false;
        }
        const size_t endQuote = text.find('"', fmtPos + 1);
        if (endQuote == std::string::npos) {
            outError = L"プロファイル形式（format）が不正です。";
            return false;
        }
        const std::string fmtVal = text.substr(fmtPos + 1, endQuote - fmtPos - 1);
        if (fmtVal != "NDGlass.TimelineProfile") {
            outError = L"NDGlass のタイムラインプロファイルではありません。";
            return false;
        }
    }

    size_t targetPos = 0;
    double targetVal = 0.0;
    if (!FindJsonKeyValuePos(text, "targetApl", targetPos) || !ParseJsonNumberStrict(text, targetPos, targetVal)) {
        outError = L"基本光量（targetApl）が読み取れませんでした。";
        return false;
    }

    size_t arrPos = 0;
    if (!FindJsonKeyValuePos(text, "timeOffsets", arrPos) || arrPos >= text.size() || text[arrPos] != '[') {
        outError = L"時間帯オフセット配列（timeOffsets）が見つかりませんでした。";
        return false;
    }
    ++arrPos;

    std::array<double, kAutoNdTimeSlotCount> parsedOffsets{};
    for (int i = 0; i < kAutoNdTimeSlotCount; ++i) {
        double v = 0.0;
        if (!ParseJsonNumberStrict(text, arrPos, v)) {
            outError = L"時間帯オフセット（8 区分）の数値が不足または不正です。";
            return false;
        }
        const double clamped = std::clamp(v, -kMaxAutoNdTimeOffset, kMaxAutoNdTimeOffset);
        const double rounded = std::round(clamped * 10.0) / 10.0;
        parsedOffsets[static_cast<size_t>(i)] = (std::fabs(rounded) < 0.05) ? 0.0 : rounded;

        SkipJsonWs(text, arrPos);
        if (i + 1 < kAutoNdTimeSlotCount) {
            if (arrPos >= text.size() || text[arrPos] != ',') {
                outError = L"時間帯オフセット配列（timeOffsets）の区切りが不正です。";
                return false;
            }
            ++arrPos;
        }
    }
    SkipJsonWs(text, arrPos);
    if (arrPos >= text.size() || text[arrPos] != ']') {
        outError = L"時間帯オフセット配列（timeOffsets）は 8 項目である必要があります。";
        return false;
    }

    AutoNdSettings next = inOutSettings;
    next.targetApl = ClampInt(static_cast<int>(std::lround(targetVal)), kMinAutoNdTargetApl, kMaxAutoNdTargetApl);
    next.timeOffsets = parsedOffsets;

    size_t countPos = 0;
    double countVal = 0.0;
    if (FindJsonKeyValuePos(text, "learnedCount", countPos) && ParseJsonNumberStrict(text, countPos, countVal)) {
        next.learnedCount = (std::max)(0, static_cast<int>(std::lround(countVal)));
    }

    size_t learnTimePos = 0;
    if (FindJsonKeyValuePos(text, "learnTimeOfDay", learnTimePos)) {
        if (text.compare(learnTimePos, 4, "true") == 0) {
            next.learnTimeOfDay = true;
        } else if (text.compare(learnTimePos, 5, "false") == 0) {
            next.learnTimeOfDay = false;
        }
    }

    // 季節追従フィールド（任意・旧バージョン JSON との完全後方互換）
    size_t solarEnPos = 0;
    if (FindJsonKeyValuePos(text, "seasonalSolarEnabled", solarEnPos)) {
        if (text.compare(solarEnPos, 4, "true") == 0) {
            next.seasonalSolarEnabled = true;
        } else if (text.compare(solarEnPos, 5, "false") == 0) {
            next.seasonalSolarEnabled = false;
        }
    }
    size_t solarPresetPos = 0;
    double solarPresetVal = 0.0;
    if (FindJsonKeyValuePos(text, "solarPresetIndex", solarPresetPos) && ParseJsonNumberStrict(text, solarPresetPos, solarPresetVal)) {
        next.solarPresetIndex = ClampInt(static_cast<int>(std::lround(solarPresetVal)), 0, kSolarPresetCustom);
    }
    size_t solarLatPos = 0;
    double solarLatVal = 0.0;
    if (FindJsonKeyValuePos(text, "solarLatitude", solarLatPos) && ParseJsonNumberStrict(text, solarLatPos, solarLatVal)) {
        next.solarLatitude = std::clamp(solarLatVal, kMinSolarLatitude, kMaxSolarLatitude);
    }
    size_t solarLonPos = 0;
    double solarLonVal = 0.0;
    if (FindJsonKeyValuePos(text, "solarLongitude", solarLonPos) && ParseJsonNumberStrict(text, solarLonPos, solarLonVal)) {
        next.solarLongitude = std::clamp(solarLonVal, kMinSolarLongitude, kMaxSolarLongitude);
    }

    inOutSettings = next;
    return true;
}

} // namespace

int SettingsWindow::HitTestTimelineNode(HWND chartHwnd, int x, int y) const {
    RECT rc{};
    GetClientRect(chartHwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const float left = static_cast<float>(Scale(34));
    const float right = static_cast<float>(w - Scale(12));
    const float top = static_cast<float>(Scale(22));
    const float bottom = static_cast<float>(h - Scale(24));
    const float plotW = (std::max)(1.0f, right - left);
    const float plotH = (std::max)(1.0f, bottom - top);

    const float hitR = static_cast<float>(Scale(13));
    const float hitR2 = hitR * hitR;
    int bestSlot = -1;
    float bestDist2 = hitR2;

    for (int slot = 0; slot <= kAutoNdTimeSlotCount; ++slot) {
        const int actualSlot = slot % kAutoNdTimeSlotCount;
        const double slotMin = timelineAnimInit_
            ? ((slot == kAutoNdTimeSlotCount)
                ? 1440.0
                : MapEquinoxMinuteToRealAnim(
                    static_cast<double>(actualSlot * 180),
                    timelineAnimCur_.sunriseMin,
                    timelineAnimCur_.noonMin,
                    timelineAnimCur_.sunsetMin))
            : GetTimelineSlotDisplayMinute(currentAutoNd_, slot);
        const float nx = left + static_cast<float>(slotMin / 1440.0) * plotW;
        const double baseApl = timelineAnimInit_ ? timelineAnimCur_.targetApl : static_cast<double>(currentAutoNd_.targetApl);
        const double offVal = timelineAnimInit_ ? timelineAnimCur_.timeOffsets[static_cast<size_t>(actualSlot)] : currentAutoNd_.timeOffsets[static_cast<size_t>(actualSlot)];
        const double target = std::clamp(
            baseApl + offVal,
            static_cast<double>(kMinAutoNdTargetApl),
            static_cast<double>(kMaxAutoNdTargetApl)
        );
        const float ny = bottom - static_cast<float>(target / 100.0) * plotH;
        const float dx = static_cast<float>(x) - nx;
        const float dy = static_cast<float>(y) - ny;
        const float d2 = dx * dx + dy * dy;
        if (d2 <= bestDist2) {
            bestDist2 = d2;
            bestSlot = actualSlot;
        }
    }
    return bestSlot;
}

double SettingsWindow::TimelineYToOffset(HWND chartHwnd, int y) const {
    RECT rc{};
    GetClientRect(chartHwnd, &rc);
    const int h = rc.bottom - rc.top;
    const float top = static_cast<float>(Scale(22));
    const float bottom = static_cast<float>(h - Scale(24));
    const float plotH = (std::max)(1.0f, bottom - top);

    const double ratio = (static_cast<double>(bottom) - static_cast<double>(y)) / static_cast<double>(plotH);
    const int desiredTarget = ClampInt(
        static_cast<int>(std::lround(ratio * 100.0)),
        kMinAutoNdTargetApl,
        kMaxAutoNdTargetApl
    );
    const double rawOffset = static_cast<double>(desiredTarget - currentAutoNd_.targetApl);
    const double clamped = std::clamp(rawOffset, -kMaxAutoNdTimeOffset, kMaxAutoNdTimeOffset);
    const double rounded = std::round(clamped);
    return (std::fabs(rounded) < 0.05) ? 0.0 : rounded;
}

void SettingsWindow::PaintTimelineChart(HWND chartHwnd, HDC hdc) {
    RECT rc{};
    GetClientRect(chartHwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        return;
    }

    HDC memDc = CreateCompatibleDC(hdc);
    if (memDc == nullptr) {
        return;
    }
    if (timelineBackBmp_ == nullptr || timelineBackW_ != w || timelineBackH_ != h) {
        if (timelineBackBmp_ != nullptr) {
            DeleteObject(timelineBackBmp_);
            timelineBackBmp_ = nullptr;
        }
        timelineBackBmp_ = CreateCompatibleBitmap(hdc, w, h);
        timelineBackW_ = w;
        timelineBackH_ = h;
    }
    if (timelineBackBmp_ == nullptr) {
        DeleteDC(memDc);
        return;
    }

    HGDIOBJ oldBmp = SelectObject(memDc, timelineBackBmp_);
    {
        Gdiplus::Graphics g(memDc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);

        const Gdiplus::Color outerBg(255, GetRValue(pageBgColor_), GetGValue(pageBgColor_), GetBValue(pageBgColor_));
        g.Clear(outerBg);

        const float left = static_cast<float>(Scale(34));
        const float right = static_cast<float>(w - Scale(12));
        const float top = static_cast<float>(Scale(22));
        const float bottom = static_cast<float>(h - Scale(24));
        const float plotW = (std::max)(1.0f, right - left);
        const float plotH = (std::max)(1.0f, bottom - top);

        const auto minuteToX = [&](double mins) -> float {
            return left + static_cast<float>(mins / 1440.0) * plotW;
        };
        const auto valToY = [&](double val) -> float {
            const double c = std::clamp(val, 0.0, 100.0);
            return bottom - static_cast<float>(c / 100.0) * plotH;
        };

        // 描画用の補間状態を取得（未初期化時のみ現在値で即初期化）
        if (!timelineAnimInit_) {
            SyncTimelineAnimationTarget(false);
        }
        const TimelineVisualState& vis = timelineAnimCur_;
        const auto evalVisTargetAt = [&](double realMin) -> double {
            const double eqMin = MapRealMinuteToEquinoxAnim(realMin, vis.sunriseMin, vis.noonMin, vis.sunsetMin);
            const double off = EvalCosineTimeOffset(vis.timeOffsets, eqMin);
            return std::clamp(vis.targetApl + off, static_cast<double>(kMinAutoNdTargetApl), static_cast<double>(kMaxAutoNdTargetApl));
        };
        const auto getVisSlotMinute = [&](int slotWithMirror) -> double {
            if (slotWithMirror == kAutoNdTimeSlotCount) {
                return 1440.0;
            }
            const double eqMin = static_cast<double>((slotWithMirror % kAutoNdTimeSlotCount) * 180);
            return MapEquinoxMinuteToRealAnim(eqMin, vis.sunriseMin, vis.noonMin, vis.sunsetMin);
        };

        // 1. プロット領域の白背景＋夜間帯の淡い背景シェーディング（日の出・日の入り連動時は滑らかに伸縮）
        {
            Gdiplus::SolidBrush plotBg(Gdiplus::Color(255, 255, 255, 255));
            g.FillRectangle(&plotBg, left, top, plotW, plotH);

            const float xSunrise = minuteToX(vis.sunriseMin);
            const float xSunset = minuteToX(vis.sunsetMin);

            Gdiplus::SolidBrush nightBg(Gdiplus::Color(22, 76, 108, 168));
            g.FillRectangle(&nightBg, left, top, (std::max)(0.0f, xSunrise - left), plotH);
            g.FillRectangle(&nightBg, xSunset, top, (std::max)(0.0f, right - xSunset), plotH);

            if (vis.solarAlpha > 0.01) {
                const BYTE lineA = static_cast<BYTE>(std::clamp(std::lround(150.0 * vis.solarAlpha), 0L, 255L));
                Gdiplus::Pen sunrisePen(Gdiplus::Color(lineA, 224, 150, 38), 1.1f);
                sunrisePen.SetDashStyle(Gdiplus::DashStyleDash);
                g.DrawLine(&sunrisePen, xSunrise, top, xSunrise, bottom);

                Gdiplus::Pen sunsetPen(Gdiplus::Color(lineA, 99, 102, 241), 1.1f);
                sunsetPen.SetDashStyle(Gdiplus::DashStyleDash);
                g.DrawLine(&sunsetPen, xSunset, top, xSunset, bottom);
            }

            // スケジュール指定が有効な場合は上端にさりげなく稼働帯を表示
            if (currentAutoNd_.scheduleEnabled) {
                Gdiplus::SolidBrush schedBrush(Gdiplus::Color(115, 64, 186, 236));
                const float stripH = static_cast<float>((std::max)(3, Scale(3)));
                const int sMin = currentAutoNd_.startMinutes;
                const int eMin = currentAutoNd_.endMinutes;
                if (sMin == eMin) {
                    g.FillRectangle(&schedBrush, left, top, plotW, stripH);
                } else if (sMin < eMin) {
                    const float xs = minuteToX(static_cast<double>(sMin));
                    const float xe = minuteToX(static_cast<double>(eMin));
                    g.FillRectangle(&schedBrush, xs, top, xe - xs, stripH);
                } else {
                    const float xs = minuteToX(static_cast<double>(sMin));
                    const float xe = minuteToX(static_cast<double>(eMin));
                    g.FillRectangle(&schedBrush, left, top, xe - left, stripH);
                    g.FillRectangle(&schedBrush, xs, top, right - xs, stripH);
                }
            }
        }

        // 2. グリッド線と軸ラベル（縦: 0/25/50/75/100, 横: 3 時間ごと 0..24）
        Gdiplus::FontFamily fontFamily(L"Yu Gothic UI");
        Gdiplus::Font axisFont(&fontFamily, static_cast<Gdiplus::REAL>(Scale(10)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush axisTextBrush(Gdiplus::Color(255, 102, 108, 120));
        Gdiplus::Pen gridPen(Gdiplus::Color(255, 232, 235, 242), 1.0f);
        {
            Gdiplus::StringFormat yFmt;
            yFmt.SetAlignment(Gdiplus::StringAlignmentFar);
            yFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);

            constexpr int kYTicks[] = { 0, 25, 50, 75, 100 };
            for (int v : kYTicks) {
                const float y = valToY(static_cast<double>(v));
                g.DrawLine(&gridPen, left, y, right, y);

                wchar_t buf[16]{};
                std::swprintf(buf, ARRAYSIZE(buf), L"%d", v);
                Gdiplus::RectF tr(0.0f, y - static_cast<float>(Scale(8)), left - static_cast<float>(Scale(5)), static_cast<float>(Scale(16)));
                g.DrawString(buf, -1, &axisFont, tr, &yFmt, &axisTextBrush);
            }

            Gdiplus::StringFormat xFmt;
            xFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
            for (int slot = 0; slot <= kAutoNdTimeSlotCount; ++slot) {
                const int hr = slot * 3;
                const float x = minuteToX(static_cast<double>(hr * 60));
                g.DrawLine(&gridPen, x, top, x, bottom);

                wchar_t buf[16]{};
                if (hr % 6 == 0) {
                    std::swprintf(buf, ARRAYSIZE(buf), L"%d時", hr);
                } else {
                    std::swprintf(buf, ARRAYSIZE(buf), L"%d", hr);
                }
                Gdiplus::RectF tr(x - static_cast<float>(Scale(16)), bottom + static_cast<float>(Scale(4)), static_cast<float>(Scale(32)), static_cast<float>(Scale(16)));
                g.DrawString(buf, -1, &axisFont, tr, &xFmt, &axisTextBrush);
            }
        }

        // 3 & 4. 24 時間コサイン補間カーブと基本光量ライン（有効側を実線＋塗りで強調）
        const bool timeEnabled = currentAutoNd_.learnTimeOfDay;
        constexpr int kSamples = 96; // 15 分刻み
        Gdiplus::PointF curvePts[kSamples + 1];
        for (int i = 0; i <= kSamples; ++i) {
            const double mins = (i == kSamples) ? 0.0 : static_cast<double>(i * 15);
            const double val = evalVisTargetAt(mins);
            curvePts[i] = Gdiplus::PointF(minuteToX(static_cast<double>(i * 15)), valToY(val));
        }

        const float baseY = valToY(vis.targetApl);
        if (timeEnabled) {
            // 時間帯学習 ON: ベースは控えめなグレー点線、有効な 24 時間カーブを鮮やかなブルー実線で描画
            {
                Gdiplus::Pen basePen(Gdiplus::Color(175, 130, 140, 158), 1.0f);
                basePen.SetDashStyle(Gdiplus::DashStyleDash);
                g.DrawLine(&basePen, left, baseY, right, baseY);

                Gdiplus::SolidBrush baseLblBrush(Gdiplus::Color(200, 118, 128, 146));
                Gdiplus::StringFormat rFmt;
                rFmt.SetAlignment(Gdiplus::StringAlignmentFar);
                Gdiplus::RectF br(right - static_cast<float>(Scale(52)), baseY - static_cast<float>(Scale(14)), static_cast<float>(Scale(48)), static_cast<float>(Scale(14)));
                g.DrawString(L"基本", -1, &axisFont, br, &rFmt, &baseLblBrush);
            }

            Gdiplus::GraphicsPath fillPath;
            fillPath.AddLine(left, bottom, curvePts[0].X, curvePts[0].Y);
            fillPath.AddLines(curvePts, kSamples + 1);
            fillPath.AddLine(curvePts[kSamples].X, curvePts[kSamples].Y, right, bottom);
            fillPath.CloseFigure();

            Gdiplus::LinearGradientBrush areaBrush(
                Gdiplus::PointF(left, top),
                Gdiplus::PointF(left, bottom),
                Gdiplus::Color(78, 64, 186, 236),
                Gdiplus::Color(6, 64, 186, 236)
            );
            g.FillPath(&areaBrush, &fillPath);

            Gdiplus::Pen curvePen(Gdiplus::Color(255, 0, 120, 212), static_cast<float>((std::max)(2, Scale(2))));
            curvePen.SetLineJoin(Gdiplus::LineJoinRound);
            g.DrawLines(&curvePen, curvePts, kSamples + 1);
        } else {
            // 時間帯学習 OFF: 未適用のカーブは薄いグレー点線（参照表示）、実際に効いているベースをグリーン実線で強調
            {
                Gdiplus::Pen ghostPen(Gdiplus::Color(150, 144, 152, 168), 1.3f);
                ghostPen.SetDashStyle(Gdiplus::DashStyleDash);
                ghostPen.SetLineJoin(Gdiplus::LineJoinRound);
                g.DrawLines(&ghostPen, curvePts, kSamples + 1);
            }

            {
                Gdiplus::LinearGradientBrush baseAreaBrush(
                    Gdiplus::PointF(left, baseY),
                    Gdiplus::PointF(left, bottom),
                    Gdiplus::Color(52, 22, 163, 74),
                    Gdiplus::Color(5, 22, 163, 74)
                );
                g.FillRectangle(&baseAreaBrush, left, baseY, plotW, (std::max)(0.0f, bottom - baseY));

                Gdiplus::Pen activeBasePen(Gdiplus::Color(245, 22, 163, 74), static_cast<float>((std::max)(2, Scale(2))));
                g.DrawLine(&activeBasePen, left, baseY, right, baseY);

                Gdiplus::SolidBrush baseLblBrush(Gdiplus::Color(240, 21, 128, 61));
                Gdiplus::StringFormat rFmt;
                rFmt.SetAlignment(Gdiplus::StringAlignmentFar);
                Gdiplus::RectF br(right - static_cast<float>(Scale(96)), baseY - static_cast<float>(Scale(15)), static_cast<float>(Scale(92)), static_cast<float>(Scale(15)));
                g.DrawString(L"基本（適用中）", -1, &axisFont, br, &rFmt, &baseLblBrush);
            }
        }

        // 5. 現在時刻の縦ライン＆現在点マーカー（時刻進行時も滑らかに移動）
        {
            SYSTEMTIME st{};
            GetLocalTime(&st);
            const float nowX = minuteToX(vis.nowMin);
            const double nowEff = timeEnabled
                ? evalVisTargetAt(vis.nowMin)
                : vis.targetApl;
            const float nowY = valToY(nowEff);

            Gdiplus::Pen nowPen(Gdiplus::Color(195, 236, 146, 32), 1.3f);
            nowPen.SetDashStyle(Gdiplus::DashStyleDot);
            g.DrawLine(&nowPen, nowX, top, nowX, bottom);

            const float dotR = static_cast<float>(Scale(4));
            Gdiplus::SolidBrush nowOuter(Gdiplus::Color(255, 255, 255, 255));
            Gdiplus::SolidBrush nowInner(Gdiplus::Color(255, 236, 146, 32));
            g.FillEllipse(&nowOuter, nowX - dotR - 1.0f, nowY - dotR - 1.0f, (dotR + 1.0f) * 2.0f, (dotR + 1.0f) * 2.0f);
            g.FillEllipse(&nowInner, nowX - dotR, nowY - dotR, dotR * 2.0f, dotR * 2.0f);

            // 現在時刻ラベルをプロット上部の余白へ配置（左右はみ出し防止）
            wchar_t nowBuf[32]{};
            std::swprintf(nowBuf, ARRAYSIZE(nowBuf), L"現在 %02d:%02d", static_cast<int>(st.wHour), static_cast<int>(st.wMinute));
            const float tagW = static_cast<float>(Scale(68));
            const float tagX = std::clamp(nowX - tagW * 0.5f, left, right - tagW);
            Gdiplus::SolidBrush nowTxtBrush(Gdiplus::Color(255, 198, 114, 16));
            Gdiplus::StringFormat cFmt;
            cFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
            Gdiplus::RectF tagRc(tagX, static_cast<float>(Scale(3)), tagW, static_cast<float>(Scale(16)));
            g.DrawString(nowBuf, -1, &axisFont, tagRc, &cFmt, &nowTxtBrush);
        }

        // 6. プロット枠線
        {
            Gdiplus::Pen borderPen(Gdiplus::Color(255, 214, 218, 228), 1.0f);
            g.DrawRectangle(&borderPen, left, top, plotW, plotH);
        }

        // 7. 3 時間ごとの 8 ポイント（＋右端 24:00 の連動ミラー点、日の出・日の入り連動時は実時刻へ滑らか移動）
        const int activeSlot = (timelineDragSlot_ >= 0) ? timelineDragSlot_ : timelineHoverSlot_;
        for (int slot = 0; slot <= kAutoNdTimeSlotCount; ++slot) {
            const int actualSlot = slot % kAutoNdTimeSlotCount;
            const bool isMirror = (slot == kAutoNdTimeSlotCount);
            const bool isHighlighted = (actualSlot == activeSlot) && timeEnabled;
            const float nx = minuteToX(getVisSlotMinute(slot));
            const double target = std::clamp(
                vis.targetApl + vis.timeOffsets[static_cast<size_t>(actualSlot)],
                static_cast<double>(kMinAutoNdTargetApl),
                static_cast<double>(kMaxAutoNdTargetApl)
            );
            const float ny = valToY(target);

            const float outerR = static_cast<float>(Scale(isHighlighted ? 7 : (isMirror ? 4 : 5)));
            const float innerR = static_cast<float>(Scale(isHighlighted ? 4 : (isMirror ? 2 : 3)));

            Gdiplus::SolidBrush shadowBr(Gdiplus::Color(38, 0, 0, 0));
            g.FillEllipse(&shadowBr, nx - outerR, ny - outerR + 1.0f, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::SolidBrush whiteBr(Gdiplus::Color(isMirror ? 215 : 255, 255, 255, 255));
            g.FillEllipse(&whiteBr, nx - outerR, ny - outerR, outerR * 2.0f, outerR * 2.0f);

            Gdiplus::Pen ringPen(Gdiplus::Color(255, 174, 182, 198), 1.0f);
            g.DrawEllipse(&ringPen, nx - outerR, ny - outerR, outerR * 2.0f, outerR * 2.0f);

            const Gdiplus::Color dotCol = timeEnabled
                ? (isMirror ? Gdiplus::Color(170, 0, 120, 212) : Gdiplus::Color(255, 0, 120, 212))
                : Gdiplus::Color(190, 146, 154, 168);
            Gdiplus::SolidBrush dotBr(dotCol);
            g.FillEllipse(&dotBr, nx - innerR, ny - innerR, innerR * 2.0f, innerR * 2.0f);
        }

        // 8. ホバー／ドラッグ中の吹き出しツールチップ
        if (activeSlot >= 0 && activeSlot < kAutoNdTimeSlotCount) {
            const double slotMin = getVisSlotMinute(activeSlot);
            const int dispTotalMin = ClampInt(static_cast<int>(std::lround(slotMin)), 0, 1439);
            const float nx = minuteToX(slotMin);
            const double off = vis.timeOffsets[static_cast<size_t>(activeSlot)];
            const int eff = ClampInt(
                static_cast<int>(std::lround(vis.targetApl + off)),
                kMinAutoNdTargetApl,
                kMaxAutoNdTargetApl
            );
            const float ny = valToY(static_cast<double>(eff));

            const std::wstring offText = FormatSignedTenthWide(off);
            wchar_t tipBuf[64]{};
            std::swprintf(tipBuf, ARRAYSIZE(tipBuf), L"%02d:%02d  光量 %d（%s）", dispTotalMin / 60, dispTotalMin % 60, eff, offText.c_str());

            Gdiplus::Font tipFont(&fontFamily, static_cast<Gdiplus::REAL>(Scale(12)), Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
            Gdiplus::RectF measured{};
            g.MeasureString(tipBuf, -1, &tipFont, Gdiplus::PointF(0.0f, 0.0f), &measured);

            const float pillW = (std::min)(plotW - 4.0f, (std::max)(static_cast<float>(Scale(126)), measured.Width + static_cast<float>(Scale(16))));
            const float pillH = static_cast<float>(Scale(24));
            const float pillX = std::clamp(nx - pillW * 0.5f, left + 2.0f, right - pillW - 2.0f);
            float pillY = ny - pillH - static_cast<float>(Scale(10));
            if (pillY < top + 2.0f) {
                pillY = ny + static_cast<float>(Scale(12));
            }

            Gdiplus::GraphicsPath pillPath;
            AddRoundedRectPath(pillPath, pillX, pillY, pillW, pillH, static_cast<float>(Scale(5)));
            Gdiplus::SolidBrush pillBg(Gdiplus::Color(238, 34, 40, 52));
            g.FillPath(&pillBg, &pillPath);

            Gdiplus::SolidBrush pillTxt(Gdiplus::Color(255, 255, 255, 255));
            Gdiplus::StringFormat tFmt;
            tFmt.SetAlignment(Gdiplus::StringAlignmentCenter);
            tFmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
            Gdiplus::RectF tRc(pillX, pillY, pillW, pillH);
            g.DrawString(tipBuf, -1, &tipFont, tRc, &tFmt, &pillTxt);
        }
    }

    BitBlt(hdc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
    SelectObject(memDc, oldBmp);
    DeleteDC(memDc);
}

LRESULT CALLBACK SettingsWindow::TimelineChartProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
    if (self != nullptr) {
        return self->HandleTimelineChartMessage(hwnd, msg, wParam, lParam);
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleTimelineChartMessage(HWND chartHwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(chartHwnd, &ps);
            PaintTimelineChart(chartHwnd, hdc);
            EndPaint(chartHwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
        case WM_PRINT:
            PaintTimelineChart(chartHwnd, reinterpret_cast<HDC>(wParam));
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                const bool interactive = currentAutoNd_.learnTimeOfDay && (timelineDragSlot_ >= 0 || timelineHoverSlot_ >= 0);
                SetCursor(LoadCursorW(nullptr, interactive ? IDC_SIZENS : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            if (!currentAutoNd_.learnTimeOfDay) {
                return 0;
            }
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));
            const int hit = HitTestTimelineNode(chartHwnd, x, y);
            if (hit >= 0) {
                timelineDragSlot_ = hit;
                timelineHoverSlot_ = hit;
                timelineDragOrigOffset_ = currentAutoNd_.timeOffsets[static_cast<size_t>(hit)];
                SetCapture(chartHwnd);
                currentAutoNd_.timeOffsets[static_cast<size_t>(hit)] = TimelineYToOffset(chartHwnd, y);
                UpdateTimelineUi();
                UpdateAutoNdTargetDisplay();
            }
            return 0;
        }

        case WM_LBUTTONDBLCLK: {
            if (!currentAutoNd_.learnTimeOfDay) {
                return 0;
            }
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));
            const int hit = HitTestTimelineNode(chartHwnd, x, y);
            if (hit >= 0) {
                currentAutoNd_.timeOffsets[static_cast<size_t>(hit)] = 0.0;
                UpdateTimelineUi();
                UpdateAutoNdTargetDisplay();
                if (callbacks_.onCommitAutoNd) {
                    callbacks_.onCommitAutoNd(currentAutoNd_);
                }
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            const int x = static_cast<short>(LOWORD(lParam));
            const int y = static_cast<short>(HIWORD(lParam));
            if (timelineDragSlot_ >= 0) {
                const double nextOff = TimelineYToOffset(chartHwnd, y);
                if (std::fabs(nextOff - currentAutoNd_.timeOffsets[static_cast<size_t>(timelineDragSlot_)]) >= 0.05) {
                    currentAutoNd_.timeOffsets[static_cast<size_t>(timelineDragSlot_)] = nextOff;
                    UpdateTimelineUi();
                    UpdateAutoNdTargetDisplay();
                }
            } else {
                const int hit = HitTestTimelineNode(chartHwnd, x, y);
                if (hit != timelineHoverSlot_) {
                    timelineHoverSlot_ = hit;
                    InvalidateRect(chartHwnd, nullptr, FALSE);
                }
                if (!timelineMouseTracking_) {
                    TRACKMOUSEEVENT tme{};
                    tme.cbSize = sizeof(tme);
                    tme.dwFlags = TME_LEAVE;
                    tme.hwndTrack = chartHwnd;
                    timelineMouseTracking_ = (TrackMouseEvent(&tme) != FALSE);
                }
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            timelineMouseTracking_ = false;
            if (timelineDragSlot_ < 0 && timelineHoverSlot_ != -1) {
                timelineHoverSlot_ = -1;
                InvalidateRect(chartHwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP:
            if (timelineDragSlot_ >= 0) {
                timelineDragSlot_ = -1;
                if (GetCapture() == chartHwnd) {
                    ReleaseCapture();
                }
                UpdateTimelineUi();
                UpdateAutoNdTargetDisplay();
                if (callbacks_.onCommitAutoNd) {
                    callbacks_.onCommitAutoNd(currentAutoNd_);
                }
            }
            return 0;

        case WM_CAPTURECHANGED:
            if (timelineDragSlot_ >= 0 && timelineDragSlot_ < kAutoNdTimeSlotCount) {
                // ドラッグ中断時は元のオフセット値へ安全に復元する
                currentAutoNd_.timeOffsets[static_cast<size_t>(timelineDragSlot_)] = timelineDragOrigOffset_;
                timelineDragSlot_ = -1;
                UpdateTimelineUi();
                UpdateAutoNdTargetDisplay();
            }
            return 0;

        default:
            break;
    }
    return DefWindowProcW(chartHwnd, msg, wParam, lParam);
}

void SettingsWindow::SyncTimelineAnimationTarget(bool animate) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    lastTimelineClockKey_ = MakeClockKey(st);

    TimelineVisualState next{};
    next.targetApl = static_cast<double>(currentAutoNd_.targetApl);
    next.timeOffsets = currentAutoNd_.timeOffsets;
    if (currentAutoNd_.seasonalSolarEnabled) {
        const SolarTimes s = GetAutoNdSolarTimesToday(currentAutoNd_);
        next.sunriseMin = static_cast<double>(s.sunriseMinutes);
        next.noonMin = static_cast<double>(s.solarNoonMinutes);
        next.sunsetMin = static_cast<double>(s.sunsetMinutes);
        next.solarAlpha = 1.0;
    } else {
        next.sunriseMin = 360.0;
        next.noonMin = 720.0;
        next.sunsetMin = 1080.0;
        next.solarAlpha = 0.0;
    }
    next.nowMin = static_cast<double>(st.wHour * 60 + st.wMinute);
    next.learnTimeOfDay = currentAutoNd_.learnTimeOfDay;
    next.scheduleEnabled = currentAutoNd_.scheduleEnabled;
    next.startMinutes = currentAutoNd_.startMinutes;
    next.endMinutes = currentAutoNd_.endMinutes;

    const bool canAnimate =
        animate &&
        timelineAnimInit_ &&
        activeTab_ == kTabTimeline &&
        !paneFading_ &&
        timelineDragSlot_ < 0;

    if (!timelineAnimInit_) {
        timelineAnimInit_ = true;
        timelineAnimStart_ = next;
        timelineAnimCur_ = next;
        timelineAnimTarget_ = next;
        timelineAnimating_ = false;
        if (timelineChart_ != nullptr) {
            InvalidateRect(timelineChart_, nullptr, FALSE);
        }
        return;
    }

    auto stateDiffers = [](const TimelineVisualState& a, const TimelineVisualState& b) -> bool {
        if (a.learnTimeOfDay != b.learnTimeOfDay) return true;
        if (a.scheduleEnabled != b.scheduleEnabled) return true;
        if (a.startMinutes != b.startMinutes || a.endMinutes != b.endMinutes) return true;
        if (std::fabs(a.targetApl - b.targetApl) >= 0.05) return true;
        if (std::fabs(a.sunriseMin - b.sunriseMin) >= 0.05) return true;
        if (std::fabs(a.noonMin - b.noonMin) >= 0.05) return true;
        if (std::fabs(a.sunsetMin - b.sunsetMin) >= 0.05) return true;
        if (std::fabs(a.solarAlpha - b.solarAlpha) >= 0.01) return true;
        if (std::fabs(a.nowMin - b.nowMin) >= 0.05) return true;
        for (int i = 0; i < kAutoNdTimeSlotCount; ++i) {
            if (std::fabs(a.timeOffsets[static_cast<size_t>(i)] - b.timeOffsets[static_cast<size_t>(i)]) >= 0.05) {
                return true;
            }
        }
        return false;
    };

    if (!stateDiffers(timelineAnimTarget_, next) && !timelineAnimating_) {
        return;
    }

    if (!canAnimate) {
        timelineAnimStart_ = next;
        timelineAnimCur_ = next;
        timelineAnimTarget_ = next;
        timelineAnimating_ = false;
        if (timelineChart_ != nullptr) {
            InvalidateRect(timelineChart_, nullptr, FALSE);
        }
        return;
    }

    timelineAnimStart_ = timelineAnimCur_;
    timelineAnimCur_.learnTimeOfDay = next.learnTimeOfDay;
    timelineAnimCur_.scheduleEnabled = next.scheduleEnabled;
    timelineAnimCur_.startMinutes = next.startMinutes;
    timelineAnimCur_.endMinutes = next.endMinutes;
    // 日付またぎ（23:59 → 00:00）時は左端へワープさせて横切りを防ぐ
    if (std::fabs(next.nowMin - timelineAnimStart_.nowMin) > 720.0) {
        timelineAnimStart_.nowMin = next.nowMin;
    }
    timelineAnimTarget_ = next;
    timelineAnimStartMs_ = NowMs();
    timelineAnimDurationMs_ = 280.0;
    timelineAnimating_ = true;
    if (timelineChart_ != nullptr) {
        InvalidateRect(timelineChart_, nullptr, FALSE);
    }
}

void SettingsWindow::StepTimelineAnimation(double nowMs) {
    if (!timelineAnimating_) {
        return;
    }
    const double duration = (std::max)(1.0, timelineAnimDurationMs_);
    const double t = std::clamp((nowMs - timelineAnimStartMs_) / duration, 0.0, 1.0);
    if (t >= 1.0) {
        timelineAnimCur_ = timelineAnimTarget_;
        timelineAnimating_ = false;
    } else {
        const double inv = 1.0 - t;
        const double ease = 1.0 - inv * inv * inv; // Ease-Out Cubic
        const auto lerp = [ease](double a, double b) { return a + (b - a) * ease; };
        timelineAnimCur_.targetApl = lerp(timelineAnimStart_.targetApl, timelineAnimTarget_.targetApl);
        timelineAnimCur_.sunriseMin = lerp(timelineAnimStart_.sunriseMin, timelineAnimTarget_.sunriseMin);
        timelineAnimCur_.noonMin = lerp(timelineAnimStart_.noonMin, timelineAnimTarget_.noonMin);
        timelineAnimCur_.sunsetMin = lerp(timelineAnimStart_.sunsetMin, timelineAnimTarget_.sunsetMin);
        timelineAnimCur_.solarAlpha = lerp(timelineAnimStart_.solarAlpha, timelineAnimTarget_.solarAlpha);
        timelineAnimCur_.nowMin = lerp(timelineAnimStart_.nowMin, timelineAnimTarget_.nowMin);
        for (int i = 0; i < kAutoNdTimeSlotCount; ++i) {
            timelineAnimCur_.timeOffsets[static_cast<size_t>(i)] = lerp(
                timelineAnimStart_.timeOffsets[static_cast<size_t>(i)],
                timelineAnimTarget_.timeOffsets[static_cast<size_t>(i)]
            );
        }
    }
    if (timelineChart_ != nullptr && IsWindow(timelineChart_)) {
        InvalidateRect(timelineChart_, nullptr, FALSE);
    }
}

void SettingsWindow::RefreshTimelineClockIfNeeded() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }
    SYSTEMTIME st{};
    GetLocalTime(&st);
    const int64_t key = MakeClockKey(st);
    if (key == lastTimelineClockKey_) {
        return;
    }
    // 分（または日付）が実際に進んだときだけ差分更新＋滑らか移動を行う
    UpdateTimelineUi();
}

void SettingsWindow::UpdateTimelineUi() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_)) {
        return;
    }

    const int effNow = GetEffectiveAutoNdTargetApl(currentAutoNd_);
    const double curOff = GetCurrentAutoNdTimeOffset(currentAutoNd_);
    const std::wstring offStr = FormatSignedTenthWide(curOff);

    wchar_t headerBuf[160]{};
    if (currentAutoNd_.learnTimeOfDay) {
        std::swprintf(
            headerBuf,
            ARRAYSIZE(headerBuf),
            L"基本光量 %d  ／  許容光量 %d（時間帯補正 %s）",
            currentAutoNd_.targetApl,
            effNow,
            offStr.c_str()
        );
    } else {
        std::swprintf(
            headerBuf,
            ARRAYSIZE(headerBuf),
            L"基本光量 %d  ／  許容光量 %d（時間帯補正 OFF）",
            currentAutoNd_.targetApl,
            currentAutoNd_.targetApl
        );
    }
    SetWindowTextIfChanged(lblTimelineHeader_, headerBuf);
    SetWindowTextIfChanged(
        lblTimelineHint_,
        currentAutoNd_.learnTimeOfDay
            ? L"※ 各ポイントを上下ドラッグで微調整・ダブルクリックで ±0 にリセットできます。"
            : L"※ 時間帯ごとの学習が OFF のため、現在は一定の基本光量（緑）が適用されます。"
    );

    // 日の出・日の入り連動コントロールの差分同期（値が変わった項目だけ更新してチラつきを防止）
    const bool prevSuppress = suppressControlEvents_;
    suppressControlEvents_ = true;
    const SolarTimes todaySolar = GetAutoNdSolarTimesToday(currentAutoNd_);
    double dispLat = kDefaultSolarLatitude;
    double dispLon = kDefaultSolarLongitude;
    ResolveSolarCoordinates(currentAutoNd_.solarPresetIndex, currentAutoNd_.solarLatitude, currentAutoNd_.solarLongitude, dispLat, dispLon);

    SetCheckboxIfChanged(chkTimelineSolar_, currentAutoNd_.seasonalSolarEnabled);
    if (lblTimelineSolarTimes_ != nullptr) {
        wchar_t solarBuf[64]{};
        std::swprintf(
            solarBuf,
            ARRAYSIZE(solarBuf),
            L"日の出 %02d:%02d ／ 日の入 %02d:%02d",
            todaySolar.sunriseMinutes / 60,
            todaySolar.sunriseMinutes % 60,
            todaySolar.sunsetMinutes / 60,
            todaySolar.sunsetMinutes % 60
        );
        SetWindowTextIfChanged(lblTimelineSolarTimes_, solarBuf);
    }
    if (cmbTimelineSolarCity_ != nullptr) {
        SetComboSelIfChanged(cmbTimelineSolarCity_, ClampInt(currentAutoNd_.solarPresetIndex, 0, kSolarPresetCustom));
        EnableWindowIfChanged(cmbTimelineSolarCity_, currentAutoNd_.seasonalSolarEnabled);
    }
    const bool customEditable = currentAutoNd_.seasonalSolarEnabled && (currentAutoNd_.solarPresetIndex == kSolarPresetCustom);
    wchar_t latText[24]{};
    wchar_t lonText[24]{};
    std::swprintf(latText, ARRAYSIZE(latText), L"%.2f", dispLat);
    std::swprintf(lonText, ARRAYSIZE(lonText), L"%.2f", dispLon);
    if (edtTimelineSolarLat_ != nullptr) {
        if (GetFocus() != edtTimelineSolarLat_) {
            SetWindowTextIfChanged(edtTimelineSolarLat_, latText);
        }
        EnableWindowIfChanged(edtTimelineSolarLat_, customEditable);
    }
    if (edtTimelineSolarLon_ != nullptr) {
        if (GetFocus() != edtTimelineSolarLon_) {
            SetWindowTextIfChanged(edtTimelineSolarLon_, lonText);
        }
        EnableWindowIfChanged(edtTimelineSolarLon_, customEditable);
    }
    EnableWindowIfChanged(lblTimelineSolarCity_, currentAutoNd_.seasonalSolarEnabled);
    EnableWindowIfChanged(lblTimelineSolarLat_, customEditable);
    EnableWindowIfChanged(lblTimelineSolarLon_, customEditable);
    suppressControlEvents_ = prevSuppress;

    int maxIdx = 0;
    int minIdx = 0;
    bool hasAnyOffset = false;
    for (int i = 0; i < kAutoNdTimeSlotCount; ++i) {
        const double v = currentAutoNd_.timeOffsets[static_cast<size_t>(i)];
        if (std::fabs(v) >= 0.05) {
            hasAnyOffset = true;
        }
        if (v > currentAutoNd_.timeOffsets[static_cast<size_t>(maxIdx)]) {
            maxIdx = i;
        }
        if (v < currentAutoNd_.timeOffsets[static_cast<size_t>(minIdx)]) {
            minIdx = i;
        }
    }

    wchar_t statsBuf[224]{};
    if (hasAnyOffset) {
        const std::wstring maxOffStr = FormatSignedTenthWide(currentAutoNd_.timeOffsets[static_cast<size_t>(maxIdx)]);
        const std::wstring minOffStr = FormatSignedTenthWide(currentAutoNd_.timeOffsets[static_cast<size_t>(minIdx)]);
        const int maxDispMin = ClampInt(static_cast<int>(std::lround(GetTimelineSlotDisplayMinute(currentAutoNd_, maxIdx))), 0, 1439);
        const int minDispMin = ClampInt(static_cast<int>(std::lround(GetTimelineSlotDisplayMinute(currentAutoNd_, minIdx))), 0, 1439);
        std::swprintf(
            statsBuf,
            ARRAYSIZE(statsBuf),
            L"学習 %d 回 \u2022 時間帯学習: %s  ／  最大 %02d:%02d (%s) ・ 最小 %02d:%02d (%s)",
            currentAutoNd_.learnedCount,
            currentAutoNd_.learnTimeOfDay ? L"有効" : L"無効",
            maxDispMin / 60, maxDispMin % 60, maxOffStr.c_str(),
            minDispMin / 60, minDispMin % 60, minOffStr.c_str()
        );
    } else {
        std::swprintf(
            statsBuf,
            ARRAYSIZE(statsBuf),
            L"学習 %d 回 \u2022 時間帯学習: %s（3 時間ごと 8 区分・時間帯差なし）",
            currentAutoNd_.learnedCount,
            currentAutoNd_.learnTimeOfDay ? L"有効" : L"無効"
        );
    }
    SetWindowTextIfChanged(lblTimelineStats_, statsBuf);

    // ドラッグ中は即時追従、それ以外（連動 ON/OFF・地域切替・リセット・時刻進行）は滑らかアニメで遷移
    SyncTimelineAnimationTarget(timelineDragSlot_ < 0);
}

void SettingsWindow::CommitSolarCoordsFromInputs() {
    if (hwnd_ == nullptr || !IsWindow(hwnd_) || currentAutoNd_.solarPresetIndex != kSolarPresetCustom) {
        return;
    }
    wchar_t latBuf[32]{};
    wchar_t lonBuf[32]{};
    if (edtTimelineSolarLat_ != nullptr) {
        GetWindowTextW(edtTimelineSolarLat_, latBuf, ARRAYSIZE(latBuf));
    }
    if (edtTimelineSolarLon_ != nullptr) {
        GetWindowTextW(edtTimelineSolarLon_, lonBuf, ARRAYSIZE(lonBuf));
    }

    wchar_t* endLat = nullptr;
    const double parsedLat = std::wcstod(latBuf, &endLat);
    if (endLat != latBuf && std::isfinite(parsedLat)) {
        currentAutoNd_.solarLatitude = std::clamp(std::round(parsedLat * 1000.0) / 1000.0, kMinSolarLatitude, kMaxSolarLatitude);
    }
    wchar_t* endLon = nullptr;
    const double parsedLon = std::wcstod(lonBuf, &endLon);
    if (endLon != lonBuf && std::isfinite(parsedLon)) {
        currentAutoNd_.solarLongitude = std::clamp(std::round(parsedLon * 1000.0) / 1000.0, kMinSolarLongitude, kMaxSolarLongitude);
    }

    UpdateTimelineUi();
    UpdateAutoNdTargetDisplay();
    if (callbacks_.onCommitAutoNd) {
        callbacks_.onCommitAutoNd(currentAutoNd_);
    }
}

void SettingsWindow::ExportTimelineProfile() {
    std::wstring path;
    if (!PromptSaveTimelinePath(hwnd_, path)) {
        return;
    }

    std::string json;
    json.reserve(320);
    json += "{\n";
    json += "  \"format\": \"NDGlass.TimelineProfile\",\n";
    json += "  \"version\": 1,\n";
    json += "  \"targetApl\": " + std::to_string(currentAutoNd_.targetApl) + ",\n";
    json += "  \"learnedCount\": " + std::to_string(currentAutoNd_.learnedCount) + ",\n";
    json += std::string("  \"learnTimeOfDay\": ") + (currentAutoNd_.learnTimeOfDay ? "true" : "false") + ",\n";
    json += "  \"timeOffsets\": [";
    for (int i = 0; i < kAutoNdTimeSlotCount; ++i) {
        if (i > 0) {
            json += ", ";
        }
        json += FormatTenthAscii(currentAutoNd_.timeOffsets[static_cast<size_t>(i)]);
    }
    json += "],\n";
    json += std::string("  \"seasonalSolarEnabled\": ") + (currentAutoNd_.seasonalSolarEnabled ? "true" : "false") + ",\n";
    json += "  \"solarPresetIndex\": " + std::to_string(currentAutoNd_.solarPresetIndex) + ",\n";
    {
        char coordBuf[32]{};
        std::snprintf(coordBuf, sizeof(coordBuf), "%.3f", currentAutoNd_.solarLatitude);
        json += std::string("  \"solarLatitude\": ") + coordBuf + ",\n";
        std::snprintf(coordBuf, sizeof(coordBuf), "%.3f", currentAutoNd_.solarLongitude);
        json += std::string("  \"solarLongitude\": ") + coordBuf + "\n";
    }
    json += "}\n";

    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (hFile == INVALID_HANDLE_VALUE) {
        MessageBoxW(hwnd_, L"ファイルの保存に失敗しました。書き込み権限を確認してください。", L"NDGlass", MB_OK | MB_ICONERROR);
        return;
    }

    DWORD written = 0;
    const BOOL ok = WriteFile(hFile, json.data(), static_cast<DWORD>(json.size()), &written, nullptr);
    CloseHandle(hFile);

    if (!ok || written != static_cast<DWORD>(json.size())) {
        MessageBoxW(hwnd_, L"ファイルへの書き込み中にエラーが発生しました。", L"NDGlass", MB_OK | MB_ICONERROR);
        return;
    }

    MessageBoxW(hwnd_, L"タイムラインの学習データをエクスポートしました。", L"NDGlass", MB_OK | MB_ICONINFORMATION);
}

void SettingsWindow::ImportTimelineProfile() {
    std::wstring path;
    if (!PromptOpenTimelinePath(hwnd_, path)) {
        return;
    }

    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (hFile == INVALID_HANDLE_VALUE) {
        MessageBoxW(hwnd_, L"ファイルを開けませんでした。", L"NDGlass", MB_OK | MB_ICONERROR);
        return;
    }

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart <= 0 || fileSize.QuadPart > 65536) {
        CloseHandle(hFile);
        MessageBoxW(hwnd_, L"ファイルサイズが空か、大きすぎます（上限 64KB）。", L"NDGlass", MB_OK | MB_ICONWARNING);
        return;
    }

    std::string raw(static_cast<size_t>(fileSize.QuadPart), '\0');
    DWORD bytesRead = 0;
    const BOOL readOk = ReadFile(hFile, raw.data(), static_cast<DWORD>(raw.size()), &bytesRead, nullptr);
    CloseHandle(hFile);

    if (!readOk || bytesRead == 0) {
        MessageBoxW(hwnd_, L"ファイルの読み込みに失敗しました。", L"NDGlass", MB_OK | MB_ICONERROR);
        return;
    }
    raw.resize(bytesRead);

    AutoNdSettings imported = currentAutoNd_;
    std::wstring errMsg;
    if (!ParseTimelineProfileJson(raw, imported, errMsg)) {
        MessageBoxW(hwnd_, errMsg.c_str(), L"インポートエラー", MB_OK | MB_ICONWARNING);
        return;
    }

    currentAutoNd_ = imported;
    suppressControlEvents_ = true;
    UpdateAutoNdUi();
    UpdateTimelineUi();
    suppressControlEvents_ = false;
    if (callbacks_.onCommitAutoNd) {
        callbacks_.onCommitAutoNd(currentAutoNd_);
    }

    MessageBoxW(hwnd_, L"タイムラインの学習データをインポートしました。", L"NDGlass", MB_OK | MB_ICONINFORMATION);
}

} // namespace ndglass
