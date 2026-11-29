#pragma once

#include <functional>

#include "ControlLook.h"
#include "FlyoutBase.h"

namespace MacishType::Windows {

// A flyout under its anchor asking to confirm an action: a question, a
// detail and the action's button.
class ConfirmFlyout : public FlyoutBase {
public:
    static ConfirmFlyout &Shared();

    // The text is the UI's, but for the question's run.
    void Open(Widget *anchor, const std::wstring &question,
              const LanguageRun &questionRun, const std::wstring &detail,
              std::wstring action, std::function<void()> onConfirm);
    void Close() override;
    bool OnKey(UINT key, bool alt) override;

protected:
    void DrawContent(Canvas &canvas) override;
    int PartAt(D2D1_POINT_2F point) const override {
        return Contains(ButtonRect(), point) ? 0 : -1;
    }
    void OnPartPressed(int) override { _keyboard = false; }
    void OnPartClicked(int) override { Confirm(); }

private:
    ConfirmFlyout();
    D2D1_RECT_F ButtonRect() const;
    void Confirm();

    ComPtr<IDWriteTextLayout> _question;
    ComPtr<IDWriteTextLayout> _detail;
    std::wstring _action;
    float _buttonWidth = 0;
    std::function<void()> _onConfirm;
    // Opened from the keyboard, or Tab since: the button shows the ring.
    bool _keyboard = false;
    // It did not fit under its anchor.
    bool _above = false;
};

} // namespace MacishType::Windows
