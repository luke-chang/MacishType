#pragma once

#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

class SettingsCard : public Widget {
public:
    SettingsCard(wchar_t icon, std::wstring header, std::wstring description,
                 std::unique_ptr<Widget> control);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;

private:
    wchar_t _icon;
    std::wstring _header;
    std::wstring _description;
    Widget *_control = nullptr;
    Look::TextPair _text;
    float _textTop = 0;
};

} // namespace MacishType::Windows
