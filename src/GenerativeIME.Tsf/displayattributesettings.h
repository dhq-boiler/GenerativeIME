#pragma once

#include <windows.h>
#include <msctf.h>
#include <shlobj.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>

namespace displayattributesettings {

constexpr size_t kBunsetsuSlotCount = 6;

enum class ColorMode
{
    None,     // App default (TF_CT_NONE)
    Fixed,    // Fixed RGB (TF_CT_COLORREF)
    Invert,   // Invert based on app light/dark appearance
    InvertBg  // Invert the resolved background color (255-R, 255-G, 255-B)
};

enum class ColorBlindMode
{
    Off,          // Standard saturation rotation
    Cud,          // Color Universal Design (Okabe-Ito palette + alternating underline)
    HighContrast  // Luminance-only contrast + alternating solid/dash underline
};

struct BunsetsuVisualSpec
{
    bool showBadges = true;
    bool tintRotation = true;
    int hueStepDeg = 30; // Degrees added to hue per bunsetsu step (0..180)
    ColorBlindMode colorBlindMode = ColorBlindMode::Off;
};

struct ColorSpec
{
    ColorMode mode = ColorMode::None;
    COLORREF rgb = 0;
};

struct SegmentSpec
{
    ColorSpec text;
    ColorSpec bg;
    TF_DA_LINESTYLE underlineStyle = TF_LS_NONE;
    BOOL underlineBold = FALSE;
    ColorSpec underlineColor;
    TF_DA_ATTR_INFO attr = TF_ATTR_INPUT;
};

struct DisplayAttributeSpecSet
{
    SegmentSpec input;
    SegmentSpec focus;
    BunsetsuVisualSpec bunsetsu;
};

struct DisplayAttributeSet
{
    TF_DISPLAYATTRIBUTE input;
    TF_DISPLAYATTRIBUTE focus;
    TF_DISPLAYATTRIBUTE focusMulti;
    std::array<TF_DISPLAYATTRIBUTE, kBunsetsuSlotCount> slots;
    BunsetsuVisualSpec bunsetsu;
};

inline DisplayAttributeSpecSet DefaultSpec()
{
    DisplayAttributeSpecSet s{};
    // Other uncommitted composition text: white text on black background.
    s.input.text = {ColorMode::Fixed, RGB(255, 255, 255)};
    s.input.bg = {ColorMode::Fixed, RGB(0, 0, 0)};
    s.input.underlineStyle = TF_LS_NONE;
    s.input.underlineBold = FALSE;
    s.input.underlineColor = {ColorMode::None, 0};
    s.input.attr = TF_ATTR_INPUT;

    // Active candidate-dialog conversion segment: white text on blue background.
    s.focus.text = {ColorMode::Fixed, RGB(255, 255, 255)};
    s.focus.bg = {ColorMode::Fixed, RGB(0, 102, 204)};
    s.focus.underlineStyle = TF_LS_NONE;
    s.focus.underlineBold = FALSE;
    s.focus.underlineColor = {ColorMode::None, 0};
    s.focus.attr = TF_ATTR_TARGET_CONVERTED;
    return s;
}

inline TF_DA_COLOR MakeColorRef(COLORREF cr)
{
    TF_DA_COLOR c{};
    c.type = TF_CT_COLORREF;
    c.cr = cr;
    return c;
}

inline TF_DA_COLOR MakeColorNone()
{
    TF_DA_COLOR c{};
    c.type = TF_CT_NONE;
    c.cr = 0;
    return c;
}

inline TF_DA_COLOR ResolveColor(const ColorSpec& spec, bool isDarkApp, bool isBackground)
{
    switch (spec.mode)
    {
    case ColorMode::Fixed:
        return MakeColorRef(spec.rgb);
    case ColorMode::Invert:
        // Light app (white bg, black text) -> inverted: black bg, white text.
        // Dark app  (black bg, white text) -> inverted: white bg, black text.
        if (isBackground)
            return MakeColorRef(isDarkApp ? RGB(255, 255, 255) : RGB(0, 0, 0));
        return MakeColorRef(isDarkApp ? RGB(0, 0, 0) : RGB(255, 255, 255));
    case ColorMode::None:
    default:
        return MakeColorNone();
    }
}

inline TF_DISPLAYATTRIBUTE ResolveSegment(const SegmentSpec& spec, bool isDarkApp)
{
    TF_DISPLAYATTRIBUTE out{};
    out.crBk = ResolveColor(spec.bg, isDarkApp, /*isBackground=*/true);
    if (spec.text.mode == ColorMode::InvertBg)
    {
        const COLORREF baseBg = (out.crBk.type == TF_CT_COLORREF)
            ? out.crBk.cr
            : (isDarkApp ? RGB(0, 0, 0) : RGB(255, 255, 255));
        out.crText = MakeColorRef(
            RGB(255 - GetRValue(baseBg), 255 - GetGValue(baseBg), 255 - GetBValue(baseBg)));
    }
    else
    {
        out.crText = ResolveColor(spec.text, isDarkApp, /*isBackground=*/false);
    }
    out.lsStyle = spec.underlineStyle;
    out.fBoldLine = spec.underlineBold;
    out.crLine = ResolveColor(spec.underlineColor, isDarkApp, /*isBackground=*/false);
    out.bAttr = spec.attr;
    return out;
}

inline void RgbToHsl(COLORREF cr, double& h, double& s, double& l)
{
    const double r = GetRValue(cr) / 255.0;
    const double g = GetGValue(cr) / 255.0;
    const double b = GetBValue(cr) / 255.0;
    const double cMax = (std::max)({r, g, b});
    const double cMin = (std::min)({r, g, b});
    const double delta = cMax - cMin;

    l = (cMax + cMin) * 0.5;
    if (delta < 1e-6)
    {
        h = 0.0;
        s = 0.0;
        return;
    }

    s = delta / (1.0 - std::fabs(2.0 * l - 1.0));
    if (cMax == r)
        h = 60.0 * std::fmod(((g - b) / delta), 6.0);
    else if (cMax == g)
        h = 60.0 * (((b - r) / delta) + 2.0);
    else
        h = 60.0 * (((r - g) / delta) + 4.0);
    if (h < 0.0) h += 360.0;
}

inline COLORREF HslToRgb(double h, double s, double l)
{
    s = std::clamp(s, 0.0, 1.0);
    l = std::clamp(l, 0.0, 1.0);
    h = std::fmod(h, 360.0);
    if (h < 0.0) h += 360.0;

    const double c = (1.0 - std::fabs(2.0 * l - 1.0)) * s;
    const double x = c * (1.0 - std::fabs(std::fmod(h / 60.0, 2.0) - 1.0));
    const double m = l - c * 0.5;

    double r1 = 0, g1 = 0, b1 = 0;
    if (h < 60.0)       { r1 = c; g1 = x; b1 = 0; }
    else if (h < 120.0) { r1 = x; g1 = c; b1 = 0; }
    else if (h < 180.0) { r1 = 0; g1 = c; b1 = x; }
    else if (h < 240.0) { r1 = 0; g1 = x; b1 = c; }
    else if (h < 300.0) { r1 = x; g1 = 0; b1 = c; }
    else                { r1 = c; g1 = 0; b1 = x; }

    auto toByte = [](double v) -> BYTE {
        return static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(v * 255.0)), 0, 255));
    };
    return RGB(toByte(r1 + m), toByte(g1 + m), toByte(b1 + m));
}

