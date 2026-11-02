#include "SpinFlyout.h"

namespace MacishType::Windows {

namespace {

// Measured on the WinUI number box: a 48 by 88 panel inside its outline,
// the outline 5 left of the box's right edge and 37 above its top, holding
// two 36 square buttons 6 in from its edges and 4 apart; its shadow is a
// shallower blur than the menus'. The buttons repeat while held.
constexpr float c_Width = 48;
constexpr float c_Height = 88;
constexpr float c_Left = -5;
constexpr float c_Top = -37;
constexpr float c_Button = 36;
constexpr float c_Inset = 6;
constexpr float c_ButtonGap = 4;
constexpr float c_Margin = 16;
constexpr UINT_PTR c_RepeatTimer = 1;
constexpr UINT c_RepeatDelay = 250;
constexpr UINT c_RepeatInterval = 250;

} // namespace

SpinFlyout &SpinFlyout::Shared() {
    static SpinFlyout spin;
    return spin;
}

SpinFlyout::SpinFlyout()
    : Popup(L"MacishTypeUI.SpinFlyout", c_Margin, c_FlyoutRadius) {}

void SpinFlyout::Open(Widget *box, std::function<void(int)> onStep) {
    Window *owner = box->OwnerWindow();
    if (owner == nullptr || !Prepare(*owner)) {
        return;
    }
    _boxId = box->id;
    _onStep = std::move(onStep);
    _attached = true;
    _hovered = -1;
    _pressed = -1;
    // Sized before the first frame, so the swap chain matches the window.
    Place(0, 0, D2D1::SizeF(c_Width, c_Height),
          SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    PlaceBacking();
    Render();
    Follow();
}

void SpinFlyout::Update(bool upEnabled, bool downEnabled) {
    if (_enabled[0] == upEnabled && _enabled[1] == downEnabled) {
        return;
    }
    _enabled[0] = upEnabled;
    _enabled[1] = downEnabled;
    if (_attached) {
        Render();
    }
}

void SpinFlyout::Follow() {
    if (!_attached) {
        return;
    }
    Widget *box = FindWidget(_boxId);
    HWND edit = box != nullptr ? box->FocusWindow() : nullptr;
    Window *owner = box != nullptr ? box->OwnerWindow() : nullptr;
    if (edit == nullptr || owner == nullptr || !IsWindowVisible(edit)) {
        ShowWindow(Hwnd(), SW_HIDE);
        return;
    }
    float scale = Scale();
    RECT rect = owner->ToScreenPixels(box, box->bounds);
    // The panel sits 1 inside its outline.
    Place(static_cast<float>(rect.right) + (c_Left + 1) * scale,
          static_cast<float>(rect.top) + (c_Top + 1) * scale,
          D2D1::SizeF(c_Width, c_Height), SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void SpinFlyout::CloseFor(const Widget *box) {
    if (!_attached || box->id != _boxId) {
        return;
    }
    _attached = false;
    _onStep = nullptr;
    _pressed = -1;
    if (Hwnd() != nullptr) {
        KillTimer(Hwnd(), c_RepeatTimer);
    }
    Close();
}

void SpinFlyout::Draw(Canvas &canvas) {
    const Palette &colors = Colors();
    DrawFlyoutFrame(canvas, Panel(), c_FlyoutRadius, Extent(), c_SmallShadow);
    for (int i = 0; i < 2; i++) {
        D2D1_RECT_F button = ButtonRect(i);
        bool hot = _enabled[i] && _hovered == i;
        bool held = hot && _pressed == i;
        D2D1_COLOR_F ink = !_enabled[i] ? colors.textDisabled
                           : held       ? colors.textTertiary
                                        : colors.textSecondary;
        if (HighContrast()) {
            const SystemColors &s = colors.system;
            ink = !_enabled[i] ? s.grayText
                  : hot        ? s.highlightText
                               : s.buttonText;
        }
        SubtleFill(canvas, button, held, hot);
        canvas.Glyph(i == 0 ? L'\xE70E' : L'\xE70D', Font().glyph16.Get(),
                     button, ink);
    }
}

LRESULT SpinFlyout::OnMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_MOUSEMOVE: {
        int index = ButtonAt(lParam);
        if (_pressed >= 0 && index != _pressed) {
            index = -1;
        }
        if (index != _hovered) {
            _hovered = index;
            Render();
        }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, Hwnd(), 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (_pressed < 0 && _hovered >= 0) {
            _hovered = -1;
            Render();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        int index = ButtonAt(lParam);
        if (index >= 0 && _enabled[index]) {
            _pressed = index;
            _hovered = index;
            SetCapture(Hwnd());
            Step(index);
            SetTimer(Hwnd(), c_RepeatTimer, c_RepeatDelay, nullptr);
            Render();
        }
        return 0;
    }
    case WM_TIMER:
        if (wParam == c_RepeatTimer && _pressed >= 0) {
            if (_hovered == _pressed) {
                Step(_pressed);
            }
            SetTimer(Hwnd(), c_RepeatTimer, c_RepeatInterval, nullptr);
        }
        return 0;
    case WM_LBUTTONUP:
        _pressed = -1;
        KillTimer(Hwnd(), c_RepeatTimer);
        if (GetCapture() == Hwnd()) {
            ReleaseCapture();
        }
        _hovered = ButtonAt(lParam);
        Render();
        return 0;
    case WM_CAPTURECHANGED:
        if (_pressed >= 0) {
            _pressed = -1;
            KillTimer(Hwnd(), c_RepeatTimer);
            Render();
        }
        return 0;
    }
    return Popup::OnMessage(message, wParam, lParam);
}

D2D1_RECT_F SpinFlyout::ButtonRect(int index) const {
    D2D1_RECT_F panel = Panel();
    float top = panel.top + c_Inset +
                (c_Button + c_ButtonGap) * static_cast<float>(index);
    return D2D1::RectF(panel.left + c_Inset, top,
                       panel.left + c_Inset + c_Button, top + c_Button);
}

int SpinFlyout::ButtonAt(LPARAM lParam) const {
    D2D1_POINT_2F point = ToEpx(lParam);
    for (int i = 0; i < 2; i++) {
        if (Contains(ButtonRect(i), point)) {
            return i;
        }
    }
    return -1;
}

void SpinFlyout::Step(int index) {
    if (_onStep && _enabled[index]) {
        _onStep(index == 0 ? 1 : -1);
    }
}

} // namespace MacishType::Windows
