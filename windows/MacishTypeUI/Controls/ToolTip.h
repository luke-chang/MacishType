#pragma once

#include "ControlLook.h"
#include "FlyoutBase.h"

namespace MacishType::Windows {

// A widget's tooltip: its text in a small panel centered over the widget,
// fading in, which the pointer goes through.
class ToolTip : public FlyoutBase {
public:
    static ToolTip &Shared();

    void Show(Widget *target);
    void Hide();

protected:
    void DrawContent(Canvas &canvas) override;
    LRESULT OnMessage(UINT message, WPARAM wParam, LPARAM lParam) override;

private:
    ToolTip();

    bool _shown = false;
    ComPtr<IDWriteTextLayout> _layout;
};

} // namespace MacishType::Windows
