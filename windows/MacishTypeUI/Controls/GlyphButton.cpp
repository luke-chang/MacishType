#include "GlyphButton.h"

#include "../Look/ButtonLook.h"

namespace MacishType::Windows {

GlyphButton::GlyphButton(wchar_t glyph, std::wstring accessibleName,
                         std::function<void()> onClick, std::wstring tooltip)
    : _glyph(glyph), _onClick(std::move(onClick)),
      _tooltip(std::move(tooltip)) {
    name = std::move(accessibleName);
}

void GlyphButton::Draw(Canvas &canvas) {
    Look::DrawGlyphButton(canvas, bounds, _glyph, VisualOf(*this));
}

void GlyphButton::Activate() {
    if (_onClick) {
        _onClick();
    }
}

} // namespace MacishType::Windows
