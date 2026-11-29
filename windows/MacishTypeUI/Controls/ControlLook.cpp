#include "ControlLook.h"

namespace MacishType::Windows {

Look::ControlVisual VisualOf(const Widget &widget) {
    return {widget.Hovered(), widget.Pressed(), widget.IsEnabled()};
}

} // namespace MacishType::Windows