inline double RelativeLuminance(COLORREF cr)
{
    auto lin = [](int v) -> double {
        const double c = v / 255.0;
        return (c <= 0.03928) ? (c / 12.92) : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(GetRValue(cr)) + 0.7152 * lin(GetGValue(cr)) + 0.0722 * lin(GetBValue(cr));
}

inline COLORREF BestContrastText(COLORREF bg)
{
    return (RelativeLuminance(bg) > 0.35) ? RGB(17, 24, 39) : RGB(255, 255, 255);
}

// Computes the background color for a non-focused bunsetsu slot (0..kBunsetsuSlotCount-1).
// Adjacent slots rotate hue by `hueStepDeg` degrees per step and alternate saturation
// (or use palette hue/luminance in colorblind-support modes) so clause boundaries
// remain clearly distinguishable.
inline COLORREF ComputeBunsetsuSlotBg(
    COLORREF baseBg,
    bool isDarkApp,
    size_t slotIndex,
    ColorBlindMode mode,
    int hueStepDeg = 30)
{
    const size_t idx = slotIndex % kBunsetsuSlotCount;

    if (mode == ColorBlindMode::Cud)
    {
        // Okabe-Ito inspired Color Universal Design palette (distinguishable under
        // protanopia, deuteranopia, and tritanopia). Dark/light variants maintain
        // strong contrast against white / near-black text respectively.
        static constexpr std::array<COLORREF, kBunsetsuSlotCount> kCudDark = {
            RGB(0x1E, 0x3A, 0x5F), // Deep Blue
            RGB(0x6B, 0x3E, 0x00), // Burnt Orange
            RGB(0x0F, 0x4C, 0x5C), // Teal
            RGB(0x5C, 0x27, 0x51), // Reddish Purple
            RGB(0x5A, 0x4A, 0x00), // Ochre / Yellow-Brown
            RGB(0x28, 0x4B, 0x73), // Sky Slate Blue
        };
        static constexpr std::array<COLORREF, kBunsetsuSlotCount> kCudLight = {
            RGB(0xD6, 0xE9, 0xFA), // Soft Blue
            RGB(0xFC, 0xE1, 0xB6), // Soft Orange
            RGB(0xC7, 0xEC, 0xEF), // Soft Teal
            RGB(0xF2, 0xD5, 0xEB), // Soft Reddish Purple
            RGB(0xFA, 0xEE, 0xAE), // Soft Yellow
            RGB(0xCE, 0xE0, 0xFA), // Soft Sky Blue
        };
        return isDarkApp ? kCudDark[idx] : kCudLight[idx];
    }

    if (mode == ColorBlindMode::HighContrast)
    {
        // Pure luminance alternation (hue-independent) for severe color vision
        // deficiency or low-vision users. Paired with alternating solid/dash underline.
        static constexpr std::array<COLORREF, kBunsetsuSlotCount> kHcDark = {
            RGB(0x14, 0x14, 0x14),
            RGB(0x3F, 0x3F, 0x46),
            RGB(0x14, 0x14, 0x14),
            RGB(0x3F, 0x3F, 0x46),
            RGB(0x14, 0x14, 0x14),
            RGB(0x3F, 0x3F, 0x46),
        };
        static constexpr std::array<COLORREF, kBunsetsuSlotCount> kHcLight = {
            RGB(0xE5, 0xE7, 0xEB),
            RGB(0xBD, 0xC5, 0xD1),
            RGB(0xE5, 0xE7, 0xEB),
            RGB(0xBD, 0xC5, 0xD1),
            RGB(0xE5, 0xE7, 0xEB),
            RGB(0xBD, 0xC5, 0xD1),
        };
        return isDarkApp ? kHcDark[idx] : kHcLight[idx];
    }

    // Standard hue + saturation rotation around baseBg.
    // Interleaved saturation levels ensure adjacent clauses still differ even when hueStepDeg == 0.
    static constexpr std::array<double, kBunsetsuSlotCount> kSatLevels = {
        0.26, 0.48, 0.32, 0.56, 0.28, 0.50
    };
    static constexpr std::array<double, kBunsetsuSlotCount> kLightOffsets = {
        0.00, 0.05, 0.02, 0.07, 0.03, 0.06
    };

    const double clampedHueStep = static_cast<double>(std::clamp(hueStepDeg, 0, 180));
    double h = 0.0, s = 0.0, l = 0.0;
    RgbToHsl(baseBg, h, s, l);

    // If baseBg is achromatic (black/white/gray), seed a calm slate-blue hue (215 deg)
    // and rotate hue + saturation per slot so every clause tint is visibly distinct.
    if (s < 0.06)
    {
        const double targetH = std::fmod(215.0 + static_cast<double>(idx) * clampedHueStep, 360.0);
        const double targetS = kSatLevels[idx];
        double targetL = l;
        if (l < 0.14)
        {
            // Near-black base: lift luminance into a rich dark tint so hue is legible.
            targetL = 0.17 + kLightOffsets[idx] * 1.1;
        }
        else if (l > 0.88)
        {
            // Near-white base: lower luminance into a soft pastel tint.
            targetL = 0.89 - kLightOffsets[idx] * 1.1;
        }
        else
        {
            targetL = std::clamp(l + ((idx % 2 == 0) ? -0.03 : 0.05), 0.15, 0.90);
        }
        return HslToRgb(targetH, targetS, targetL);
    }

    // Chromatic base: rotate hue by `hueStepDeg` per slot and alternate saturation.
    const double targetH = std::fmod(h + static_cast<double>(idx) * clampedHueStep, 360.0);
    const double satDelta = (kSatLevels[idx] - 0.36) * 0.85;
    const double targetS = std::clamp(s + satDelta, 0.14, 0.95);
    const double lDir = (l < 0.5) ? 1.0 : -1.0;
    const double targetL = std::clamp(l + lDir * kLightOffsets[idx], 0.12, 0.92);
    return HslToRgb(targetH, targetS, targetL);
}

// Computes a crisp underline color matching the bunsetsu slot's rotated hue.
// Chromium/Electron TSF hosts ignore TF_DISPLAYATTRIBUTE::crBk and render only
// underline style/color + text color, so setting crLine ensures clause color
// differentiation works in Chrome as well as Win32/WPF hosts.
inline COLORREF ComputeBunsetsuLineColor(
    COLORREF baseBg,
    bool isDarkApp,
    size_t slotIndex,
    ColorBlindMode mode,
    int hueStepDeg = 30)
{
    const size_t idx = slotIndex % kBunsetsuSlotCount;

    if (mode == ColorBlindMode::Cud)
    {
        // High-visibility Okabe-Ito underline accents for dark/light backgrounds.
        static constexpr std::array<COLORREF, kBunsetsuSlotCount> kCudLineDark = {
            RGB(0x56, 0xB4, 0xE9), // Sky Blue
            RGB(0xE6, 0x9F, 0x00), // Orange
            RGB(0x00, 0xC4, 0x9A), // Bluish Green
            RGB(0xCC, 0x79, 0xA7), // Reddish Purple
            RGB(0xF0, 0xE4, 0x42), // Yellow
            RGB(0x74, 0xA9, 0xFF), // Bright Blue
        };
        static constexpr std::array<COLORREF, kBunsetsuSlotCount> kCudLineLight = {
            RGB(0x00, 0x72, 0xB2), // Blue
            RGB(0xD5, 0x5E, 0x00), // Vermillion/Orange
            RGB(0x00, 0x7A, 0x5E), // Bluish Green
            RGB(0x9E, 0x3D, 0x75), // Reddish Purple
            RGB(0x9A, 0x7B, 0x00), // Dark Ochre
            RGB(0x2B, 0x5C, 0x9E), // Slate Blue
        };
        return isDarkApp ? kCudLineDark[idx] : kCudLineLight[idx];
    }

    if (mode == ColorBlindMode::HighContrast)
    {
        return isDarkApp ? RGB(0xFF, 0xFF, 0xFF) : RGB(0x11, 0x18, 0x27);
    }

    const double clampedHueStep = static_cast<double>(std::clamp(hueStepDeg, 0, 180));
    double h = 0.0, s = 0.0, l = 0.0;
    RgbToHsl(baseBg, h, s, l);
    const double baseH = (s < 0.06) ? 215.0 : h;
    const double targetH = std::fmod(baseH + static_cast<double>(idx) * clampedHueStep, 360.0);

    // Keep saturation high and luminance tuned for crisp 1-2px underline legibility
    // on both light and dark host backgrounds.
    static constexpr std::array<double, kBunsetsuSlotCount> kLineSat = {
        0.74, 0.88, 0.78, 0.92, 0.72, 0.86
    };
    const double targetL = isDarkApp
        ? ((idx % 2 == 0) ? 0.64 : 0.72)
        : ((idx % 2 == 0) ? 0.38 : 0.46);
    return HslToRgb(targetH, kLineSat[idx], targetL);
}

inline TF_DISPLAYATTRIBUTE ResolveBunsetsuFocus(const DisplayAttributeSpecSet& spec, bool isDarkApp)
{
    if (spec.bunsetsu.colorBlindMode == ColorBlindMode::Cud)
    {
        TF_DISPLAYATTRIBUTE out{};
        out.crBk = MakeColorRef(RGB(0x00, 0x5A, 0xB5));
        out.crText = MakeColorRef(RGB(0xFF, 0xFF, 0xFF));
        out.lsStyle = TF_LS_SOLID;
        out.fBoldLine = TRUE;
        out.crLine = MakeColorRef(RGB(0xFF, 0xD1, 0x66));
        out.bAttr = TF_ATTR_TARGET_CONVERTED;
        return out;
    }
    if (spec.bunsetsu.colorBlindMode == ColorBlindMode::HighContrast)
    {
        TF_DISPLAYATTRIBUTE out{};
        out.crBk = MakeColorRef(RGB(0xFF, 0xD6, 0x00));
        out.crText = MakeColorRef(RGB(0x00, 0x00, 0x00));
        out.lsStyle = TF_LS_SOLID;
        out.fBoldLine = TRUE;
        out.crLine = MakeColorRef(RGB(0x00, 0x00, 0x00));
        out.bAttr = TF_ATTR_TARGET_CONVERTED;
        return out;
    }
    return ResolveSegment(spec.focus, isDarkApp);
}

inline TF_DISPLAYATTRIBUTE ResolveBunsetsuFocusMulti(const DisplayAttributeSpecSet& spec, bool isDarkApp)
{
    TF_DISPLAYATTRIBUTE out = ResolveBunsetsuFocus(spec, isDarkApp);
    if (spec.bunsetsu.colorBlindMode != ColorBlindMode::Off)
        return out;

    // Ensure the active clause has a bold colored underline so Chromium/Electron
    // hosts (which ignore crBk) clearly distinguish the focused bunsetsu.
    if (out.lsStyle == TF_LS_NONE)
        out.lsStyle = TF_LS_SOLID;
    out.fBoldLine = TRUE;
    if (out.crLine.type == TF_CT_NONE)
    {
        COLORREF lineColor = (out.crBk.type == TF_CT_COLORREF)
            ? out.crBk.cr
            : RGB(0x00, 0x66, 0xCC);
        if (isDarkApp && RelativeLuminance(lineColor) < 0.25)
        {
            double h = 0.0, s = 0.0, l = 0.0;
            RgbToHsl(lineColor, h, s, l);
            lineColor = HslToRgb(s < 0.06 ? 210.0 : h, (std::max)(s, 0.80), 0.65);
        }
        out.crLine = MakeColorRef(lineColor);
    }
    return out;
}

inline TF_DISPLAYATTRIBUTE ResolveBunsetsuSlot(
    const DisplayAttributeSpecSet& spec,
    bool isDarkApp,
    size_t slotIndex)
{
    TF_DISPLAYATTRIBUTE base = ResolveSegment(spec.input, isDarkApp);
    const bool useRotation = spec.bunsetsu.tintRotation || spec.bunsetsu.colorBlindMode != ColorBlindMode::Off;
    if (!useRotation)
        return base;

    const COLORREF baseBg = (base.crBk.type == TF_CT_COLORREF)
        ? base.crBk.cr
        : (isDarkApp ? RGB(0x1E, 0x1E, 0x1E) : RGB(0xF3, 0xF4, 0xF6));
    const COLORREF slotBg = ComputeBunsetsuSlotBg(
        baseBg, isDarkApp, slotIndex, spec.bunsetsu.colorBlindMode, spec.bunsetsu.hueStepDeg);
    const COLORREF lineColor = ComputeBunsetsuLineColor(
        baseBg, isDarkApp, slotIndex, spec.bunsetsu.colorBlindMode, spec.bunsetsu.hueStepDeg);

    TF_DISPLAYATTRIBUTE out = base;
    out.crBk = MakeColorRef(slotBg);

    if (spec.bunsetsu.colorBlindMode != ColorBlindMode::Off)
    {
        const COLORREF fg = BestContrastText(slotBg);
        out.crText = MakeColorRef(fg);
        // Non-color boundary cue: alternate solid and dotted/dashed underline.
        out.lsStyle = (slotIndex % 2 == 0)
            ? TF_LS_SOLID
            : (spec.bunsetsu.colorBlindMode == ColorBlindMode::HighContrast ? TF_LS_DASH : TF_LS_DOT);
        out.fBoldLine = (spec.bunsetsu.colorBlindMode == ColorBlindMode::HighContrast) ? TRUE : FALSE;
        out.crLine = MakeColorRef(lineColor);
    }
    else
    {
        if (spec.input.text.mode == ColorMode::InvertBg)
        {
            out.crText = MakeColorRef(
                RGB(255 - GetRValue(slotBg), 255 - GetGValue(slotBg), 255 - GetBValue(slotBg)));
        }
        else if (spec.input.text.mode == ColorMode::None)
        {
            out.crText = MakeColorRef(BestContrastText(slotBg));
        }

        // Always attach a rotated-hue underline so Chromium/Electron hosts
        // (which ignore crBk) still visually separate every bunsetsu.
        if (out.lsStyle == TF_LS_NONE)
            out.lsStyle = TF_LS_SOLID;
        out.fBoldLine = FALSE;
        out.crLine = MakeColorRef(lineColor);
    }

    return out;
}

inline DisplayAttributeSet Resolve(const DisplayAttributeSpecSet& spec, bool isDarkApp)
{
    DisplayAttributeSet out{};
    out.input = ResolveSegment(spec.input, isDarkApp);
    out.focus = ResolveBunsetsuFocus(spec, isDarkApp);
    out.focusMulti = ResolveBunsetsuFocusMulti(spec, isDarkApp);
    for (size_t i = 0; i < kBunsetsuSlotCount; ++i)
        out.slots[i] = ResolveBunsetsuSlot(spec, isDarkApp, i);
    out.bunsetsu = spec.bunsetsu;
    return out;
}

inline DisplayAttributeSet Default()
{
    return Resolve(DefaultSpec(), /*isDarkApp=*/false);
}

inline bool DetectActiveAppDarkAppearance()
{
    // 1. Query the foreground top-level window's DWM dark mode attribute.
    using DwmGetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, PVOID, DWORD);
    static DwmGetWindowAttributeFn s_dwmGet = []() -> DwmGetWindowAttributeFn {
        HMODULE hDwm = LoadLibraryW(L"dwmapi.dll");
        return hDwm ? reinterpret_cast<DwmGetWindowAttributeFn>(GetProcAddress(hDwm, "DwmGetWindowAttribute")) : nullptr;
    }();

    if (s_dwmGet)
    {
        HWND hwnd = GetForegroundWindow();
        if (hwnd)
        {
            HWND root = GetAncestor(hwnd, GA_ROOT);
            if (root) hwnd = root;
            BOOL dark = FALSE;
            // 20 = DWMWA_USE_IMMERSIVE_DARK_MODE (Win10 20H1+/Win11), 19 = pre-20H1.
            if (SUCCEEDED(s_dwmGet(hwnd, 20, &dark, sizeof(dark))) && dark)
                return true;
            if (SUCCEEDED(s_dwmGet(hwnd, 19, &dark, sizeof(dark))) && dark)
                return true;
        }
    }

    // 2. Fallback: Windows user preference for app theme (0 = Dark, 1 = Light).
    DWORD appsUseLight = 1;
    DWORD size = sizeof(appsUseLight);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD,
            nullptr,
            &appsUseLight,
            &size) == ERROR_SUCCESS)
    {
        return appsUseLight == 0;
    }
    return false;
}

