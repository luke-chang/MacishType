#include "Separator.h"

namespace MacishType::Windows {

// The line is the painter's, along the top of the bounds.
float Separator::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left + 16, top + 3, left + width - 4, top + 3);
    return 7;
}

void Separator::Draw(Canvas &canvas) { Look::DrawSeparator(canvas, bounds); }

} // namespace MacishType::Windows
