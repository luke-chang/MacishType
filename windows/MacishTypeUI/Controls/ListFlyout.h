#pragma once

#include <functional>
#include <utility>
#include <vector>

#include "../Platform/FlyoutScroller.h"
#include "ControlLook.h"
#include "FlyoutBase.h"

namespace MacishType::Windows {

// A row of a combo box's list or a menu.
struct PopupItem {
    std::wstring text;
    wchar_t glyph = 0;
    bool enabled = true;
    std::wstring shortcut;
};

// A flyout of rows to pick from, by the pointer or by the arrow keys: the
// combo box's list and the menus. Rows past the panel scroll, the way the
// host's flyouts do.
class ListFlyout : public FlyoutBase {
public:
    void Close() override;
    bool OnKey(UINT key, bool alt) override;
    void OnWheel(int delta) override;

protected:
    explicit ListFlyout(const wchar_t *className);

    // Readies the list over `owner`, closing what it has open; false when
    // the window cannot be made. `selected` is the current row, or -1.
    bool Begin(Window &owner, int anchorId, std::vector<PopupItem> items,
               int selected, bool keyboard, std::function<void(int)> onChoose);
    // Places the panel's top-left at the screen pixel, cut to the work area
    // and kept on it, and shows it scrolled to `firstRow`.
    void ShowAt(float panelLeft, float panelTop, D2D1_SIZE_F panel,
                int firstRow = 0);

    // In epx: rows `pitch` apart from `padding` below the panel's top, each
    // fill `side` in from the panel's sides and `inset` from its slot's ends.
    struct RowMetrics {
        float pitch;
        float padding;
        float side;
        float inset;
    };
    virtual RowMetrics Rows() const = 0;
    // The row's whole share of the panel, and on menus the focus ring's.
    D2D1_RECT_F SlotRect(int index) const;
    // The row's fill.
    D2D1_RECT_F RowRect(int index) const;
    virtual void DrawRow(Canvas &canvas, int index) = 0;
    // Starts the list's way in, from the clip at rest.
    virtual void Reveal() = 0;

    void OnCreated() override;
    void DrawContent(Canvas &canvas) override;
    // An enabled row's fill across its slot's height.
    int PartAt(D2D1_POINT_2F point) const override;
    void OnPartClicked(int index) override { Choose(index); }
    LRESULT OnMessage(UINT message, WPARAM wParam, LPARAM lParam) override;

    // The keyboard's row, or the current one.
    int CurrentRow() const {
        return HoveredPart() >= 0 ? HoveredPart() : _selected;
    }
    // Puts the keyboard on the row, scrolled into view.
    void MoveTo(int index);
    // The first and the last row wholly in view once the list comes to rest.
    std::pair<int, int> RowsInView() const;

    bool Enabled(int index) const;
    bool HasGlyphs() const;
    float WidestText(std::wstring PopupItem::*field,
                     IDWriteTextFormat *format) const;

    std::vector<PopupItem> _items;
    int _selected = -1;
    // Clips the window's content while the list comes in.
    winrt::Windows::UI::Composition::InsetClip _reveal{nullptr};

private:
    void Choose(int index);
    // The next enabled row from `from` in `step` direction, wrapping around.
    int NextEnabled(int from, int step) const;
    // Shows what the scroller was just told, and runs what it still has to.
    void FollowScroller();
    void Tick();
    void StopTicking();

    std::function<void(int)> _onChoose;
    FlyoutScroller _scroller;
    bool _ticking = false;
};

} // namespace MacishType::Windows
