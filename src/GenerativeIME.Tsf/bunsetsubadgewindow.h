#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <vector>

struct BunsetsuBadgeItem
{
    int number = 1;           // 1..9
    RECT anchorRect{};        // Screen rect of the bunsetsu range from GetTextExt
    COLORREF bgColor = 0;     // Pill background color
    COLORREF fgColor = 0;     // Number glyph color
    COLORREF borderColor = 0; // Pill border color
    bool focused = false;
    bool highContrastBorder = false;
};

// Lightweight transparent layered overlay that paints compact 1..9 number
// badges directly above each bunsetsu clause during multi-clause conversion.
// Click-through (WS_EX_TRANSPARENT) and never takes focus (WS_EX_NOACTIVATE).
class CBunsetsuBadgeWindow
{
public:
    CBunsetsuBadgeWindow();
    ~CBunsetsuBadgeWindow();

    HRESULT Create();
    void Destroy();
    void ShowBadges(const std::vector<BunsetsuBadgeItem>& items);
    void Hide();
    bool IsVisible() const;

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    ID2D1Factory* m_pD2DFactory = nullptr;
    IDWriteFactory* m_pDWriteFactory = nullptr;
    IDWriteTextFormat* m_pTextFormat = nullptr;
    ID2D1DCRenderTarget* m_pDcRT = nullptr;
    ID2D1SolidColorBrush* m_pBrush = nullptr;
};
