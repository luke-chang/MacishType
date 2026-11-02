#pragma once

#include "ControlLook.h"
#include "GlyphButton.h"

namespace MacishType::Windows {

// The TitleBar control's pane button. Its lines squeeze while it is held
// and spring back on release, as AnimatedGlobalNavigationButtonVisualSource
// draws them, and it dims with the window's title.
class PaneToggle : public GlyphButton {
public:
    using GlyphButton::GlyphButton;
    void OnPress(D2D1_POINT_2F point) override;
    void OnRelease(bool inside) override;
    // WinUI's pane button loses its hover as the pane opens, until the
    // pointer moves again.
    bool KeepsHoverAfterRelease() const override;
    bool Animate(float milliseconds) override;
    void Draw(Canvas &canvas) override;

private:
    bool _held = false;
    bool _moving = false;
    float _clock = 0;
    float _from = 1;
    float _squeeze = 1;
};

} // namespace MacishType::Windows
