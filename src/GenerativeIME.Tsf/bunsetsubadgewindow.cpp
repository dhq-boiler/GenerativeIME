#include "bunsetsubadgewindow.h"
#include "globals.h"
#include <algorithm>
#include <cmath>
#include <string>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace
{
    constexpr wchar_t kBadgeWndClass[] = L"GenerativeIME_BunsetsuBadgeWnd_v1";
    constexpr int kBadgeWidth = 18;
    constexpr int kBadgeHeight = 16;
    constexpr int kBadgeGapY = 2;
    constexpr int kBadgeMinGapX = 2;
    constexpr int kCanvasPad = 2;
    constexpr float kBadgeFontSize = 11.0f;
    constexpr wchar_t kBadgeFontName[] = L"Segoe UI";

    D2D1_COLOR_F ToColorF(COLORREF c, float alpha = 1.0f)
    {
        return D2D1::ColorF(GetRValue(c) / 255.0f,
                            GetGValue(c) / 255.0f,
                            GetBValue(c) / 255.0f,
                            alpha);
    }

    struct PlacedBadge
    {
        BunsetsuBadgeItem item;
        RECT rect{};
    };
}

CBunsetsuBadgeWindow::CBunsetsuBadgeWindow() = default;

CBunsetsuBadgeWindow::~CBunsetsuBadgeWindow()
{
    Destroy();
}

HRESULT CBunsetsuBadgeWindow::Create()
{
    if (m_hwnd) return S_OK;

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = g_hInst;
    wc.lpszClassName = kBadgeWndClass;
    RegisterClassExW(&wc);

    m_hwnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        kBadgeWndClass,
        nullptr,
        WS_POPUP,
        0, 0, 1, 1,
        nullptr, nullptr, g_hInst, this);
    if (!m_hwnd) return HRESULT_FROM_WIN32(GetLastError());

    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &m_pD2DFactory);
    if (SUCCEEDED(hr))
    {
        hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(&m_pDWriteFactory));
    }
    if (SUCCEEDED(hr))
    {
        hr = m_pDWriteFactory->CreateTextFormat(
            kBadgeFontName,
            nullptr,
            DWRITE_FONT_WEIGHT_BOLD,
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            kBadgeFontSize,
            L"en-us",
            &m_pTextFormat);
    }
    if (SUCCEEDED(hr))
    {
        m_pTextFormat->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_pTextFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_pTextFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        hr = m_pD2DFactory->CreateDCRenderTarget(&props, &m_pDcRT);
    }
    if (SUCCEEDED(hr) && m_pDcRT)
    {
        hr = m_pDcRT->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &m_pBrush);
    }
    return hr;
}

