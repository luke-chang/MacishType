#include "ControlLook.h"

namespace MacishType::Windows {

Look::ControlVisual VisualOf(const Widget &widget) {
    return {widget.Hovered(), widget.Pressed(), widget.IsEnabled()};
}

void DrawFocusWithin(Canvas &canvas, const Widget *scope) {
    Window *window = scope->OwnerWindow();
    if (Widget *focused =
            window != nullptr ? window->FocusRingTarget(scope) : nullptr) {
        Look::DrawFocusRing(canvas, focused->FocusBounds(),
                            focused->FocusRadius());
    }
}

} // namespace MacishType::Windows
