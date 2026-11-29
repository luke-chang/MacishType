#pragma once

#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

// A manifest section's description, under the section's fields.
class SectionFooter : public Widget {
public:
    explicit SectionFooter(std::wstring text) : _text(std::move(text)) {
        name = _text;
    }
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_TextControlTypeId; }

private:
    std::wstring _text;
    ComPtr<IDWriteTextLayout> _layout;
};

} // namespace MacishType::Windows
