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

struct DisplayAttributeSet
{
    TF_DISPLAYATTRIBUTE input;
    TF_DISPLAYATTRIBUTE focus;
};

inline DisplayAttributeSet Default()
{
    DisplayAttributeSet s{};
    // Other uncommitted composition text: white text on black background.
    s.input = {
        {TF_CT_COLORREF, RGB(255, 255, 255)},
        {TF_CT_COLORREF, RGB(0, 0, 0)},
        TF_LS_NONE,
        FALSE,
        {TF_CT_NONE, 0},
        TF_ATTR_INPUT
    };
    // Active candidate-dialog conversion segment: white text on blue background.
    s.focus = {
        {TF_CT_COLORREF, RGB(255, 255, 255)},
        {TF_CT_COLORREF, RGB(0, 102, 204)},
        TF_LS_NONE,
        FALSE,
        {TF_CT_NONE, 0},
        TF_ATTR_TARGET_CONVERTED
    };
    return s;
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

inline bool ParseColor(std::string_view raw, TF_DA_COLOR& out)
{
    const std::string s = ToLowerAscii(TrimAscii(raw));
    if (s == "none" || s == "default")
    {
        out.type = TF_CT_NONE;
        out.cr = 0;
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
            out.type = TF_CT_COLORREF;
            out.cr = RGB((r1 << 4) | r2, (g1 << 4) | g2, (b1 << 4) | b2);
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

inline DisplayAttributeSet Parse(std::string_view content)
{
    DisplayAttributeSet result = Default();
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

        TF_DISPLAYATTRIBUTE* target = nullptr;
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

        if (field == "text")                 ParseColor(val, target->crText);
        else if (field == "bg")              ParseColor(val, target->crBk);
        else if (field == "underline")       ParseLineStyle(val, target->lsStyle);
        else if (field == "underline_bold")  ParseBool(val, target->fBoldLine);
        else if (field == "underline_color") ParseColor(val, target->crLine);
    }
    return result;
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

inline DisplayAttributeSet LoadFromFile(const std::wstring& path)
{
    if (path.empty()) return Default();
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return Default();
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return Parse(oss.str());
}

inline DisplayAttributeSet LoadCached()
{
    static std::mutex s_mu;
    static bool s_initialized = false;
    static bool s_hadFile = false;
    static FILETIME s_lastWrite{};
    static DWORD s_lastSizeLow = 0;
    static DisplayAttributeSet s_cached = Default();

    const std::wstring path = SettingsFilePath();
    if (path.empty()) return Default();

    WIN32_FILE_ATTRIBUTE_DATA fad{};
    const bool exists = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad) != FALSE;

    std::lock_guard<std::mutex> lock(s_mu);
    if (!exists)
    {
        if (!s_initialized || s_hadFile)
        {
            s_cached = Default();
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
        s_cached = LoadFromFile(path);
        s_lastWrite = fad.ftLastWriteTime;
        s_lastSizeLow = fad.nFileSizeLow;
        s_hadFile = true;
        s_initialized = true;
    }
    return s_cached;
}

} // namespace displayattributesettings
