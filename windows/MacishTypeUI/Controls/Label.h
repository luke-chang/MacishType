#pragma once

#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

class Label : public Widget {
public:
    explicit Label(std::wstring text) : _text(std::move(text)) { name = _text; }
    float DesiredWidth() override;
    float DesiredHeight() override { return 20; }
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_TextControlTypeId; }

private:
    std::wstring _text;
};

} // namespace MacishType::Windows
