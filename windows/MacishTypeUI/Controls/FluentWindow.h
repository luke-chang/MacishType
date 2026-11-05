#pragma once

#include "../Core/Window.h"

namespace MacishType::Windows {

// A window in the Fluent look: Mica behind the content, or the flat color
// when the backdrop is turned off, a dark frame in dark mode, its title bar
// with its own caption buttons under high contrast, and the tooltips. It
// refreshes the look as the system theme changes; the app reads it once at
// its start.
class FluentWindow : public Window {
public:
    FluentWindow();
    void DrawTitleBar(Canvas &canvas, float titleLeft,
                      float titleRight) const override;

protected:
    DWM_SYSTEMBACKDROP_TYPE Backdrop() const override {
        return DWMSBT_MAINWINDOW;
    }
    void DrawBackground(Canvas &canvas) override;
    void DrawFocusRing(Canvas &canvas, D2D1_RECT_F rect,
                       float radius) const override;
    bool DarkFrame() const override;
    bool DrawsCaptionButtons() const override;
    void OnThemeChanged() override;
    void ShowTooltip(Widget *target) override;
    void HideTooltip() override;
};

} // namespace MacishType::Windows
