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
        float controlHeight = _control->DesiredHeight();
        float controlTop = top + (height - controlHeight) / 2;
        // A taller control, such as a radio group, sits under the row's
        // 1 epx divider with 8 epx above and below it.
        if (controlHeight + 17 > height) {
            height = controlHeight + 17;
            controlTop = top + 9;
        }
        _control->Layout(left + 58, controlTop, _control->DesiredWidth());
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
