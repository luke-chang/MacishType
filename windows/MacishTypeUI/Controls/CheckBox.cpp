#include "CheckBox.h"

#include "../Look/InputLook.h"

namespace MacishType::Windows {

CheckBox::CheckBox(std::wstring label, bool checked,
                   std::function<void(bool)> onChange)
    : _checked(checked), _onChange(std::move(onChange)) {
    _text = std::move(label);
    name = _text;
}

float CheckBox::DesiredWidth() {
    if (!_width) {
        _width = Look::CheckBoxWidth(_text, Language());
    }
    return *_width;
}

void CheckBox::Draw(Canvas &canvas) {
    Look::DrawCheckBox(canvas, bounds, _text, Language(), _checked,
                       VisualOf(*this));
}

void CheckBox::Toggle() {
    _checked = !_checked;
    Invalidate();
    RaiseToggleChanged(this);
    if (_onChange) {
        _onChange(_checked);
    }
}

} // namespace MacishType::Windows
