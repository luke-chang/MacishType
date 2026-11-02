#include "NavHeader.h"

namespace MacishType::Windows {

float NavHeader::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left, top, left + width, top + 109.5f);
    return 109.5f;
}

void NavHeader::Draw(Canvas &canvas) {
    canvas.Bitmap(AppIcon(), D2D1::RectF(bounds.left + 16, bounds.top + 24,
                                         bounds.left + 76, bounds.top + 84));
    float textTop = bounds.top + 35.5f;
    canvas.Text(
        L"MacishType", Look::Font().bodyStrong.Get(),
        D2D1::RectF(bounds.left + 90, textTop, bounds.right, textTop + 20),
        Look::Colors().textPrimary);
    canvas.Text(
        L"版本 0.3.0", Look::Font().caption.Get(),
        D2D1::RectF(bounds.left + 90, textTop + 20, bounds.right, textTop + 36),
        Look::Colors().textSecondary);
}

} // namespace MacishType::Windows
