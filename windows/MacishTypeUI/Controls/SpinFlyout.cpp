#include "SpinFlyout.h"

#include "../Core/Application.h"
#include "../Look/Metrics.h"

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
constexpr UINT_PTR c_RepeatTimer = 1;
constexpr UINT c_RepeatDelay = 250;
constexpr UINT c_RepeatInterval = 250;

} // namespace

SpinFlyout &SpinFlyout::Shared() {
    static SpinFlyout &spin =
        Application::Keep(std::unique_ptr<SpinFlyout>(new SpinFlyout()));
    return spin;
}

SpinFlyout::SpinFlyout()
    : FlyoutBase(L"MacishTypeUI.SpinFlyout", Look::c_FlyoutRadius,
                 Look::c_SmallShadow) {}

void SpinFlyout::Open(Widget *box, std::function<void(int)> onStep) {
    Window *owner = box->OwnerWindow();
    if (owner == nullptr || !Prepare(*owner)) {
        return;
    }
    _boxId = box->id;
    _onStep = std::move(onStep);
    _attached = true;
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
    RECT rect = owner->ToScreenPixels(box, box->bounds);
    if (EqualRect(&rect, &_followed) && IsWindowVisible(Hwnd())) {
        return;
    }
    _followed = rect;
    float scale = Scale();
    // The panel sits 1 inside its outline.
    Place(static_cast<float>(rect.right) + (c_Left + 1) * scale,
          static_cast<float>(rect.top) + (c_Top + 1) * scale,
          D2D1::SizeF(c_Width, c_Height), SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void SpinFlyout::FollowFor(const Widget *box) {
    if (_attached && box->id == _boxId) {
        Follow();
    }
}

void SpinFlyout::CloseFor(const Widget *box) {
    if (!_attached || box->id != _boxId) {
        return;
    }
    _attached = false;
    _onStep = nullptr;
    Close();
}

void SpinFlyout::DrawContent(Canvas &canvas) {
    for (int i = 0; i < 2; i++) {
        Look::DrawSpinButton(
            canvas, ButtonRect(i), i == 0,
            {HoveredPart() == i, PressedPart() == i, _enabled[i]});
    }
}

LRESULT SpinFlyout::OnMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    // It runs only while a button is held; it steps while the pointer is
    // over it.
    if (message == WM_TIMER && wParam == c_RepeatTimer) {
        SetTimer(Hwnd(), c_RepeatTimer, c_RepeatInterval, nullptr);
        if (PressedPart() >= 0) {
            Step(PressedPart());
        }
        return 0;
    }
    return FlyoutBase::OnMessage(message, wParam, lParam);
}

D2D1_RECT_F SpinFlyout::ButtonRect(int index) const {
    D2D1_RECT_F panel = Panel();
    float top = panel.top + c_Inset +
                (c_Button + c_ButtonGap) * static_cast<float>(index);
    return D2D1::RectF(panel.left + c_Inset, top,
                       panel.left + c_Inset + c_Button, top + c_Button);
}

int SpinFlyout::PartAt(D2D1_POINT_2F point) const {
    for (int i = 0; i < 2; i++) {
        if (Contains(ButtonRect(i), point)) {
            return i;
        }
    }
    return -1;
}

void SpinFlyout::OnPartPressed(int index) {
    SetTimer(Hwnd(), c_RepeatTimer, c_RepeatDelay, nullptr);
    Step(index);
}

void SpinFlyout::OnPressEnded() { KillTimer(Hwnd(), c_RepeatTimer); }

void SpinFlyout::Step(int index) {
    if (_onStep && _enabled[index]) {
        _onStep(index == 0 ? 1 : -1);
    }
}

} // namespace MacishType::Windows
