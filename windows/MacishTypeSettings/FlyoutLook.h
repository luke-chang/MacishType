#pragma once

#include "App.h"

#include "../MacishTypeUI/Core/Popup.h"

namespace MacishType::Windows {

// A flyout panel's corners.
inline constexpr float c_FlyoutRadius = 8;

struct ShadowLook {
    float blur;
    float offset;
    float opacity;
};

// The WinUI menu flyout's shadow, fitted to its falloff below, beside and
// above the panel: one blur pushed down, in room left around the panel.
inline constexpr float c_MenuShadowMargin = 24;
inline constexpr ShadowLook c_MenuShadow{6, 8, 0.125f};
// The shallower one of a number box's spin buttons.
inline constexpr ShadowLook c_SmallShadow{3, 3.5f, 0.12f};

// The stock menu's acrylic, the recipe the host's context menu uses too, and
// the flyout tone that stands in for it.
PopupBacking FlyoutBacking();
// Draws a panel's shadow, the mask the given size; clearPanel then clears the
// panel's own area, for a translucent material drawn under the canvas.
void DrawShadow(Canvas &canvas, const D2D1_ROUNDED_RECT &panel,
                D2D1_SIZE_F size, const ShadowLook &look, bool clearPanel);
// The flyout theme's outline: a black wash 1 epx wide just outside a panel,
// the window text color in high contrast.
void DrawOutline(Canvas &canvas, D2D1_RECT_F panel, float radius);
// A panel's shadow, outside high contrast, and its outline.
void DrawFlyoutFrame(Canvas &canvas, D2D1_RECT_F panel, float radius,
                     D2D1_SIZE_F extent, const ShadowLook &shadow);

} // namespace MacishType::Windows
