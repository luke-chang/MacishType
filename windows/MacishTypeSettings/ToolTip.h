#pragma once

#include "../MacishTypeUI/Core/Popup.h"
#include "../MacishTypeUI/Look/FlyoutLook.h"
#include "App.h"

namespace MacishType::Windows {

// A widget's tooltip: its text in a small panel centered over the widget,
// fading in, which the pointer goes through.
class ToolTip : public Popup {
public:
    static ToolTip &Shared();

    void Show(Widget *target);
    void Hide();

protected:
    void Draw(Canvas &canvas) override;
    PopupBacking Backing() const override { return Look::FlyoutBacking(); }
    LRESULT OnMessage(UINT message, WPARAM wParam, LPARAM lParam) override;

private:
    ToolTip();

    bool _shown = false;
    ComPtr<IDWriteTextLayout> _layout;
};

} // namespace MacishType::Windows
