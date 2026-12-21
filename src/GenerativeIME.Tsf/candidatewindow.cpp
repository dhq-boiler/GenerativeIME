#include "candidatewindow.h"
#include "emojitext.h"
#include "globals.h"
#include <algorithm>
#include <cstdint>
#include <iterator>
#include <numeric>

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

namespace
{
    struct KanjiInfo
    {
        char32_t codepoint;
        unsigned char strokes;
        unsigned char difficulty;
    };

    constexpr KanjiInfo kKanjiInfo[] = {
#include "kanjistrokes.inc"
    };

    bool GetKanjiRank(const std::wstring& word, unsigned char& difficulty, uint64_t& total)
    {
        difficulty = 0;
        total = 0;
        for (size_t i = 0; i < word.size(); ++i)
        {
            char32_t cp = word[i];
            if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < word.size())
            {
                const char32_t low = word[i + 1];
                if (low < 0xDC00 || low > 0xDFFF) return false;
                cp = 0x10000 + ((cp - 0xD800) << 10) + low - 0xDC00;
                ++i;
            }
            const auto end = std::end(kKanjiInfo);
            auto found = std::lower_bound(std::begin(kKanjiInfo), end, cp,
                [](const KanjiInfo& entry, char32_t key) { return entry.codepoint < key; });
            if (found == end || found->codepoint != cp) return false;
            difficulty = (std::max)(difficulty, found->difficulty);
            total += found->strokes;
        }
        return total != 0;
    }

    std::vector<int> BuildDisplayOrder(const std::vector<std::wstring>& candidates)
    {
        struct RankedCandidate { int index; unsigned char difficulty; uint64_t strokes; };
        std::vector<RankedCandidate> ranked;
        std::vector<int> kanjiSlots;
        std::vector<int> order(candidates.size());
        std::iota(order.begin(), order.end(), 0);
        // 先頭を並べ替えると、学習や文脈で選ばれた候補が別ページに移ってしまう。
        for (int i = 1; i < static_cast<int>(order.size()); ++i)
        {
            RankedCandidate candidate{i};
            if (!GetKanjiRank(candidates[i], candidate.difficulty, candidate.strokes)) continue;
            ranked.push_back(candidate);
            kanjiSlots.push_back(i);
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](const auto& left, const auto& right)
        {
            if (left.difficulty != right.difficulty) return left.difficulty < right.difficulty;
            return left.strokes < right.strokes;
        });
        for (size_t i = 0; i < ranked.size(); ++i)
            order[kanjiSlots[i]] = ranked[i].index;
        return order;
    }

    constexpr wchar_t kWndClass[] = L"GenerativeIME_CandWnd_v2"; // bump on class style change
    constexpr int kPaddingX = 12;
    constexpr int kPaddingY = 6;
    constexpr int kMinWidth = 160;
    constexpr int kCornerRadius = 6;

    constexpr float kFontSize = 18.0f; // DIP == px (RT pinned to 96 DPI)
    constexpr wchar_t kFontName[] = L"Yu Gothic UI"; // readable Japanese, Win10+ stock

    // Right-edge type annotation for emoji rows. Small + gray so it reads
    // as metadata, not as part of the candidate.
    constexpr float kAnnotFontSize = 11.0f;
    constexpr wchar_t kEmojiAnnot[] = L"(emoji)";
    constexpr int kAnnotGap = 10; // min space between candidate and annotation

    // MS-IME-ish palette tuned for Win11 light theme.
    constexpr COLORREF kBgColor = RGB(255, 255, 255);
    constexpr COLORREF kBorderColor = RGB(200, 200, 200);
    constexpr COLORREF kSelBgColor = RGB(0, 120, 215);
    constexpr COLORREF kSelTextColor = RGB(255, 255, 255);
    constexpr COLORREF kTextColor = RGB(30, 30, 30);
    constexpr COLORREF kIndexColor = RGB(140, 140, 140);
    constexpr COLORREF kSelIndexColor = RGB(200, 220, 240);
    constexpr COLORREF kSepColor = RGB(238, 238, 238);

    D2D1_COLOR_F ToColorF(COLORREF c)
    {
        return D2D1::ColorF(GetRValue(c) / 255.0f,
                            GetGValue(c) / 255.0f,
                            GetBValue(c) / 255.0f);
    }
}

