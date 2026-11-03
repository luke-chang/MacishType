#include "SettingsCard.h"

#include <algorithm>

#include "../Look/CardLook.h"
#include "../Look/Metrics.h"

namespace MacishType::Windows {

SettingsCard::SettingsCard(wchar_t icon, std::wstring header,
                           std::wstring description,
                           std::unique_ptr<Widget> control)
    : _icon(icon), _header(std::move(header)),
      _description(std::move(description)) {
    name = _header;
    if (control) {
        if (control->name.empty()) {
            control->name = _header;
        }
        _control = Add(std::move(control));
    }
}

float SettingsCard::Layout(float left, float top, float width) {
    float controlWidth = _control ? _control->DesiredWidth() : 0;
    float textLeft =
        left + Look::c_CardPadding + (_icon ? Look::c_CardIconSpace : 0.0f);
    float textRight = left + width - Look::c_CardPadding -
                      (_control ? controlWidth + Look::c_CardPadding : 0);
    float textWidth = std::max(textRight - textLeft, 40.0f);
    _text.Layout(_header, _description, Language(), textWidth);
    float textHeight = _text.Height();
    float height = std::max(68.0f, textHeight + 32);
    _textTop = top + (height - textHeight) / 2;
    bounds = D2D1::RectF(left, top, left + width, top + height);
    if (_control) {
        float controlHeight = _control->DesiredHeight();
        _control->Layout(left + width - 16 - controlWidth,
                         top + (height - controlHeight) / 2, controlWidth);
    }
    return height;
}

void SettingsCard::Draw(Canvas &canvas) {
    Look::DrawCard(canvas, bounds, _icon, _text, _textTop, IsEnabled());
    DrawChildren(canvas);
}

} // namespace MacishType::Windows
