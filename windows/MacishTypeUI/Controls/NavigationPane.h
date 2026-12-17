#pragma once

#include <functional>
#include <optional>
#include <string>

#include "../Look/NavigationLook.h"
#include "ControlLook.h"

namespace MacishType::Windows {

class NavItem;

// NavigationView's pane of items: its menu items stacked from the top and a
// footer item at the bottom. It holds which page's item is selected and
// moves the selection indicator from item to item.
class NavigationPane : public Widget {
public:
    float Layout(float left, float top, float width) override;
    // The selection indicator's move.
    bool Animate(float milliseconds) override;
    CONTROLTYPEID ControlType() const override { return UIA_ListControlTypeId; }

    // Selects the item of the page, the indicator moving to it from the one
    // selected before.
    void Select(const std::wstring &pageId);
    const std::wstring &Selected() const { return _selected; }
    // The item of the page; null when there is none.
    NavItem *ItemOf(const std::wstring &pageId);
    // Where the indicator reaches in the item of the page, centered at
    // `middle`; none when that item shows none.
    std::optional<Look::IndicatorSpan> IndicatorFor(const std::wstring &pageId,
                                                    float middle) const;

    Widget *footer = nullptr;
    // An item was invoked.
    std::function<void(const std::wstring &pageId)> onInvoke;

private:
    // The WinUI NavigationView's indicator move, as measured: for the first
    // third the indicator stretches from the old item toward the new one,
    // anchored at its old end; for the rest it shrinks into the new item,
    // anchored at its new end, while the old item's copy fades. Each item
    // clips its own copy, so the stretch shows as a short grow in the old
    // item and the shrink as a short one in the new.
    struct IndicatorMove {
        // To the selected item.
        std::wstring from;
        float fromCenter = 0;
        float toCenter = 0;
        float elapsed = 0;
        bool active = false;
    };

    std::wstring _selected;
    IndicatorMove _move;
};

} // namespace MacishType::Windows