CCandidateWindow::CCandidateWindow()
    : m_hwnd(nullptr)
      , m_rowHeight(20)
      , m_width(kMinWidth)
      , m_selectedRow(0)
      , m_pageStart(0)
{
}

CCandidateWindow::~CCandidateWindow()
{
    Destroy();
}

HRESULT CCandidateWindow::Create()
{
    if (m_hwnd) return S_OK;

    WNDCLASSEXW wc = {sizeof(wc)};
    // CS_DROPSHADOW: free OS-rendered soft shadow under the popup, matches
    // tooltip / context-menu styling so the candidate list doesn't feel like
    // a raw Win32 surface floating on top of the editor.
    wc.style = CS_DROPSHADOW;
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = g_hInst;
    wc.lpszClassName = kWndClass;
    wc.hbrBackground = nullptr; // we paint everything
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&wc); // ignore re-register error

    // WS_EX_NOACTIVATE prevents stealing focus from the host text field; without
    // it the composition would terminate the moment we showed the candidate list.
    // WS_EX_TOOLWINDOW keeps it out of the taskbar.
    m_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                             kWndClass, nullptr,
                             WS_POPUP,
                             0, 0, m_width, m_rowHeight,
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
        hr = m_pDWriteFactory->CreateTextFormat(kFontName, nullptr,
                                                DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                DWRITE_FONT_STRETCH_NORMAL, kFontSize, L"ja-jp", &m_pTextFormat);
    }
    if (SUCCEEDED(hr))
    {
        hr = m_pDWriteFactory->CreateTextFormat(kFontName, nullptr,
                                                DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                                DWRITE_FONT_STRETCH_NORMAL, kAnnotFontSize, L"ja-jp", &m_pAnnotFormat);
    }
    if (SUCCEEDED(hr))
    {
        m_pAnnotFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_pAnnotFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // One candidate per row; DWrite vertically centers within the row
        // rect, and NO_WRAP + our clip rect handles overlong candidates.
        m_pTextFormat->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        m_pTextFormat->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        // Row height from a sample that exercises both the Japanese font
        // and the emoji fallback, so emoji rows don't clip. (GDI版 used
        // TEXTMETRIC.tmHeight + 4; this is the DWrite equivalent.)
        IDWriteTextLayout* probe = nullptr;
        if (SUCCEEDED(m_pDWriteFactory->CreateTextLayout(L"あAg😀", 5, m_pTextFormat,
            10000.0f, 100.0f, &probe)))
        {
            DWRITE_TEXT_METRICS tm{};
            probe->GetMetrics(&tm);
            m_rowHeight = static_cast<int>(tm.height + 0.5f) + 4;
            probe->Release();
        }
    }
    return hr;
}

void CCandidateWindow::ApplyRoundedRegion()
{
    if (!m_hwnd) return;
    RECT rc;
    GetClientRect(m_hwnd, &rc);
    HRGN rgn = CreateRoundRectRgn(0, 0, rc.right + 1, rc.bottom + 1, kCornerRadius * 2, kCornerRadius * 2);
    SetWindowRgn(m_hwnd, rgn, TRUE); // window takes ownership; do not DeleteObject(rgn).
}

void CCandidateWindow::Destroy()
{
    DiscardRenderTarget();
    if (m_pAnnotFormat)
    {
        m_pAnnotFormat->Release();
        m_pAnnotFormat = nullptr;
    }
    if (m_pTextFormat)
    {
        m_pTextFormat->Release();
        m_pTextFormat = nullptr;
    }
    if (m_pDWriteFactory)
    {
        m_pDWriteFactory->Release();
        m_pDWriteFactory = nullptr;
    }
    if (m_pD2DFactory)
    {
        m_pD2DFactory->Release();
        m_pD2DFactory = nullptr;
    }
    if (m_hwnd)
    {
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
    }
}

