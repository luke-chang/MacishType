#include "Button.h"

#include "../Look/ButtonLook.h"

namespace MacishType::Windows {

Button::Button(std::wstring text, bool accent, std::function<void()> onClick)
    : _accent(accent), _onClick(std::move(onClick)) {
    _text = std::move(text);
    name = _text;
}

float Button::DesiredWidth() {
    return Look::ButtonWidth(_text, Language(), minWidth);
}

void Button::Draw(Canvas &canvas) {
    Look::DrawButton(canvas, bounds, _text, Language(), _accent,
                     VisualOf(*this));
}

void Button::Activate() {
    if (_onClick) {
        _onClick();
    }
}

} // namespace MacishType::Windows
