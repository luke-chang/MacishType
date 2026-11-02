#include "Separator.h"

namespace MacishType::Windows {

namespace {

float Pixel(const Widget &widget) {
    Window *window = widget.OwnerWindow();
    return window != nullptr ? 1.0f / window->Scale() : 1.0f;
}

} // namespace

float Separator::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left + 16, top + 3, left + width - 4,
                         top + 3 + Pixel(*this));
    return 7;
}

void Separator::Draw(Canvas &canvas) { Look::DrawSeparator(canvas, bounds); }

} // namespace MacishType::Windows
