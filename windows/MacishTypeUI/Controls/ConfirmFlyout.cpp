#include "ConfirmFlyout.h"

#include <algorithm>

#include "../Look/ButtonLook.h"
#include "../Look/Metrics.h"
#include "../Look/Motion.h"
#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"
#include "../UIStrings.h"

namespace MacishType::Windows {

namespace {

// Measured on the WinUI flyout confirming a removal: content padded 16, 15,
// 16, 17 and at most 320 wide, the detail 4 under the question, the button
// at least 100 wide and 16 under the detail; the outline right-aligned with
// its anchor, 4 under it. It fades in while sliding 10 down into place.
constexpr float c_PaddingLeft = 16;
constexpr float c_PaddingTop = 14;
constexpr float c_PaddingRight = 16;
constexpr float c_PaddingBottom = 17;
constexpr float c_MaxWidth = 320;
constexpr float c_DetailGap = 4;
constexpr float c_ButtonGap = 16;
constexpr float c_ButtonWidth = 100;
constexpr float c_ButtonHeight = 32;
constexpr float c_Gap = 4;
constexpr float c_Slide = 10;

float ButtonWidth(const std::wstring &action) {
    return std::max(c_ButtonWidth,
                    MeasureTextWidth(UIDevices().dwrite.Get(),
                                     Look::Font().body.Get(), action) +
                        22);
}

} // namespace

ConfirmFlyout &ConfirmFlyout::Shared() {
    static ConfirmFlyout flyout;
    return flyout;
}

ConfirmFlyout::ConfirmFlyout()
    : Popup(L"MacishTypeUI.ConfirmFlyout", Look::c_MenuShadowMargin,
            Look::c_FlyoutRadius) {}

void ConfirmFlyout::Open(Widget *anchor, const std::wstring &question,
                         const LanguageRun &questionRun,
                         const std::wstring &detail, std::wstring action,
                         std::function<void()> onConfirm) {
    Window *owner = anchor->OwnerWindow();
    if (owner == nullptr) {
        return;
    }
    owner->ClosePopup();
    owner->CancelTooltip();
    if (!Prepare(*owner)) {
        return;
    }
    _anchorId = anchor->id;
    _keyboard = owner->FocusVisible();
    _buttonHovered = false;
    _buttonPressed = false;
    _action = std::move(action);
    _onConfirm = std::move(onConfirm);
    IDWriteFactory *dwrite = UIDevices().dwrite.Get();
    float content = std::min(
        c_MaxWidth,
        std::max({MeasureTextWidth(dwrite, Look::Font().body.Get(), question,
                                   questionRun),
                  MeasureTextWidth(dwrite, Look::Font().caption.Get(), detail),
                  ButtonWidth(_action)}));
    _question =
        WrappedLayout(dwrite, question, Look::Font().body.Get(), content);
    ApplyRun(_question.Get(), questionRun);
    _detail =
        WrappedLayout(dwrite, detail, Look::Font().caption.Get(), content);
    D2D1_SIZE_F panel =
        D2D1::SizeF(c_PaddingLeft + content + c_PaddingRight,
                    c_PaddingTop + LayoutHeight(_question.Get()) + c_DetailGap +
                        LayoutHeight(_detail.Get()) + c_ButtonGap +
                        c_ButtonHeight + c_PaddingBottom);
    float scale = Scale();
    RECT anchorRect = owner->ToScreenPixels(anchor, anchor->bounds);
    RECT work = WorkArea();
    // Right-aligned outlines; the panel is one inside its outline.
    float panelLeft =
        static_cast<float>(anchorRect.right) - (panel.width + 1) * scale;
    float belowTop =
        static_cast<float>(anchorRect.bottom) + (c_Gap + 1) * scale;
    _above = belowTop + panel.height * scale > static_cast<float>(work.bottom);
    float panelTop = _above ? static_cast<float>(anchorRect.top) -
                                  (c_Gap + 1 + panel.height) * scale
                            : belowTop;
    panelLeft =
        std::clamp(panelLeft, static_cast<float>(work.left),
                   static_cast<float>(work.right) - panel.width * scale);
    panelTop =
        std::clamp(panelTop, static_cast<float>(work.top),
                   static_cast<float>(work.bottom) - panel.height * scale);
    Place(panelLeft, panelTop, panel, SWP_NOACTIVATE);
    PlaceBacking();
    Render();
    StopReveal();
    FadeIn(Look::c_FlyoutFade);
    SlideIn(c_Slide * scale * (_above ? 1.0f : -1.0f), Look::c_ConfirmSlide);
    Popup::Open();
}

void ConfirmFlyout::Close() {
    if (!IsOpen()) {
        return;
    }
    _onConfirm = nullptr;
    Popup::Close();
}

bool ConfirmFlyout::OnKey(UINT key) {
    if (key == VK_ESCAPE) {
        Close();
    } else if (key == VK_RETURN || key == VK_SPACE) {
        Confirm();
    } else if (key == VK_TAB && !_keyboard) {
        _keyboard = true;
        Render();
    }
    return true;
}

void ConfirmFlyout::Draw(Canvas &canvas) {
    const Look::Palette &colors = Look::Colors();
    D2D1_RECT_F panel = Panel();
    Look::DrawFlyoutFrame(canvas, panel, Look::c_FlyoutRadius, Extent(),
                          Look::c_MenuShadow);
    float left = panel.left + c_PaddingLeft;
    float top = panel.top + c_PaddingTop;
    canvas.Layout(_question.Get(), D2D1::Point2F(left, top),
                  colors.textPrimary);
    top += LayoutHeight(_question.Get()) + c_DetailGap;
    canvas.Layout(_detail.Get(), D2D1::Point2F(left, top),
                  colors.textSecondary);
    D2D1_RECT_F button = ButtonRect();
    Look::DrawButton(canvas, button, _action, UILanguage(), false,
                     {_buttonHovered, _buttonPressed && _buttonHovered, true});
    if (_keyboard) {
        Look::DrawFocusRing(canvas, button, 4);
    }
}

LRESULT ConfirmFlyout::OnMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_CAPTURECHANGED) {
        if (_buttonPressed) {
            _buttonPressed = false;
            Render();
        }
        return 0;
    }
    if (message != WM_MOUSEMOVE && message != WM_MOUSELEAVE &&
        message != WM_LBUTTONDOWN && message != WM_LBUTTONUP) {
        return Popup::OnMessage(message, wParam, lParam);
    }
    bool hovered = _buttonHovered;
    bool pressed = _buttonPressed;
    bool keyboard = _keyboard;
    bool over = Contains(ButtonRect(), ToEpx(lParam));
    switch (message) {
    case WM_LBUTTONDOWN:
        if (over) {
            _buttonPressed = true;
            _keyboard = false;
            SetCapture(Hwnd());
        }
        break;
    case WM_LBUTTONUP: {
        bool chosen = _buttonPressed && over;
        _buttonPressed = false;
        if (GetCapture() == Hwnd()) {
            ReleaseCapture();
        }
        if (chosen) {
            Confirm();
            return 0;
        }
        break;
    }
    case WM_MOUSELEAVE:
        over = false;
        break;
    }
    _buttonHovered = over;
    if (_buttonHovered != hovered || _buttonPressed != pressed ||
        _keyboard != keyboard) {
        Render();
    }
    if (message == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, Hwnd(), 0};
        TrackMouseEvent(&track);
    }
    return 0;
}

D2D1_RECT_F ConfirmFlyout::ButtonRect() const {
    D2D1_RECT_F panel = Panel();
    float right = panel.right - c_PaddingRight;
    float bottom = panel.bottom - c_PaddingBottom;
    return D2D1::RectF(right - ButtonWidth(_action), bottom - c_ButtonHeight,
                       right, bottom);
}

void ConfirmFlyout::Confirm() {
    auto onConfirm = std::move(_onConfirm);
    Close();
    if (onConfirm) {
        onConfirm();
    }
}

} // namespace MacishType::Windows
