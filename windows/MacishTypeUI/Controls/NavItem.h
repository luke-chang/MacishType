#pragma once

#include <string>

#include "ControlLook.h"

namespace MacishType::Windows {

class NavigationPane;

// An item of a NavigationPane, selecting a page: a glyph, or a badge's first
// character, and a label; dimmed for what is turned off, and marked when it
// failed.
class NavItem : public Widget {
public:
    NavItem(std::wstring page, wchar_t glyph, std::wstring badge,
            std::wstring label, bool dimmed, bool failed);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ListItemControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_SelectionItemPatternId ||
               pattern == UIA_InvokePatternId;
    }
    bool IsSelected() const override;
    // The menu items take a single Tab stop, preferring the selected one;
    // the footer item is a stop of its own.
    const Widget *TabGroup() const override;
    bool PreferredTabStop() const override { return IsSelected(); }
    // The arrows move among all the items, the footer's too.
    const Widget *ArrowGroup() const override;
    // The ring lies inside the item's whole row, as NavigationViewItem's.
    D2D1_RECT_F FocusBounds() const override {
        return D2D1::RectF(bounds.left - 13, bounds.top + 1, bounds.right + 1,
                           bounds.bottom - 1);
    }
    float FocusRadius() const override { return 2; }

    std::wstring pageId;
    // Part of the label in a language of its own, such as an engine's name;
    // the badge follows it.
    LanguageRun labelRun;

private:
    NavigationPane *Pane() const;

    std::wstring _text;
    wchar_t _glyph;
    std::wstring _badge;
    bool _dimmed;
    bool _failed;
};

} // namespace MacishType::Windows
