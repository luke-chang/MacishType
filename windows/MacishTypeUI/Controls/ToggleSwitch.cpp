#include "ToggleSwitch.h"

#include "../Look/InputLook.h"
#include "../Look/Metrics.h"
#include "../Look/Motion.h"
#include "../UIStrings.h"

namespace MacishType::Windows {

namespace {

// Read once: the string tables answer in one language for the process.
const std::wstring &Label(bool on) {
    static const std::wstring onLabel = LoadResourceString(IDS_UI_ON);
    static const std::wstring offLabel = LoadResourceString(IDS_UI_OFF);
    return on ? onLabel : offLabel;
}

} // namespace

ToggleSwitch::ToggleSwitch(bool on, std::function<void(bool)> onChange)
    : _on(on), _knob(on ? 1.0f : 0.0f), _onChange(std::move(onChange)) {}

float ToggleSwitch::DesiredWidth() {
    return Look::ToggleSwitchWidth(Label(true), Label(false));
}

void ToggleSwitch::Draw(Canvas &canvas) {
    Look::DrawToggleSwitch(canvas, bounds, Label(_on), _on, _knob,
                           VisualOf(*this));
}

void ToggleSwitch::Toggle() {
    ToggleState before = GetToggleState();
    _on = !_on;
    StartAnimation();
    Invalidate();
    if (_onChange) {
        _onChange(_on);
    }
    RaiseToggleChanged(this, before, GetToggleState());
}

bool ToggleSwitch::Animate(float milliseconds) {
    return Approach(_knob, _on ? 1.0f : 0.0f,
                    milliseconds / Look::c_ToggleMilliseconds);
}

} // namespace MacishType::Windows
