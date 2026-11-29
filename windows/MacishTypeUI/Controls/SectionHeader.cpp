#include "SectionHeader.h"

namespace MacishType::Windows {

// The page's first header takes no margin above.
float SectionHeader::Layout(float left, float top, float width) {
    float margin =
        parent && parent->children.front().get() == this ? 0.0f : 24.0f;
    bounds =
        D2D1::RectF(left + 1, top + margin, left + width, top + margin + 20);
    return margin + 24;
}

void SectionHeader::Draw(Canvas &canvas) {
    canvas.Text(_text, Look::Font(Language()).bodyStrong.Get(), bounds,
                Look::Colors().textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

} // namespace MacishType::Windows
