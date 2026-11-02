#pragma once

#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

class SectionHeader : public Widget {
public:
    explicit SectionHeader(std::wstring text) : _text(std::move(text)) {
        name = _text;
    }
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_TextControlTypeId; }

private:
    std::wstring _text;
};

} // namespace MacishType::Windows
