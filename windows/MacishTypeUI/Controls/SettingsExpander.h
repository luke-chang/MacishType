#pragma once

#include <string>

#include "../Look/Metrics.h"
#include "ControlLook.h"

namespace MacishType::Windows {

class SettingsExpander : public Widget {
public:
    // `bitmap`, when given, hands out the picture shown in place of the icon
    // each time the header is drawn.
    SettingsExpander(wchar_t icon, ID2D1Bitmap *(*bitmap)(),
                     std::wstring header, std::wstring description,
                     std::unique_ptr<Widget> headerControl, bool expanded);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool HitSelf(D2D1_POINT_2F point) const override;
    bool Focusable() const override { return true; }
    void Activate() override { SetExpanded(!_expanded); }
    bool Animate(float milliseconds) override;
    bool ItemsVisible() const { return _expanded || _collapsing; }
    // The items slide in from under the header and show only below it, so
    // nothing of them while collapsed.
    D2D1_POINT_2F ChildOffset(const Widget *child) const override;
    std::optional<D2D1_RECT_F> ChildClip(const Widget *child) const override;
    D2D1_RECT_F FocusBounds() const override {
        return D2D1::RectF(bounds.left, bounds.top, bounds.right,
                           bounds.top + _headerHeight);
    }
    CONTROLTYPEID ControlType() const override {
        return UIA_GroupControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_ExpandCollapsePatternId;
    }
    ExpandCollapseState GetExpandState() const override {
        return _expanded ? ExpandCollapseState_Expanded
                         : ExpandCollapseState_Collapsed;
    }
    void SetExpanded(bool expanded) override;
    Widget *AddItem(std::unique_ptr<Widget> item);

private:
    // How far the items have slid in, 0 to 1.
    float Shown() const;
    float IconSpace() const {
        return _bitmap != nullptr ? 48.0f
               : _icon            ? Look::c_CardIconSpace
                                  : 0.0f;
    }
    wchar_t _icon;
    ID2D1Bitmap *(*_bitmap)();
    std::wstring _header;
    std::wstring _description;
    Widget *_headerControl = nullptr;
    Widget *_content = nullptr;
    bool _expanded;
    // The content slides in from above as the WinUI expander's does: the
    // layout takes the full height at once on expand and gives it back only
    // once the slide out has finished.
    bool _collapsing = false;
    float _progress;
    float _headerHeight = 68;
    float _itemsHeight = 0;
    Look::TextPair _text;
};

} // namespace MacishType::Windows
