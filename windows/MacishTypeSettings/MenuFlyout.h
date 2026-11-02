#pragma once

#include "ListFlyout.h"

namespace MacishType::Windows {

// A menu of commands: from a button, centered on it and sliding in from its
// side, or as a text box's context menu, fading in by the pointer.
class MenuFlyout : public ListFlyout {
public:
    static MenuFlyout &Shared();

    void Open(Widget *anchor, std::vector<PopupItem> items,
              std::function<void(int)> onChoose);
    // Near the screen pixel it was asked for at, over the owner.
    void OpenContext(Window &owner, POINT screen, bool keyboard,
                     std::vector<PopupItem> items,
                     std::function<void(int)> onChoose);

protected:
    D2D1_RECT_F SlotRect(int index) const override;
    D2D1_RECT_F RowRect(int index) const override;
    void DrawRow(Canvas &canvas, int index) override;
    void Reveal() override;

private:
    MenuFlyout();
    float Padding() const;
    float TextLeft() const;

    bool _context = false;
    // A menu that fit above its button.
    bool _above = true;
};

} // namespace MacishType::Windows
