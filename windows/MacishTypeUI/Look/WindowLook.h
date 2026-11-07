#pragma once

#include <string_view>

#include "Primitives.h"

namespace MacishType::Windows::Look {

// The window's own background under its content: none over Mica, the
// system color under high contrast.
void DrawWindowBackground(Canvas &canvas, D2D1_RECT_F client);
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