inline std::string TrimAscii(std::string_view sv)
{
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start]))) ++start;
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) --end;
    return std::string(sv.substr(start, end - start));
}

inline std::string ToLowerAscii(std::string s)
{
    for (char& ch : s)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

inline bool ParseColorSpec(std::string_view raw, ColorSpec& out)
{
    const std::string s = ToLowerAscii(TrimAscii(raw));
    if (s == "none" || s == "default")
    {
        out.mode = ColorMode::None;
        out.rgb = 0;
        return true;
    }
    if (s == "invert" || s == "inverted")
    {
        out.mode = ColorMode::Invert;
        out.rgb = 0;
        return true;
    }
    if (s == "invert_bg" || s == "invertbg")
    {
        out.mode = ColorMode::InvertBg;
        out.rgb = 0;
        return true;
    }
    if (s.size() == 7 && s[0] == '#')
    {
        auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            return -1;
        };
        int r1 = hex(s[1]), r2 = hex(s[2]);
        int g1 = hex(s[3]), g2 = hex(s[4]);
        int b1 = hex(s[5]), b2 = hex(s[6]);
        if (r1 >= 0 && r2 >= 0 && g1 >= 0 && g2 >= 0 && b1 >= 0 && b2 >= 0)
        {
            out.mode = ColorMode::Fixed;
            out.rgb = RGB((r1 << 4) | r2, (g1 << 4) | g2, (b1 << 4) | b2);
            return true;
        }
    }
    return false;
}

