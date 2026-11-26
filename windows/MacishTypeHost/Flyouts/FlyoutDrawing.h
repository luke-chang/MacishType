#pragma once

#include <d2d1_1.h>
#include <wrl/client.h>

#include <cmath>

#include "../../MacishTypeUI/Platform/DWriteHelpers.h"
#include "FlyoutTheme.h"

namespace MacishType::Windows {

// Focus ring: a 2 wide outer stroke with a 1 wide inner one just inside it,
// Fluent's FocusStrokeColorOuter over FocusStrokeColorInner.
inline constexpr float c_FocusRingOuter = 2.0f;
inline constexpr float c_FocusRingInner = 1.0f;
inline constexpr float c_FocusRingRadius = 4.0f;

// A row's text in `wash`, unless the row is disabled, which takes the
// theme's own disabled color rather than a faded one (high contrast allows
// nothing translucent), or sits on a high contrast fill, which brings its
// own text color.
inline D2D1_COLOR_F RowTextColor(const FlyoutTheme &theme, Wash wash,
                                 bool enabled, bool onFill) {
    return WashColor(!enabled ? theme.textDisabled
                     : onFill ? theme.textOnFill
                              : wash);
}

// Strokes only read as their token color when they cover whole pixels: a 2px
// line across a half-pixel boundary spreads over three and looks pale.
inline float Snap(float value) { return std::floor(value + 0.5f); }

// Draws the focus ring with its outer edge on `bounds`. Both strokes are
// centered on their path, so each rectangle sits half a stroke inside the
// last one; the outer edges are snapped to whole pixels first, or a ring that
// lands on a half pixel renders a stroke thinner on one side than the other.
inline void DrawFocusRing(ID2D1DeviceContext *d2d, const FlyoutTheme &theme,
                          const D2D1_RECT_F &bounds, float scale) {
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2d->CreateSolidColorBrush(WashColor(theme.focusOuter),
                                          &brush))) {
        return;
    }
    float outer = Snap(c_FocusRingOuter * scale);
    float inner = Snap(c_FocusRingInner * scale);
    D2D1_ROUNDED_RECT ring = {
        D2D1::RectF(Snap(bounds.left) + outer / 2, Snap(bounds.top) + outer / 2,
                    Snap(bounds.right) - outer / 2,
                    Snap(bounds.bottom) - outer / 2),
        c_FocusRingRadius * scale, c_FocusRingRadius * scale};
    d2d->DrawRoundedRectangle(ring, brush.Get(), outer);
    brush->SetColor(WashColor(theme.focusInner));
    float step = (outer + inner) / 2;
    ring.rect.left += step;
    ring.rect.top += step;
    ring.rect.right -= step;
    ring.rect.bottom -= step;
    ring.radiusX -= step;
    ring.radiusY -= step;
    d2d->DrawRoundedRectangle(ring, brush.Get(), inner);
}

} // namespace MacishType::Windows
