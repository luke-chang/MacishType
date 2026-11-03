#include "ExpanderItem.h"

#include <algorithm>

#include "../Look/CardLook.h"

namespace MacishType::Windows {

ExpanderItem::ExpanderItem(std::wstring header, std::wstring description,
                           std::unique_ptr<Widget> control, bool leading)
    : _header(std::move(header)), _description(std::move(description)),
      _leading(leading) {
    name = _header;
    if (control && control->name.empty()) {
        control->name = _header;
    }
    _control = control ? Add(std::move(control)) : nullptr;
}

float ExpanderItem::Layout(float left, float top, float width) {
    float height = 52;
    if (_leading) {
        _control->Layout(left + 58, top + (height - 32) / 2,
                         _control->DesiredWidth());
    } else {
        float controlWidth = _control ? _control->DesiredWidth() : 0;
        float textLeft = left + 58;
        float textRight =
            left + width - 44 - (_control ? controlWidth + 16 : 0);
        float textWidth = std::max(textRight - textLeft, 40.0f);
        _text.Layout(_header, _description, Language(), textWidth);
        height = std::max(52.0f, _text.Height() + 16);
        if (_control) {
            float controlHeight = _control->DesiredHeight();
            _control->Layout(left + width - 44 - controlWidth,
                             top + (height - controlHeight) / 2, controlWidth);
        }
    }
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

void ExpanderItem::Draw(Canvas &canvas) {
    bool first = parent && parent->children.front().get() == this;
    Look::DrawExpanderItem(canvas, bounds, first, _leading ? nullptr : &_text,
                           bounds.left + 58, IsEnabled());
    DrawChildren(canvas);
}

} // namespace MacishType::Windows
