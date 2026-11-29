#include "SectionFooter.h"

#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"

namespace MacishType::Windows {

float SectionFooter::Layout(float left, float top, float width) {
    _layout = WrappedLayout(UIDevices().dwrite.Get(), _text,
                            Look::Font(Language()).caption.Get(), width - 2);
    float height = LayoutHeight(_layout.Get());
    bounds = D2D1::RectF(left + 1, top + 4, left + width - 1, top + 4 + height);
    return 4 + height;
}

void SectionFooter::Draw(Canvas &canvas) {
    canvas.Layout(_layout.Get(), D2D1::Point2F(bounds.left, bounds.top),
                  Look::Colors().textSecondary);
}

} // namespace MacishType::Windows
