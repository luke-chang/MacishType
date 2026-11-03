#include "NavItem.h"

#include "NavigationPane.h"

namespace MacishType::Windows {

NavItem::NavItem(std::wstring page, wchar_t glyph, std::wstring badge,
                 std::wstring label, bool dimmed, bool failed)
    : pageId(std::move(page)), _text(std::move(label)), _glyph(glyph),
      _badge(std::move(badge)), _dimmed(dimmed), _failed(failed) {
    name = _text;
}

NavigationPane *NavItem::Pane() const {
    return dynamic_cast<NavigationPane *>(parent);
}

bool NavItem::IsSelected() const {
    NavigationPane *pane = Pane();
    return pane != nullptr && pane->Selected() == pageId;
}

float NavItem::Layout(float left, float top, float width) {
    bounds = D2D1::RectF(left + 16, top + 2, left + width - 4, top + 38);
    return 40;
}

void NavItem::Draw(Canvas &canvas) {
    NavigationPane *pane = Pane();
    Look::NavItemVisual visual;
    visual.glyph = _glyph;
    visual.badge = _badge;
    visual.text = _text;
    visual.language = Language();
    visual.run = labelRun;
    visual.hovered = Hovered();
    visual.pressed = Pressed();
    visual.selected = IsSelected();
    visual.dimmed = _dimmed;
    visual.failed = _failed;
    if (pane != nullptr) {
        visual.indicator = pane->IndicatorFor(pageId, Center(bounds));
    }
    Look::DrawNavItem(canvas, bounds, visual);
}

void NavItem::Activate() {
    NavigationPane *pane = Pane();
    if (pane != nullptr && pane->onInvoke) {
        std::wstring page = pageId;
        pane->onInvoke(page);
    }
}

const Widget *NavItem::TabGroup() const {
    NavigationPane *pane = Pane();
    return pane != nullptr && pane->footer != this ? pane : nullptr;
}

bool NavItem::OnKey(UINT key) {
    NavigationPane *pane = Pane();
    return pane != nullptr && FocusNeighbor(FindAll<NavItem>(pane), this, key);
}

} // namespace MacishType::Windows
