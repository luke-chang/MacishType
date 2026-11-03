#pragma once

#include <functional>
#include <vector>

#include "../Core/Popup.h"
#include "../Look/FlyoutLook.h"
#include "ControlLook.h"

namespace MacishType::Windows {

// A row of a combo box's list or a menu.
struct PopupItem {
    std::wstring text;
    wchar_t glyph = 0;
    bool enabled = true;
    std::wstring shortcut;
};

// A flyout of rows to pick from, by the pointer or by the arrow keys: the
// combo box's list and the menus.
class ListFlyout : public Popup {
public:
    void Close() override;
    bool OnKey(UINT key) override;

protected:
    explicit ListFlyout(const wchar_t *className);

    // Readies the list over `owner`, closing what it has open; false when
    // the window cannot be made. `selected` is the current row, or -1.
    bool Begin(Window &owner, int anchorId, std::vector<PopupItem> items,
               int selected, bool keyboard, std::function<void(int)> onChoose);
    // Places the panel's top-left at the screen pixel, kept on the work
    // area, and shows it.
    void ShowAt(float panelLeft, float panelTop, D2D1_SIZE_F panel);

    // In epx: rows `pitch` apart from `padding` below the panel's top, each
    // fill `side` in from the panel's sides and `inset` from its slot's ends.
    struct RowMetrics {
        float pitch;
        float padding;
        float side;
        float inset;
    };
    virtual RowMetrics Rows() const = 0;
    // The row's whole share of the panel: the pointer's target and, on
    // menus, the focus ring's.
    D2D1_RECT_F SlotRect(int index) const;
    // The row's fill.
    D2D1_RECT_F RowRect(int index) const;
    virtual void DrawRow(Canvas &canvas, int index) = 0;
    // Starts the list's way in, from the clip at rest.
    virtual void Reveal() = 0;

    void OnCreated() override;
    void Draw(Canvas &canvas) override;
    PopupBacking Backing() const override { return Look::FlyoutBacking(); }
    LRESULT OnMessage(UINT message, WPARAM wParam, LPARAM lParam) override;

    bool Enabled(int index) const;
    bool HasGlyphs() const;
    float WidestText(std::wstring PopupItem::*field,
                     IDWriteTextFormat *format) const;

    std::vector<PopupItem> _items;
    int _selected = -1;
    int _hovered = -1;
    // The row the mouse button went down on, until it comes up.
    int _pressed = -1;
    // Opened from the keyboard: the focus ring sits on the current row
    // until the pointer moves over the list.
    bool _keyboard = false;
    // Clips the window's content while the list comes in.
    winrt::Windows::UI::Composition::InsetClip _reveal{nullptr};

private:
    int ItemAt(LPARAM lParam) const;
    void Choose(int index);
    // The next enabled row from `from` in `step` direction, wrapping around.
    int NextEnabled(int from, int step) const;

    std::function<void(int)> _onChoose;
};

} // namespace MacishType::Windows