void CBunsetsuBadgeWindow::Destroy()
{
    if (m_pBrush) { m_pBrush->Release(); m_pBrush = nullptr; }
    if (m_pDcRT) { m_pDcRT->Release(); m_pDcRT = nullptr; }
    if (m_pTextFormat) { m_pTextFormat->Release(); m_pTextFormat = nullptr; }
    if (m_pDWriteFactory) { m_pDWriteFactory->Release(); m_pDWriteFactory = nullptr; }
    if (m_pD2DFactory) { m_pD2DFactory->Release(); m_pD2DFactory = nullptr; }
    if (m_hwnd)
    {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

void CBunsetsuBadgeWindow::Hide()
{
    if (m_hwnd && IsWindowVisible(m_hwnd))
        ShowWindow(m_hwnd, SW_HIDE);
}

bool CBunsetsuBadgeWindow::IsVisible() const
{
    return m_hwnd && IsWindowVisible(m_hwnd);
}

LRESULT CALLBACK CBunsetsuBadgeWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_MOUSEACTIVATE)
        return MA_NOACTIVATE;
    if (msg == WM_NCHITTEST)
        return HTTRANSPARENT;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void CBunsetsuBadgeWindow::ShowBadges(const std::vector<BunsetsuBadgeItem>& items)
{
    if (!m_hwnd || !m_pDcRT || !m_pBrush || !m_pTextFormat || items.empty())
    {
        Hide();
        return;
    }

    std::vector<PlacedBadge> placed;
    placed.reserve(items.size());

    for (const auto& item : items)
    {
        if (item.number < 1 || item.number > 9)
            continue;
        const RECT& a = item.anchorRect;
        if (a.left == 0 && a.top == 0 && a.right == 0 && a.bottom == 0)
            continue;

        POINT anchorPt{a.left, a.top};
        MONITORINFO mi = {sizeof(mi)};
        RECT work = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        if (HMONITOR hMon = MonitorFromPoint(anchorPt, MONITOR_DEFAULTTONEAREST))
        {
            if (GetMonitorInfoW(hMon, &mi))
                work = mi.rcWork;
        }

        int x = a.left;
        int y = a.top - kBadgeHeight - kBadgeGapY;
        if (y < work.top)
            y = work.top;

        // Avoid horizontal collision with the previous badge on the same visual line.
        if (!placed.empty())
        {
            const RECT& prev = placed.back().rect;
            if (std::abs(y - prev.top) < kBadgeHeight && x < prev.right + kBadgeMinGapX)
                x = prev.right + kBadgeMinGapX;
        }

        if (x + kBadgeWidth > work.right)
            x = work.right - kBadgeWidth;
        if (x < work.left)
            x = work.left;

        PlacedBadge pb{};
        pb.item = item;
        pb.rect = {x, y, x + kBadgeWidth, y + kBadgeHeight};
        placed.push_back(pb);
    }

    if (placed.empty())
    {
        Hide();
        return;
    }

    int minX = placed[0].rect.left;
    int minY = placed[0].rect.top;
    int maxX = placed[0].rect.right;
    int maxY = placed[0].rect.bottom;
    for (const auto& pb : placed)
    {
        minX = (std::min)(minX, static_cast<int>(pb.rect.left));
        minY = (std::min)(minY, static_cast<int>(pb.rect.top));
        maxX = (std::max)(maxX, static_cast<int>(pb.rect.right));
        maxY = (std::max)(maxY, static_cast<int>(pb.rect.bottom));
    }

    const int originX = minX - kCanvasPad;
    const int originY = minY - kCanvasPad;
    const int width = (maxX - minX) + kCanvasPad * 2;
    const int height = (maxY - minY) + kCanvasPad * 2;
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096)
    {
        Hide();
        return;
    }

    HDC hdcScreen = GetDC(nullptr);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height; // top-down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP hBmp = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!hBmp)
    {
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        Hide();
        return;
    }

    HGDIOBJ oldBmp = SelectObject(hdcMem, hBmp);
    RECT bindRect = {0, 0, width, height};
    if (SUCCEEDED(m_pDcRT->BindDC(hdcMem, &bindRect)))
    {
        m_pDcRT->BeginDraw();
        m_pDcRT->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

        for (const auto& pb : placed)
        {
            const float left = static_cast<float>(pb.rect.left - originX);
            const float top = static_cast<float>(pb.rect.top - originY);
            const float right = static_cast<float>(pb.rect.right - originX);
            const float bottom = static_cast<float>(pb.rect.bottom - originY);

            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
                D2D1::RectF(left + 0.5f, top + 0.5f, right - 0.5f, bottom - 0.5f),
                4.0f, 4.0f);

            const float bgAlpha = pb.item.focused ? 0.96f : 0.90f;
            m_pBrush->SetColor(ToColorF(pb.item.bgColor, bgAlpha));
            m_pDcRT->FillRoundedRectangle(rr, m_pBrush);

            const float strokeWidth = (pb.item.focused || pb.item.highContrastBorder) ? 1.5f : 1.0f;
            m_pBrush->SetColor(ToColorF(pb.item.borderColor, 0.95f));
            m_pDcRT->DrawRoundedRectangle(rr, m_pBrush, strokeWidth);

            wchar_t digit[2] = {static_cast<wchar_t>(L'0' + pb.item.number), L'\0'};
            m_pBrush->SetColor(ToColorF(pb.item.fgColor, 1.0f));
            m_pDcRT->DrawTextW(
                digit, 1,
                m_pTextFormat,
                D2D1::RectF(left, top - 0.5f, right, bottom),
                m_pBrush);
        }

        m_pDcRT->EndDraw();
    }

    POINT ptDst = {originX, originY};
    SIZE szWnd = {width, height};
    POINT ptSrc = {0, 0};
    BLENDFUNCTION bf{};
    bf.BlendOp = AC_SRC_OVER;
    bf.BlendFlags = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    SetWindowPos(m_hwnd, HWND_TOPMOST, originX, originY, width, height,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    UpdateLayeredWindow(m_hwnd, hdcScreen, &ptDst, &szWnd, hdcMem, &ptSrc, 0, &bf, ULW_ALPHA);

    SelectObject(hdcMem, oldBmp);
    DeleteObject(hBmp);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);
}
