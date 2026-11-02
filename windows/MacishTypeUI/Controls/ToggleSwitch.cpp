#include "ToggleSwitch.h"

#include "../Look/InputLook.h"
#include "../Look/Metrics.h"
#include "../Look/Motion.h"

namespace MacishType::Windows {

ToggleSwitch::ToggleSwitch(bool on, std::function<void(bool)> onChange)
    : _on(on), _knob(on ? 1.0f : 0.0f), _onChange(std::move(onChange)) {}

float ToggleSwitch::DesiredWidth() {
    return Look::ToggleSwitchWidth(L"開啟", L"關閉");
}

void ToggleSwitch::Draw(Canvas &canvas) {
    Look::DrawToggleSwitch(canvas, bounds, _on ? L"開啟" : L"關閉", _on, _knob,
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
