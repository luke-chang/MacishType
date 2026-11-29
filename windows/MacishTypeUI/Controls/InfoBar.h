#pragma once

#include <string>

#include "../Look/CardLook.h"
#include "ControlLook.h"

namespace MacishType::Windows {

// A WinUI InfoBar that stays open: the severity's badge, a title, a
// message and an action, on one row when they fit there unwrapped and
// stacked otherwise.
class InfoBar : public Widget {
public:
    InfoBar(Look::InfoBarSeverity severity, std::wstring title,
            std::wstring message, std::unique_ptr<Widget> action);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_StatusBarControlTypeId;
    }

private:
    Look::InfoBarSeverity _severity;
    std::wstring _title;
    std::wstring _message;
    Widget *_action = nullptr;
    ComPtr<IDWriteTextLayout> _titleLayout;
    ComPtr<IDWriteTextLayout> _messageLayout;
    D2D1_POINT_2F _titleAt{};
    D2D1_POINT_2F _messageAt{};
};

} // namespace MacishType::Windows
