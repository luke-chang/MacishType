#pragma once

#include <optional>
#include <string_view>

#include "Primitives.h"

namespace MacishType::Windows::Look {

// Where an item's selection indicator reaches, in the item's coordinates,
// and how much of it shows.
struct IndicatorSpan {
    float top;
    float bottom;
    float opacity;
};

struct NavItemVisual {
    // The glyph, unless a badge's first character stands in for it.
    wchar_t glyph = 0;
    std::wstring_view badge;
    std::wstring_view text;
    // The text's, but for the run's part of it, such as an engine's name,
    // whose language the badge takes.
    std::wstring_view language;
    LanguageRun run;
    bool hovered = false;
    bool pressed = false;
    bool selected = false;
    bool dimmed = false;
    bool failed = false;
    std::optional<IndicatorSpan> indicator;
};
// A NavigationView item; its fill is `rect`, and its row 13 further left.
void DrawNavItem(Canvas &canvas, D2D1_RECT_F rect, const NavItemVisual &visual);

// High contrast's border down the docked pane's right edge.
void DrawPaneEdge(Canvas &canvas, float bottom);
// The pane overlaid on the page: its surface and its edge.
void DrawOverlayPane(Canvas &canvas, float bottom);

// A ScrollViewer's scrollbar along the viewport's right edge; `wide` while
// it is hovered or dragged.
void DrawScrollbar(Canvas &canvas, D2D1_RECT_F viewport, float thumbTop,
                   float thumbHeight, bool wide);

// The window's own background under its content: none over Mica.
void DrawWindowBackground(Canvas &canvas, D2D1_RECT_F client, bool mica);
// Whether the window draws its caption buttons, which DWM leaves to the
// client under high contrast.
bool DrawsCaptionButtons();

struct TitleBarVisual {
    std::wstring_view title;
    float titleLeft = 0;
    float titleRight = 0;
    bool active = true;
    bool zoomed = false;
    float width = 0;
    // The caption button hovered or held, as a hit-test code.
    LRESULT captionHot = 0;
    LRESULT captionHeld = 0;
};
// The title, and under high contrast the caption buttons and the frame's
// top edge.
void DrawTitleBar(Canvas &canvas, const TitleBarVisual &visual);

} // namespace MacishType::Windows::Look
