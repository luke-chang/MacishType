#pragma once

#include <wrl/client.h>

#include "../Core/Uia.h"
#include "../Core/Widget.h"
#include "../Core/Window.h"
#include "../Look/Primitives.h"

namespace MacishType::Windows {

using Microsoft::WRL::ComPtr;

// What a control shows of the pointer and whether it takes input, for its
// painter.
Look::ControlVisual VisualOf(const Widget &widget);
// Draws the focus ring when the focused widget lies under `scope` and its
// window draws its ring; the canvas is in the widget's space.
void DrawFocusWithin(Canvas &canvas, const Widget *scope);

} // namespace MacishType::Windows
