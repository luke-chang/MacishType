#include "CheckBox.h"

#include "../Look/InputLook.h"

namespace MacishType::Windows {

CheckBox::CheckBox(std::wstring label, bool checked) : _checked(checked) {
    _text = std::move(label);
    name = _text;
}

float CheckBox::DesiredWidth() {
    return Look::CheckBoxWidth(_text, Language());
}

void CheckBox::Draw(Canvas &canvas) {
    Look::DrawCheckBox(canvas, bounds, _text, Language(), _checked,
                       VisualOf(*this));
}

void CheckBox::Toggle() {
    ToggleState before = GetToggleState();
    _checked = !_checked;
    Invalidate();
    RaiseToggleChanged(this, before, GetToggleState());
}

} // namespace MacishType::Windows