inline bool ParseLineStyle(std::string_view raw, TF_DA_LINESTYLE& out)
{
    const std::string s = ToLowerAscii(TrimAscii(raw));
    if (s == "none")     { out = TF_LS_NONE;     return true; }
    if (s == "solid")    { out = TF_LS_SOLID;    return true; }
    if (s == "dot")      { out = TF_LS_DOT;      return true; }
    if (s == "dash")     { out = TF_LS_DASH;     return true; }
    if (s == "squiggle") { out = TF_LS_SQUIGGLE; return true; }
    return false;
}

inline bool ParseBool(std::string_view raw, BOOL& out)
{
    const std::string s = ToLowerAscii(TrimAscii(raw));
    if (s == "true" || s == "1" || s == "yes")  { out = TRUE;  return true; }
    if (s == "false" || s == "0" || s == "no")  { out = FALSE; return true; }
    return false;
}

inline bool ParseColorBlindMode(std::string_view raw, ColorBlindMode& out)
{
    const std::string s = ToLowerAscii(TrimAscii(raw));
    if (s == "off" || s == "none" || s == "default")
    {
        out = ColorBlindMode::Off;
        return true;
    }
    if (s == "cud" || s == "okabe_ito" || s == "colorblind" || s == "on")
    {
        out = ColorBlindMode::Cud;
        return true;
    }
    if (s == "high_contrast" || s == "highcontrast" || s == "hc" || s == "monochrome")
    {
        out = ColorBlindMode::HighContrast;
        return true;
    }
    return false;
}