HRESULT CCandidateWindow::EnsureRenderTarget()
{
    if (m_pRT) return S_OK;
    if (!m_pD2DFactory || !m_hwnd) return E_FAIL;

    RECT rc;
    GetClientRect(m_hwnd, &rc);
    // Pin the render target to 96 DPI so 1 DIP == 1 pixel and all the
    // pixel-based layout math (row height, paddings, SetWindowPos sizes)
    // keeps meaning what it says. Same fixed-pixel behavior as the old
    // GDI -18 font height.
    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties();
    props.dpiX = 96.0f;
    props.dpiY = 96.0f;
    HRESULT hr = m_pD2DFactory->CreateHwndRenderTarget(
        props,
        D2D1::HwndRenderTargetProperties(
            m_hwnd, D2D1::SizeU(rc.right - rc.left, rc.bottom - rc.top)),
        &m_pRT);
    if (FAILED(hr)) return hr;

    hr = m_pRT->CreateSolidColorBrush(ToColorF(kTextColor), &m_pBrush);
    if (FAILED(hr))
    {
        DiscardRenderTarget();
        return hr;
    }
    return S_OK;
}

void CCandidateWindow::DiscardRenderTarget()
{
    if (m_pBrush)
    {
        m_pBrush->Release();
        m_pBrush = nullptr;
    }
    if (m_pRT)
    {
        m_pRT->Release();
        m_pRT = nullptr;
    }
}

float CCandidateWindow::MeasureLineWidth(const std::wstring& text)
{
    if (!m_pDWriteFactory || !m_pTextFormat || text.empty()) return 0.0f;
    IDWriteTextLayout* layout = nullptr;
    HRESULT hr = m_pDWriteFactory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                                    m_pTextFormat, 100000.0f, 100.0f, &layout);
    if (FAILED(hr)) return 0.0f;
    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
    layout->Release();
    return tm.widthIncludingTrailingWhitespace;
}

float CCandidateWindow::MeasureAnnotationWidth(const std::wstring& text)
{
    if (!m_pDWriteFactory || !m_pAnnotFormat || text.empty()) return 0.0f;
    IDWriteTextLayout* layout = nullptr;
    HRESULT hr = m_pDWriteFactory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()),
                                                    m_pAnnotFormat, 100000.0f, 100.0f, &layout);
    if (FAILED(hr)) return 0.0f;
    DWRITE_TEXT_METRICS tm{};
    layout->GetMetrics(&tm);
    layout->Release();
    return tm.widthIncludingTrailingWhitespace;
}

void CCandidateWindow::SetCandidates(const std::vector<std::wstring>& candidates)
{
    m_headerLabel = L"変換候補 · Space / ↓ で選択";
    m_candidates = candidates;
    m_displayOrder = BuildDisplayOrder(m_candidates);
    m_selectedRow = 0;
    m_pageStart = 0;
    Resize();
    if (m_hwnd && IsWindowVisible(m_hwnd)) InvalidateRect(m_hwnd, nullptr, TRUE);
    RefreshUiaTitle();
}

void CCandidateWindow::SetPredictionLabel(bool contextual)
{
    m_headerLabel = contextual ? L"文脈からの予測 · Tab / ↓ で選択" : L"予測候補 · Tab / ↓ で選択";
    Resize();
    RefreshUiaTitle();
    if (m_hwnd) InvalidateRect(m_hwnd, nullptr, TRUE);
}

