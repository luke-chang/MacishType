#pragma once

#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

class InfoBar : public Widget {
public:
    InfoBar(std::wstring title, std::wstring message,
            std::unique_ptr<Widget> action);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_GroupControlTypeId;
    }

private:
    std::wstring _title;
    std::wstring _message;
    Widget *_action;
    ComPtr<IDWriteTextLayout> _layout;
};

} // namespace MacishType::Windows
