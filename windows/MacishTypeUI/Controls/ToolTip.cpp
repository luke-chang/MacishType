#include "ToolTip.h"

#include <algorithm>

#include "../Look/Motion.h"
#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"

namespace MacishType::Windows {

namespace {

// Measured on the WinUI tooltip: caption type padded 9, 6, 9, 8 in a panel
// at most 320 wide with corners of 4, centered 4.5 above its target; it
// fades in and lets the pointer through.
constexpr float c_PaddingX = 9;
constexpr float c_PaddingTop = 6;
constexpr float c_PaddingBottom = 8;
constexpr float c_MaxWidth = 320;
constexpr float c_Radius = 4;
constexpr float c_Gap = 4.5f;
constexpr float c_Margin = 16;

} // namespace

ToolTip &ToolTip::Shared() {
    static ToolTip tooltip;
    return tooltip;
}

ToolTip::ToolTip() : Popup(L"MacishTypeUI.ToolTip", c_Margin, c_Radius) {}

void ToolTip::Show(Widget *target) {
    const std::wstring text = target->TooltipText();
    Hide();
    Window *owner = target->OwnerWindow();
    if (owner == nullptr || !Prepare(*owner) || text.empty()) {
        return;
    }
    float scale = Scale();
    IDWriteFactory *dwrite = UIDevices().dwrite.Get();
    IDWriteTextFormat *format = Look::Font(target->Language()).caption.Get();
    float textWidth = std::min(MeasureTextWidth(dwrite, format, text),
                               c_MaxWidth - 2 * c_PaddingX - 2);
    _layout = WrappedLayout(dwrite, text, format, textWidth + 0.5f);
    D2D1_SIZE_F panel = D2D1::SizeF(textWidth + 2 * c_PaddingX,
                                    LayoutHeight(_layout.Get()) + c_PaddingTop +
                                        c_PaddingBottom);
    RECT anchor = owner->ToScreenPixels(target, target->bounds);
    RECT work = WorkArea();
    float panelLeft = static_cast<float>(anchor.left + anchor.right) / 2 -
                      panel.width * scale / 2;
    float panelTop =
        static_cast<float>(anchor.top) - (c_Gap + 1 + panel.height) * scale;
    if (panelTop < static_cast<float>(work.top)) {
        panelTop = static_cast<float>(anchor.bottom) + (c_Gap + 1) * scale;
    }
    panelLeft =
        std::clamp(panelLeft, static_cast<float>(work.left),
                   static_cast<float>(work.right) - panel.width * scale);
    Place(panelLeft, panelTop, panel, SWP_NOACTIVATE);
    PlaceBacking();
    Render();
    FadeIn(Look::c_ToolTipFade);
    ShowWindow(Hwnd(), SW_SHOWNOACTIVATE);
    _shown = true;
}

void ToolTip::Hide() {
    if (!_shown) {
        return;
    }
    _shown = false;
    Close();
}

void ToolTip::Draw(Canvas &canvas) {
    D2D1_RECT_F panel = Panel();
    Look::DrawFlyoutFrame(canvas, panel, c_Radius, Extent(),
                          Look::c_SmallShadow);
    canvas.Layout(
        _layout.Get(),
        D2D1::Point2F(panel.left + c_PaddingX, panel.top + c_PaddingTop),
        Look::Colors().textPrimary);
}

LRESULT ToolTip::OnMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    return message == WM_NCHITTEST ? HTTRANSPARENT
                                   : Popup::OnMessage(message, wParam, lParam);
}

} // namespace MacishType::Windows