// Encode the current candidate list + selection into the window title so
// E2E harnesses (WDAC's get_ui_tree, UI Automation clients) can read what
// the popup is showing without having to OCR the D2D-rendered surface.
// The custom-drawn HWND has no native UIA content otherwise. Format is
// stable so tests can parse: "GIME_CANDS|<n>|<sel>|<c0>|<c1>|...". Bar is
// a safe separator — SKK dict entries use / as their internal delimiter,
// so no candidate string carries U+007C.
void CCandidateWindow::RefreshUiaTitle()
{
    if (!m_hwnd) return;
    std::wstring title = L"GIME_CANDS|";
    title += std::to_wstring(m_candidates.size());
    title += L"|";
    title += std::to_wstring(m_selectedRow);
    for (int index : m_displayOrder)
    {
        title.push_back(L'|');
        title += m_candidates[index];
    }
    if (!m_headerLabel.empty()) title += L"|" + m_headerLabel;
    SetWindowTextW(m_hwnd, title.c_str());
}

void CCandidateWindow::Resize()
{
    if (!m_hwnd) return;

    int widest = kMinWidth;
    widest = (std::max)(widest, static_cast<int>(MeasureAnnotationWidth(m_headerLabel) + 0.5f));
    // Emoji rows carry a right-edge "(emoji)" tag; reserve its width so
    // the annotation never overlaps a long candidate.
    const int annotSpan = static_cast<int>(MeasureAnnotationWidth(kEmojiAnnot) + 0.5f) + kAnnotGap;
    for (size_t i = 0; i < m_candidates.size(); ++i)
    {
        const auto& candidate = m_candidates[m_displayOrder[i]];
        std::wstring line = std::to_wstring(i % kMaxRows + 1) + L". " + candidate;
        int w = static_cast<int>(MeasureLineWidth(line) + 0.5f);
        if (emojitext::IsEmoji(candidate)) w += annotSpan;
        if (w > widest) widest = w;
    }
    m_width = widest + kPaddingX * 2;

    if (IsVisible()) Place(false);
}

RECT CCandidateWindow::FitToWorkArea(RECT range, SIZE desired, RECT work)
{
    const LONG width = (std::min)(desired.cx, work.right - work.left);
    const LONG height = (std::min)(desired.cy, work.bottom - work.top);
    const LONG x = std::clamp(range.left, work.left, work.right - width);
    const LONG below = range.bottom + (range.bottom > range.top ? 2 : 0);
    const LONG above = range.top - 2 - height;
    const LONG y = std::clamp(below + height <= work.bottom ? below : above,
                              work.top, work.bottom - height);
    return {x, y, x + width, y + height};
}

void CCandidateWindow::Place(bool show)
{
    // 余白を足した座標は上下に並んだ別モニターに入ることがある。
    const POINT anchor{m_anchor.left, m_anchor.top};
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &info))
    {
        if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &info.rcWork, 0)) return;
    }
    const RECT& work = info.rcWork;
    const int available = (work.bottom - work.top - 2 * kPaddingY) / m_rowHeight - 1;
    m_pageSize = std::clamp(available, 1, kMaxRows);
    m_pageStart = (m_selectedRow / m_pageSize) * m_pageSize;
    const int rows = std::clamp(static_cast<int>(m_candidates.size()), 1, m_pageSize);
    const SIZE desired{m_width, (rows + 1) * m_rowHeight + 2 * kPaddingY};
    const RECT bounds = FitToWorkArea(m_anchor, desired, work);
    SetWindowPos(m_hwnd, HWND_TOPMOST, bounds.left, bounds.top,
                 bounds.right - bounds.left, bounds.bottom - bounds.top,
                 SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : SWP_NOZORDER));
    ApplyRoundedRegion();
    InvalidateRect(m_hwnd, nullptr, TRUE);
}

void CCandidateWindow::ShowForRange(RECT range)
{
    if (!m_hwnd || m_candidates.empty()) return;
    m_anchor = range;
    Place(true);
}

void CCandidateWindow::ShowAt(POINT screenPos)
{
    ShowForRange({screenPos.x, screenPos.y, screenPos.x, screenPos.y});
}

void CCandidateWindow::Hide()
{
    if (m_hwnd) ShowWindow(m_hwnd, SW_HIDE);
}

bool CCandidateWindow::IsVisible() const
{
    return m_hwnd && IsWindowVisible(m_hwnd);
}

