#include "Label.h"

#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"

namespace MacishType::Windows {

float Label::DesiredWidth() {
    return MeasureTextWidth(UIDevices().dwrite.Get(),
                            Look::Font(Language()).body.Get(), _text);
}

void Label::Draw(Canvas &canvas) {
    canvas.Text(_text, Look::Font(Language()).body.Get(), bounds,
                Look::Colors().textSecondary, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

} // namespace MacishType::Windows
