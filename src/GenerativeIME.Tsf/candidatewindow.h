#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <string>
#include <vector>

// Top-level popup that lists conversion candidates and tracks a selection
// cursor. Owned by CTextService; created once per Activate and destroyed
// on Deactivate. The window never takes focus (WS_EX_NOACTIVATE), so the
// host app and IME composition behave as if it isn't there.
//
// Rendering is Direct2D + DirectWrite (not GDI) so emoji candidates from
// SKK-JISYO.emoji draw in color — GDI's DrawText can only produce the
// monochrome fallback glyphs.
class CCandidateWindow
{
public:
    CCandidateWindow();
    ~CCandidateWindow();

    HRESULT Create();
    void Destroy();
    HWND GetHwnd() const { return m_hwnd; }

    void SetCandidates(const std::vector<std::wstring>& candidates);
    void SetPredictionLabel(bool contextual);
    void ShowAt(POINT screenPos);
    void ShowForRange(RECT range);
    static RECT FitToWorkArea(RECT range, SIZE desired, RECT work);
    void Hide();
    bool IsVisible() const;

    void SelectNext();
    void SelectPrev();
    void SelectIndex(int index);
    void SelectDisplayIndex(int index);
    void PageNext();
    void PagePrev();
    // Index of the selected candidate among the items currently rendered on
    // screen (0-based). Used to map number keys to candidate offsets.
    int GetSelectedDisplayOffset() const { return m_selectedRow - m_pageStart; }
    int PageSize() const { return m_pageSize; }
    int GetPageStart() const { return m_pageStart; }
    size_t Count() const { return m_candidates.size(); }
    int GetSelectedIndex() const { return m_displayOrder.empty() ? 0 : m_displayOrder[m_selectedRow]; }
    std::wstring GetSelected() const;
    const std::vector<std::wstring>& GetCandidates() const { return m_candidates; }

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    void Paint();
    void Resize();
    void Place(bool show);
    void ApplyRoundedRegion();

    // Lazily (re)creates the HwndRenderTarget + brush. Device resources die
    // with the render target (D2DERR_RECREATE_TARGET), so Paint calls this
    // every time and DiscardRenderTarget on failure.
    HRESULT EnsureRenderTarget();
    void DiscardRenderTarget();
    // One line of `text` into `rect`, vertically centered, left-aligned,
    // clipped, with color-font (emoji) glyph runs enabled.
    void DrawLine(const std::wstring& text, const D2D1_RECT_F& rect, COLORREF color);
    // Small right-edge annotation ("(emoji)") in the given row rect.
    void DrawAnnotation(const std::wstring& text, const D2D1_RECT_F& rect, COLORREF color);
    // Pixel width of one rendered line (measured via IDWriteTextLayout so
    // emoji fallback runs measure correctly).
    float MeasureLineWidth(const std::wstring& text);
    float MeasureAnnotationWidth(const std::wstring& text);
    // Push the current candidate list + selection into the HWND window title
    // so UI Automation clients (WDAC E2E harness) can read what the popup is
    // showing without OCR. Called from every selection / candidate mutation.
    void RefreshUiaTitle();

    HWND m_hwnd;
    int m_rowHeight;
    int m_width;
    RECT m_anchor{};
    static constexpr int kMaxRows = 9;
    int m_pageSize = kMaxRows;
    std::vector<std::wstring> m_candidates;
    std::vector<int> m_displayOrder;
    std::wstring m_headerLabel;
    int m_selectedRow;
    int m_pageStart; // index of first candidate currently rendered

    // Device-independent (live for the window's whole life).
    ID2D1Factory* m_pD2DFactory = nullptr;
    IDWriteFactory* m_pDWriteFactory = nullptr;
    IDWriteTextFormat* m_pTextFormat = nullptr;
    IDWriteTextFormat* m_pAnnotFormat = nullptr; // small "(emoji)" tag
    // Device-dependent (recreated after D2DERR_RECREATE_TARGET).
    ID2D1HwndRenderTarget* m_pRT = nullptr;
    ID2D1SolidColorBrush* m_pBrush = nullptr;
};
