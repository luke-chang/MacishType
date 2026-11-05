#pragma once

#include <functional>

#include "ControlLook.h"
#include "FlyoutBase.h"

namespace MacishType::Windows {

// A number box's spin buttons: a flyout beside the box while it has the
// focus, its buttons repeating while held. Not its owner's popup: it stays
// up through other popups and closes with the box's focus.
class SpinFlyout : public FlyoutBase {
public:
    static SpinFlyout &Shared();

    // `onStep` gets +1 or -1.
    void Open(Widget *box, std::function<void(int)> onStep);
    void Update(bool upEnabled, bool downEnabled);
    // Follows the box after it moved, if it is the box's.
    void FollowFor(const Widget *box);
    // Closes it if it is the box's.
    void CloseFor(const Widget *box);

protected:
    void DrawContent(Canvas &canvas) override;
    int PartAt(D2D1_POINT_2F point) const override;
    bool CanPress(int index) const override { return _enabled[index]; }
    void OnPartPressed(int index) override;
    void OnPressEnded() override;
    LRESULT OnMessage(UINT message, WPARAM wParam, LPARAM lParam) override;

private:
    SpinFlyout();
    void Follow();
    D2D1_RECT_F ButtonRect(int index) const;
    void Step(int index);

    int _boxId = 0;
    bool _attached = false;
    // Where its box was on the screen when it last followed.
    RECT _followed{};
    // 0 is the up button, 1 the down one.
    bool _enabled[2] = {true, true};
    std::function<void(int)> _onStep;
};

} // namespace MacishType::Windows