inline DisplayAttributeSpecSet ParseSpec(std::string_view content)
{
    DisplayAttributeSpecSet result = DefaultSpec();
    // Strip UTF-8 BOM if present.
    if (content.size() >= 3 &&
        static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF)
    {
        content.remove_prefix(3);
    }

    size_t pos = 0;
    while (pos < content.size())
    {
        size_t nl = content.find('\n', pos);
        std::string_view line = (nl == std::string_view::npos)
            ? content.substr(pos)
            : content.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? content.size() : nl + 1;

        const std::string trimmed = TrimAscii(line);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';')
            continue;
        const size_t eq = trimmed.find('=');
        if (eq == std::string::npos)
            continue;

        const std::string key = ToLowerAscii(TrimAscii(std::string_view(trimmed).substr(0, eq)));
        const std::string_view val = std::string_view(trimmed).substr(eq + 1);

        if (key.rfind("bunsetsu.", 0) == 0)
        {
            const std::string field = key.substr(9);
            if (field == "badges")
            {
                BOOL b = TRUE;
                if (ParseBool(val, b)) result.bunsetsu.showBadges = (b != FALSE);
            }
            else if (field == "tint_rotation")
            {
                BOOL b = TRUE;
                if (ParseBool(val, b)) result.bunsetsu.tintRotation = (b != FALSE);
            }
            else if (field == "hue_step")
            {
                const std::string s = TrimAscii(val);
                if (!s.empty())
                {
                    char* endPtr = nullptr;
                    const long parsed = std::strtol(s.c_str(), &endPtr, 10);
                    if (endPtr && *endPtr == '\0')
                        result.bunsetsu.hueStepDeg = std::clamp(static_cast<int>(parsed), 0, 180);
                }
            }
            else if (field == "colorblind_mode")
            {
                ParseColorBlindMode(val, result.bunsetsu.colorBlindMode);
            }
            continue;
        }

        SegmentSpec* target = nullptr;
        std::string field;
        if (key.rfind("focus.", 0) == 0)
        {
            target = &result.focus;
            field = key.substr(6);
        }
        else if (key.rfind("input.", 0) == 0)
        {
            target = &result.input;
            field = key.substr(6);
        }
        else
        {
            continue;
        }

        if (field == "text")                 ParseColorSpec(val, target->text);
        else if (field == "bg")              ParseColorSpec(val, target->bg);
        else if (field == "underline")       ParseLineStyle(val, target->underlineStyle);
        else if (field == "underline_bold")  ParseBool(val, target->underlineBold);
        else if (field == "underline_color") ParseColorSpec(val, target->underlineColor);
    }
    return result;
}

