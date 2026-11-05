#include "FluentWindow.h"

#include "../Look/Metrics.h"
#include "../Look/Primitives.h"
#include "../Look/WindowLook.h"
#include "ToolTip.h"

namespace MacishType::Windows {

FluentWindow::FluentWindow() {
    titleBarHeight = Look::c_TitleBarHeight;
    captionButtonWidth = Look::c_CaptionButtonWidth;
}

void FluentWindow::DrawTitleBar(Canvas &canvas, float titleLeft,
                                float titleRight) const {
    Look::TitleBarVisual visual;
    visual.title = Title();
    visual.titleLeft = titleLeft;
    visual.titleRight = titleRight;
    visual.active = Active();
    visual.zoomed = IsZoomed(Hwnd()) != FALSE;
    visual.width = ClientWidth();
    visual.captionHot = CaptionHot();
    visual.captionHeld = CaptionHeld();
    Look::DrawTitleBar(canvas, visual);
}

void FluentWindow::DrawBackground(Canvas &canvas) {
    DWM_SYSTEMBACKDROP_TYPE backdrop = Backdrop();
    Look::DrawWindowBackground(
        canvas, D2D1::RectF(0, 0, ClientWidth(), ClientHeight()),
        backdrop != DWMSBT_AUTO && backdrop != DWMSBT_NONE);
}

void FluentWindow::DrawFocusRing(Canvas &canvas, D2D1_RECT_F rect,
                                 float radius) const {
    Look::DrawFocusRing(canvas, rect, radius);
}

bool FluentWindow::DarkFrame() const { return Look::Dark(); }

bool FluentWindow::DrawsCaptionButtons() const {
    return Look::DrawsCaptionButtons();
}

void FluentWindow::OnThemeChanged() { Look::Refresh(); }

void FluentWindow::ShowTooltip(Widget *target) {
    ToolTip::Shared().Show(target);
}

void FluentWindow::HideTooltip() { ToolTip::Shared().Hide(); }

} // namespace MacishType::Windows
