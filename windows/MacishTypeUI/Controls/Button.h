#pragma once

#include <functional>
#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

class Button : public Widget {
public:
    Button(std::wstring text, bool accent, std::function<void()> onClick = {});
    // The least width; none sizes the button to its text, as WinUI's.
    float minWidth = 0;
    float DesiredWidth() override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ButtonControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_InvokePatternId;
    }

private:
    std::wstring _text;
    bool _accent;
    std::function<void()> _onClick;
};

} // namespace MacishType::Windows
