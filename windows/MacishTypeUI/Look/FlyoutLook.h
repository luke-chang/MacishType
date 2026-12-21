#pragma once

#include <string_view>

#include "../Platform/FlyoutScroller.h"
#include "../Platform/Material.h"
#include "Primitives.h"

namespace MacishType::Windows::Look {

struct ShadowLook {
    float blur;
    float offset;
    float opacity;
    // The room left for it around the panel.
    float margin;
};

// The WinUI menu flyout's shadow, fitted to its falloff below, beside and
// above the panel: one blur pushed down, in room left around the panel.
inline constexpr ShadowLook c_MenuShadow{6, 8, 0.125f, 24};
// The shallower one of a number box's spin buttons and of tooltips.
inline constexpr ShadowLook c_SmallShadow{3, 3.5f, 0.12f, 16};

// The stock menu's acrylic, the recipe the host's context menu uses too, and
// the flyout tone that stands in for it.
MaterialBacking FlyoutBacking();
// A panel's shadow, outside high contrast, and its outline: the flyout
// theme's black wash 1 epx wide just outside the panel, the window text
// color in high contrast. `extent` is the window's size.
void DrawFlyoutFrame(Canvas &canvas, D2D1_RECT_F panel, float radius,
                     D2D1_SIZE_F extent, const ShadowLook &shadow);

// A scrolling list's scrollbar. Its track, the panel's own tone on WinUI,
// shows in high contrast alone, as on the host's context menu.
FlyoutScrollColors ScrollColors();

// A row of a list or menu.
struct ListRowVisual {
    std::wstring_view text;
    // A combo box's, for its options; a menu's commands are in the UI's.
    std::wstring_view language;
    wchar_t glyph = 0;
    std::wstring_view shortcut;
    bool enabled = true;
    bool hovered = false;
    bool pressed = false;
    bool selected = false;
    // The keyboard's row: it shows the focus ring.
    bool keyboard = false;
};
// A combo box list's row filling `row`, its text from `textLeft`.
void DrawComboRow(Canvas &canvas, D2D1_RECT_F row, float textLeft,
                  const ListRowVisual &visual);
// A menu's row: `slot` is its whole share of the panel, `row` its fill.
void DrawMenuRow(Canvas &canvas, D2D1_RECT_F slot, D2D1_RECT_F row,
                 float textLeft, const ListRowVisual &visual);

// A number box's spin button, up or down.
void DrawSpinButton(Canvas &canvas, D2D1_RECT_F rect, bool up,
                    const ControlVisual &visual);

} // namespace MacishType::Windows::Look
