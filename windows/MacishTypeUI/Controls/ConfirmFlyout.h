#pragma once

#include <functional>

#include "../Core/Popup.h"
#include "../Look/FlyoutLook.h"
#include "ControlLook.h"

namespace MacishType::Windows {

// A flyout under its anchor asking to confirm an action: a question, a
// detail and the action's button.
class ConfirmFlyout : public Popup {
public:
    static ConfirmFlyout &Shared();

    // The text is the UI's, but for the question's run.
    void Open(Widget *anchor, const std::wstring &question,
              const LanguageRun &questionRun, const std::wstring &detail,
              std::wstring action, std::function<void()> onConfirm);
    void Close() override;
    bool OnKey(UINT key) override;
    Widget *Anchor() const override { return FindWidget(_anchorId); }

protected:
    void Draw(Canvas &canvas) override;
    PopupBacking Backing() const override { return Look::FlyoutBacking(); }
    LRESULT OnMessage(UINT message, WPARAM wParam, LPARAM lParam) override;

private:
    ConfirmFlyout();
    D2D1_RECT_F ButtonRect() const;
    void Confirm();

    int _anchorId = 0;
    ComPtr<IDWriteTextLayout> _question;
    ComPtr<IDWriteTextLayout> _detail;
    std::wstring _action;
    std::function<void()> _onConfirm;
    // Opened from the keyboard, or Tab since: the button shows the ring.
    bool _keyboard = false;
    bool _buttonHovered = false;
    bool _buttonPressed = false;
    // It did not fit under its anchor.
    bool _above = false;
};

} // namespace MacishType::Windows
