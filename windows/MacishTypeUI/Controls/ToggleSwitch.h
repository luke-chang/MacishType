#pragma once

#include <functional>

#include "ControlLook.h"

namespace MacishType::Windows {

class ToggleSwitch : public Widget {
public:
    ToggleSwitch(bool on, std::function<void(bool)> onChange);
    float DesiredWidth() override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override { Toggle(); }
    bool Animate(float milliseconds) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ButtonControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_TogglePatternId;
    }
    ToggleState GetToggleState() const override {
        return _on ? ToggleState_On : ToggleState_Off;
    }
    void Toggle() override;
    // Moves the switch to `on` as a flip does, without calling onChange.
    void SetOn(bool on);

    // Asked before a flip with the state it would give; false keeps the
    // switch as it is.
    std::function<bool(bool)> allowChange;

private:
    bool _on;
    float _knob;
    std::function<void(bool)> _onChange;
};

} // namespace MacishType::Windows
