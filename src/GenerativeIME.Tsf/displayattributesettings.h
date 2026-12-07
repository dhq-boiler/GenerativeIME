#pragma once

#include <windows.h>
#include <msctf.h>
#include <shlobj.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>

namespace displayattributesettings {

enum class ColorMode
{
    None,     // App default (TF_CT_NONE)
    Fixed,    // Fixed RGB (TF_CT_COLORREF)
    Invert,   // Invert based on app light/dark appearance
    InvertBg  // Invert the resolved background color (255-R, 255-G, 255-B)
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
};

struct DisplayAttributeSet
{
    TF_DISPLAYATTRIBUTE input;
    TF_DISPLAYATTRIBUTE focus;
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

inline DisplayAttributeSet Resolve(const DisplayAttributeSpecSet& spec, bool isDarkApp)
{
    DisplayAttributeSet out{};
    out.input = ResolveSegment(spec.input, isDarkApp);
    out.focus = ResolveSegment(spec.focus, isDarkApp);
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
        spec.focus.underlineColor.mode == ColorMode::Invert;
    const bool isDark = needsAppearance ? DetectActiveAppDarkAppearance() : false;
    return Resolve(spec, isDark);
}

} // namespace displayattributesettings