inline DisplayAttributeSet Parse(std::string_view content, bool isDarkApp = false)
{
    return Resolve(ParseSpec(content), isDarkApp);
}

inline std::wstring SettingsFilePath()
{
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)) || !appData)
        return {};
    std::wstring path(appData);
    CoTaskMemFree(appData);
    path += L"\\GenerativeIME\\display-attributes.ini";
    return path;
}

inline DisplayAttributeSpecSet LoadSpecFromFile(const std::wstring& path)
{
    if (path.empty()) return DefaultSpec();
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return DefaultSpec();
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return ParseSpec(oss.str());
}

inline DisplayAttributeSpecSet LoadCachedSpec()
{
    static std::mutex s_mu;
    static bool s_initialized = false;
    static bool s_hadFile = false;
    static FILETIME s_lastWrite{};
    static DWORD s_lastSizeLow = 0;
    static DisplayAttributeSpecSet s_cached = DefaultSpec();

    const std::wstring path = SettingsFilePath();
    if (path.empty()) return DefaultSpec();

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    const bool exists = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) != FALSE;

    std::lock_guard<std::mutex> lock(s_mu);
    if (!exists)
    {
        if (!s_initialized || s_hadFile)
        {
            s_cached = DefaultSpec();
            s_hadFile = false;
            s_initialized = true;
        }
        return s_cached;
    }

    if (!s_initialized || !s_hadFile ||
        fad.ftLastWriteTime.dwLowDateTime != s_lastWrite.dwLowDateTime ||
        fad.ftLastWriteTime.dwHighDateTime != s_lastWrite.dwHighDateTime ||
        fad.nFileSizeLow != s_lastSizeLow)
    {
        s_cached = LoadSpecFromFile(path);
        s_lastWrite = fad.ftLastWriteTime;
        s_lastSizeLow = fad.nFileSizeLow;
        s_hadFile = true;
        s_initialized = true;
    }
    return s_cached;
}

inline DisplayAttributeSet LoadCached()
{
    const DisplayAttributeSpecSet spec = LoadCachedSpec();
    const bool needsAppearance =
        spec.input.text.mode == ColorMode::Invert ||
        spec.input.text.mode == ColorMode::InvertBg ||
        spec.input.bg.mode == ColorMode::Invert ||
        spec.input.underlineColor.mode == ColorMode::Invert ||
        spec.focus.text.mode == ColorMode::Invert ||
        spec.focus.text.mode == ColorMode::InvertBg ||
        spec.focus.bg.mode == ColorMode::Invert ||
        spec.focus.underlineColor.mode == ColorMode::Invert ||
        spec.bunsetsu.tintRotation ||
        spec.bunsetsu.colorBlindMode != ColorBlindMode::Off;
    const bool isDark = needsAppearance ? DetectActiveAppDarkAppearance() : false;
    return Resolve(spec, isDark);
}

} // namespace displayattributesettings
