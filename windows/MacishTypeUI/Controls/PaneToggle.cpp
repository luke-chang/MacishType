#include "PaneToggle.h"

#include <algorithm>

#include "../Look/ButtonLook.h"
#include "../Look/Metrics.h"
#include "../Look/Motion.h"
#include "NavigationView.h"

namespace MacishType::Windows {

void PaneToggle::OnPress(D2D1_POINT_2F) {
    _held = true;
    _moving = true;
    _clock = 0;
    StartAnimation();
}

void PaneToggle::OnRelease(bool inside) {
    _held = false;
    _moving = true;
    _clock = 0;
    _from = _squeeze;
    StartAnimation();
    GlyphButton::OnRelease(inside);
}

bool PaneToggle::Animate(float milliseconds) {
    if (!_moving) {
        return false;
    }
    _clock += milliseconds;
    float t = 0;
    if (_held) {
        t = std::min(1.0f, _clock / Look::c_SqueezeMilliseconds);
        _squeeze = 1 - (1 - Look::c_SqueezedWidth) * Look::Squeeze(t);
    } else {
        t = std::min(1.0f, _clock / Look::c_SpringMilliseconds);
        _squeeze = _from + (1 - _from) * Look::Spring(t);
    }
    _moving = t < 1;
    return _moving;
}

void PaneToggle::Draw(Canvas &canvas) {
    Window *window = OwnerWindow();
    Look::DrawPaneToggle(canvas, bounds, Glyph(), VisualOf(*this),
                         window == nullptr || window->Active(), _squeeze);
}

bool PaneToggle::KeepsHoverAfterRelease() const {
    auto *navigation = dynamic_cast<const NavigationView *>(parent);
    return navigation == nullptr || !navigation->PaneOpen();
}

} // namespace MacishType::Windows
