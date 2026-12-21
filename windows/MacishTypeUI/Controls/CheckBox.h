#pragma once

#include <functional>
#include <optional>
#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

class CheckBox : public Widget {
public:
    CheckBox(std::wstring label, bool checked,
             std::function<void(bool)> onChange = {});
    float DesiredWidth() override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override { Toggle(); }
    CONTROLTYPEID ControlType() const override {
        return UIA_CheckBoxControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_TogglePatternId;
    }
    ToggleState GetToggleState() const override {
        return _checked ? ToggleState_On : ToggleState_Off;
    }
    void Toggle() override;

private:
    std::wstring _text;
    // Kept, as a list of them may be long and is laid out on every resize.
    std::optional<float> _width;
    bool _checked;
    std::function<void(bool)> _onChange;
};

} // namespace MacishType::Windows
