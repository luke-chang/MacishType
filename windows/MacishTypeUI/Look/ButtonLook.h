#pragma once

#include <string_view>

#include "Primitives.h"

namespace MacishType::Windows::Look {

void DrawButton(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view text,
                bool accent, const ControlVisual &visual);
float ButtonWidth(std::wstring_view text);

// WinUI's subtle button showing a glyph, which high contrast outlines.
void DrawGlyphButton(Canvas &canvas, D2D1_RECT_F rect, wchar_t glyph,
                     const ControlVisual &visual);
// The TitleBar control's pane button: no outline, and as on Settings it
// dims with the window's title but not under high contrast. `squeeze` is
// the lines' width, 1 at rest.
void DrawPaneToggle(Canvas &canvas, D2D1_RECT_F rect, wchar_t glyph,
                    const ControlVisual &visual, bool windowActive,
                    float squeeze);

void DrawLink(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view text,
              const ControlVisual &visual);
float LinkWidth(std::wstring_view text);

} // namespace MacishType::Windows::Look