void CCandidateWindow::SelectNext()
{
    if (m_candidates.empty()) return;
    SelectDisplayIndex((m_selectedRow + 1) % static_cast<int>(m_candidates.size()));
}

void CCandidateWindow::SelectPrev()
{
    if (m_candidates.empty()) return;
    SelectDisplayIndex(m_selectedRow > 0 ? m_selectedRow - 1 : static_cast<int>(m_candidates.size()) - 1);
}

void CCandidateWindow::SelectIndex(int index)
{
    auto row = std::find(m_displayOrder.begin(), m_displayOrder.end(), index);
    if (row != m_displayOrder.end())
        SelectDisplayIndex(static_cast<int>(row - m_displayOrder.begin()));
}

void CCandidateWindow::SelectDisplayIndex(int index)
{
    if (index < 0 || static_cast<size_t>(index) >= m_candidates.size()) return;
    m_selectedRow = index;
    if (m_selectedRow < m_pageStart || m_selectedRow >= m_pageStart + m_pageSize)
    {
        m_pageStart = (m_selectedRow / m_pageSize) * m_pageSize;
        if (m_hwnd) InvalidateRect(m_hwnd, nullptr, TRUE);
    }
    else if (m_hwnd) InvalidateRect(m_hwnd, nullptr, FALSE);
    RefreshUiaTitle();
}

void CCandidateWindow::PageNext()
{
    if (m_candidates.empty()) return;
    int nextStart = m_pageStart + m_pageSize;
    if (nextStart >= static_cast<int>(m_candidates.size())) nextStart = 0; // wrap
    SelectDisplayIndex(nextStart);
}

void CCandidateWindow::PagePrev()
{
    if (m_candidates.empty()) return;
    int prevStart = m_pageStart - m_pageSize;
    if (prevStart < 0)
    {
        // wrap to the last full or partial page
        int total = static_cast<int>(m_candidates.size());
        prevStart = ((total - 1) / m_pageSize) * m_pageSize;
    }
    SelectDisplayIndex(prevStart);
}

std::wstring CCandidateWindow::GetSelected() const
{
    if (m_selectedRow < 0 || static_cast<size_t>(m_selectedRow) >= m_candidates.size()) return L"";
    return m_candidates[GetSelectedIndex()];
}

