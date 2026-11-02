#pragma once

#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

class ExpanderItem : public Widget {
public:
    ExpanderItem(std::wstring header, std::wstring description,
                 std::unique_ptr<Widget> control, bool leading);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;

private:
    std::wstring _header;
    std::wstring _description;
    Widget *_control;
    bool _leading;
    Look::TextPair _text;
};

} // namespace MacishType::Windows
