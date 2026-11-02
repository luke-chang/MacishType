#include "MenuFlyout.h"

#include <algorithm>

#include "../MacishTypeUI/Look/Metrics.h"
#include "../MacishTypeUI/Look/Motion.h"
namespace MacishType::Windows {

namespace {

// Measured on the WinUI menu flyout: rows 32 apart, each a fill inset 2 at
// both ends and 4 from the panel's sides, 2 of padding at both ends, icons
// 15 and text 43 in from the panel's inner edge (16 without icons), and at
// least 96 wide inside.
constexpr float c_RowPitch = 32;
constexpr float c_RowInset = 2;
constexpr float c_RowSide = 4;
constexpr float c_Padding = 2;
constexpr float c_TextLeft = 43;
constexpr float c_PlainTextLeft = 16;
constexpr float c_MinWidth = 96;
// A menu opens 4 away from its button, centered on it, and slides half its
// height into place from behind an edge 18.5 past the panel.
constexpr float c_Gap = 4;
constexpr float c_ClipEdge = 18.5f;
// Measured on a WinUI text box's context menu: the menus' rows with 3 of
// padding at both ends, icons 16 and text 43.5 in, at least 156 wide inside,
// shortcuts in caption type ending 16 from the right; its outline's top-left
// 4.5 right of and 2 below the pointer. It fades in where it opens.
constexpr float c_ContextPadding = 3;
constexpr float c_ContextTextLeft = 42.5f;
constexpr float c_ContextMinWidth = 156;
constexpr float c_ContextShortcutGap = 24;
constexpr float c_ContextOffsetY = 2;

} // namespace

MenuFlyout &MenuFlyout::Shared() {
    static MenuFlyout menu;
    return menu;
}

MenuFlyout::MenuFlyout() : ListFlyout(L"MacishTypeUI.MenuFlyout") {}

void MenuFlyout::Open(Widget *anchor, std::vector<PopupItem> items,
                      std::function<void(int)> onChoose) {
    Window *owner = anchor->OwnerWindow();
    if (owner == nullptr ||
        !Begin(*owner, anchor->id, std::move(items), -1, owner->FocusVisible(),
               std::move(onChoose))) {
        return;
    }
    _context = false;
    float scale = Scale();
    RECT anchorRect = owner->ToScreenPixels(anchor, anchor->bounds);
    float widest = WidestText(&PopupItem::text, Look::Font().body.Get());
    D2D1_SIZE_F panel = D2D1::SizeF(
        std::max(c_MinWidth, TextLeft() + widest + Look::c_MenuTextRight),
        2 * c_Padding + c_RowPitch * static_cast<float>(_items.size()));
    // The gap is measured from the outline, one outside the panel.
    float anchorCenter =
        static_cast<float>(anchorRect.left + anchorRect.right) / 2;
    float panelLeft = anchorCenter - panel.width * scale / 2;
    float aboveTop =
        static_cast<float>(anchorRect.top) - (c_Gap + 1 + panel.height) * scale;
    _above = aboveTop - scale >= static_cast<float>(WorkArea().top);
    float panelTop =
        _above ? aboveTop
               : static_cast<float>(anchorRect.bottom) + (c_Gap + 1) * scale;
    ShowAt(panelLeft, panelTop, panel);
}

void MenuFlyout::OpenContext(Window &owner, POINT screen, bool keyboard,
                             std::vector<PopupItem> items,
                             std::function<void(int)> onChoose) {
    if (!Begin(owner, 0, std::move(items), -1, keyboard, std::move(onChoose))) {
        return;
    }
    _context = true;
    float widest = WidestText(&PopupItem::text, Look::Font().body.Get());
    float shortcuts =
        WidestText(&PopupItem::shortcut, Look::Font().caption.Get());
    float right = shortcuts > 0 ? c_ContextShortcutGap + shortcuts +
                                      Look::c_MenuShortcutRight
                                : Look::c_MenuTextRight;
    D2D1_SIZE_F panel = D2D1::SizeF(
        std::max(c_ContextMinWidth, TextLeft() + widest + right),
        2 * c_ContextPadding + c_RowPitch * static_cast<float>(_items.size()));
    float scale = Scale();
    // The outline's corner sits at the point, one outside the panel.
    float panelLeft = static_cast<float>(screen.x) + scale;
    float panelTop =
        static_cast<float>(screen.y) + (c_ContextOffsetY + 1) * scale;
    RECT work = WorkArea();
    if (panelTop + panel.height * scale > static_cast<float>(work.bottom)) {
        panelTop = static_cast<float>(screen.y) -
                   (c_ContextOffsetY + 1 + panel.height) * scale;
    }
    if (panelLeft + panel.width * scale > static_cast<float>(work.right)) {
        panelLeft = static_cast<float>(screen.x) - (1 + panel.width) * scale;
    }
    ShowAt(panelLeft, panelTop, panel);
}

float MenuFlyout::Padding() const {
    return _context ? c_ContextPadding : c_Padding;
}

float MenuFlyout::TextLeft() const {
    if (!HasGlyphs()) {
        return c_PlainTextLeft;
    }
    return _context ? c_ContextTextLeft : c_TextLeft;
}

D2D1_RECT_F MenuFlyout::SlotRect(int index) const {
    D2D1_RECT_F panel = Panel();
    float top = panel.top + Padding() + c_RowPitch * static_cast<float>(index);
    return D2D1::RectF(panel.left, top, panel.right, top + c_RowPitch);
}

D2D1_RECT_F MenuFlyout::RowRect(int index) const {
    D2D1_RECT_F slot = SlotRect(index);
    return D2D1::RectF(slot.left + c_RowSide, slot.top + c_RowInset,
                       slot.right - c_RowSide, slot.bottom - c_RowInset);
}

void MenuFlyout::DrawRow(Canvas &canvas, int index) {
    const PopupItem &item = _items[static_cast<size_t>(index)];
    Look::ListRowVisual visual;
    visual.text = item.text;
    visual.glyph = item.glyph;
    visual.shortcut = item.shortcut;
    visual.enabled = item.enabled;
    visual.hovered = index == _hovered;
    visual.pressed = index == _pressed;
    visual.keyboard = _keyboard;
    D2D1_RECT_F slot = SlotRect(index);
    Look::DrawMenuRow(canvas, slot, RowRect(index), slot.left + TextLeft(),
                      visual);
}

// A menu slides in whole, labels and all, past a fixed edge; the context
// menu fades in.
void MenuFlyout::Reveal() {
    if (_context) {
        FadeIn(Look::c_FlyoutFade);
        return;
    }
    float scale = Scale();
    float edge = (Look::c_MenuShadowMargin - c_ClipEdge) * scale;
    _reveal.TopInset(_above ? 0.0f : edge);
    _reveal.BottomInset(_above ? edge : 0.0f);
    SlideIn((Panel().bottom - Panel().top + 2) / 2 * scale *
                (_above ? 1.0f : -1.0f),
            Look::c_MenuSlide);
}

} // namespace MacishType::Windows