LRESULT CALLBACK CCandidateWindow::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCCREATE)
    {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
    }
    auto* self = reinterpret_cast<CCandidateWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) return self->WndProc(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CCandidateWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_PAINT:
        {
            // BeginPaint/EndPaint still bracket the D2D work — they validate
            // the dirty region so Windows stops sending WM_PAINT.
            PAINTSTRUCT ps;
            BeginPaint(hwnd, &ps);
            Paint();
            EndPaint(hwnd, &ps);
            return 0;
        }
    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        if (IsVisible()) Place(false);
        break;
    case WM_SIZE:
        if (m_pRT) m_pRT->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
        return 0;
    case WM_ERASEBKGND:
        return 1; // handled in WM_PAINT
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE; // never take focus
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void CCandidateWindow::DrawLine(const std::wstring& text, const D2D1_RECT_F& rect, COLORREF color)
{
    if (text.empty()) return;
    m_pBrush->SetColor(ToColorF(color));
    // ENABLE_COLOR_FONT is the whole point of the D2D rewrite: emoji glyph
    // runs (Segoe UI Emoji fallback) come out in color instead of the
    // monochrome outlines GDI would draw.
    m_pRT->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), m_pTextFormat, rect, m_pBrush,
                     D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void CCandidateWindow::DrawAnnotation(const std::wstring& text, const D2D1_RECT_F& rect, COLORREF color)
{
    if (text.empty() || !m_pAnnotFormat) return;
    m_pBrush->SetColor(ToColorF(color));
    m_pRT->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), m_pAnnotFormat, rect, m_pBrush,
                     D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void CCandidateWindow::Paint()
{
    if (FAILED(EnsureRenderTarget())) return;

    RECT rcPx;
    GetClientRect(m_hwnd, &rcPx);
    D2D1_RECT_F rc = D2D1::RectF(0.0f, 0.0f, static_cast<float>(rcPx.right), static_cast<float>(rcPx.bottom));

    m_pRT->BeginDraw();

    // Background fill + thin border. Rounded corners come from the window
    // region set in ApplyRoundedRegion; here we just paint inside that mask.
    m_pRT->Clear(ToColorF(kBgColor));
    D2D1_ROUNDED_RECT frame = D2D1::RoundedRect(
        D2D1::RectF(rc.left + 0.5f, rc.top + 0.5f, rc.right - 0.5f, rc.bottom - 0.5f),
        static_cast<float>(kCornerRadius), static_cast<float>(kCornerRadius));
    m_pBrush->SetColor(ToColorF(kBorderColor));
    m_pRT->DrawRoundedRectangle(frame, m_pBrush, 1.0f);

    int y = kPaddingY;
    DrawAnnotation(m_headerLabel, D2D1::RectF(static_cast<float>(kPaddingX), static_cast<float>(y),
        rc.right - kPaddingX, static_cast<float>(y + m_rowHeight)), kTextColor);
    y += m_rowHeight;
    int total = static_cast<int>(m_candidates.size());
    int rowsThisPage = (std::min)(m_pageSize, total - m_pageStart);
    for (int row = 0; row < rowsThisPage; ++row)
    {
        int globalIdx = m_pageStart + row;
        bool selected = (globalIdx == m_selectedRow);

        if (selected)
        {
            m_pBrush->SetColor(ToColorF(kSelBgColor));
            m_pRT->FillRectangle(
                D2D1::RectF(1.0f, static_cast<float>(y), rc.right - 1.0f, static_cast<float>(y + m_rowHeight)),
                m_pBrush);
        }

        // Index keeps its on-screen position (1-9), not the absolute index,
        // so number keys map naturally to the visible rows regardless of page.
        std::wstring index = std::to_wstring(row + 1) + L".";
        DrawLine(index,
                 D2D1::RectF(static_cast<float>(kPaddingX), static_cast<float>(y),
                             static_cast<float>(kPaddingX + 22), static_cast<float>(y + m_rowHeight)),
                 selected ? kSelIndexColor : kIndexColor);

        const auto& candidate = m_candidates[m_displayOrder[globalIdx]];
        DrawLine(candidate,
                 D2D1::RectF(static_cast<float>(kPaddingX + 26), static_cast<float>(y),
                             rc.right - kPaddingX, static_cast<float>(y + m_rowHeight)),
                 selected ? kSelTextColor : kTextColor);

        // Right-edge type tag so 16px glyphs are identifiable at a glance
        // (❕ vs ❗) and it's obvious the row commits an emoji character.
        if (emojitext::IsEmoji(candidate))
        {
            float annotW = MeasureAnnotationWidth(kEmojiAnnot);
            DrawAnnotation(kEmojiAnnot,
                           D2D1::RectF(rc.right - kPaddingX - annotW, static_cast<float>(y),
                                       rc.right - kPaddingX, static_cast<float>(y + m_rowHeight)),
                           selected ? kSelIndexColor : kIndexColor);
        }

        if (row + 1 < rowsThisPage && !selected && (globalIdx + 1) != m_selectedRow)
        {
            m_pBrush->SetColor(ToColorF(kSepColor));
            float sepY = static_cast<float>(y + m_rowHeight) - 0.5f;
            m_pRT->DrawLine(D2D1::Point2F(static_cast<float>(kPaddingX), sepY),
                            D2D1::Point2F(rc.right - kPaddingX, sepY),
                            m_pBrush, 1.0f);
        }

        y += m_rowHeight;
    }

    HRESULT hr = m_pRT->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET)
    {
        // Device loss (driver reset, RDP session change, …): drop the
        // device resources and let the next WM_PAINT rebuild them.
        DiscardRenderTarget();
        InvalidateRect(m_hwnd, nullptr, TRUE);
    }
}
