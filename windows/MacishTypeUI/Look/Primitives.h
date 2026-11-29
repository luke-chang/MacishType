#pragma once

#include <string>
#include <string_view>

#include "../Platform/Canvas.h"
#include "../Platform/D2DHelpers.h"
#include "Theme.h"

namespace MacishType::Windows::Look {

// What a control shows of the pointer and whether it takes input; `pressed`
// is held with the pointer still on it.
struct ControlVisual {
    bool hovered = false;
    bool pressed = false;
    bool enabled = true;
};

// A control's colors in a high contrast theme, in one of its states.
struct ContrastLook {
    D2D1_COLOR_F fill;
    D2D1_COLOR_F stroke;
    D2D1_COLOR_F text;
};

// WinUI's high contrast button, accent or not, in the state given.
ContrastLook ButtonContrastLook(bool accent, const ControlVisual &visual);
// Fills a high contrast control and outlines it 1 epx wide.
void ContrastFrame(Canvas &canvas, D2D1_RECT_F rect, float radius,
                   const ContrastLook &look);
// The elevation border WinUI draws around controls: a 1-pixel stroke whose
// bottom edge is darker. A disabled control loses its fill and that edge.
void ControlFrame(Canvas &canvas, D2D1_RECT_F rect, D2D1_COLOR_F fill,
                  bool active = true);
// The subtle fill of a held or hovered control, which high contrast's
// palette makes the selection color.
void SubtleFill(Canvas &canvas, D2D1_RECT_F rect, bool pressed, bool hovered);
// An outline's width in pixels: a hairline, or 1 epx in high contrast.
float OutlineWidth(const Canvas &canvas);

// The focus ring: 2 epx from 3 outside the rect, then 1 epx right outside
// it, its corners rounded to follow the rect's radius unless the inner ring
// is given its own.
void DrawFocusRing(Canvas &canvas, D2D1_RECT_F rect, float radius,
                   float innerRadius);
inline void DrawFocusRing(Canvas &canvas, D2D1_RECT_F rect, float radius) {
    DrawFocusRing(canvas, rect, radius, radius + 1);
}
// A cross on a filled circle, marking an error.
void DrawErrorBadge(Canvas &canvas, D2D1_POINT_2F center, D2D1_COLOR_F fill,
                    D2D1_COLOR_F cross);
// A divider along the rect's top.
void DrawSeparator(Canvas &canvas, D2D1_RECT_F rect);

// A header over a description, each wrapped to the width; either may be
// empty.
class TextPair {
public:
    void Layout(const std::wstring &header, const std::wstring &description,
                std::wstring_view language, float width);
    float Height() const;
    void Draw(Canvas &canvas, D2D1_POINT_2F origin, D2D1_COLOR_F headerColor,
              D2D1_COLOR_F descriptionColor) const;
    // In the text colors, dimmed while disabled.
    void Draw(Canvas &canvas, D2D1_POINT_2F origin, bool enabled) const;

private:
    Microsoft::WRL::ComPtr<IDWriteTextLayout> _header;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> _description;
};

} // namespace MacishType::Windows::Look
