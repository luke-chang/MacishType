#include "MenuFlyout.h"

#include <algorithm>
#include <chrono>

namespace MacishType::Windows {

namespace {

using namespace std::chrono_literals;

// Measured on the WinUI menu flyout: rows 32 apart, each a fill inset 2 at
// both ends and 4 from the panel's sides, 2 of padding at both ends, icons
// 15 and text 43 in from the panel's inner edge (16 without icons), and at
// least 96 wide inside.
constexpr float c_RowPitch = 32;
constexpr float c_RowInset = 2;
constexpr float c_RowSide = 4;
constexpr float c_Padding = 2;
constexpr float c_IconLeft = 15;
constexpr float c_TextLeft = 43;
constexpr float c_PlainTextLeft = 16;
constexpr float c_TextRight = 15;
constexpr float c_MinWidth = 96;
// A menu opens 4 away from its button, centered on it, and slides half its
// height into place from behind an edge 18.5 past the panel.
constexpr float c_Gap = 4;
constexpr float c_ClipEdge = 18.5f;
constexpr auto c_SlideDuration = 260ms;
// Measured on a WinUI text box's context menu: the menus' rows with 3 of
// padding at both ends, icons 16 and text 43.5 in, at least 156 wide inside,
// shortcuts in caption type ending 16 from the right; its outline's top-left
// 4.5 right of and 2 below the pointer. It fades in where it opens.
constexpr float c_ContextPadding = 3;
constexpr float c_ContextTextLeft = 42.5f;
constexpr float c_ContextMinWidth = 156;
constexpr float c_ContextShortcutRight = 16;
constexpr float c_ContextShortcutGap = 24;
constexpr float c_ContextOffsetY = 2;
constexpr auto c_FadeDuration = 83ms;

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
    float widest = WidestText(&PopupItem::text, Font().body.Get());
    D2D1_SIZE_F panel = D2D1::SizeF(
        std::max(c_MinWidth, TextLeft() + widest + c_TextRight),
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
    float widest = WidestText(&PopupItem::text, Font().body.Get());
    float shortcuts = WidestText(&PopupItem::shortcut, Font().caption.Get());
    float right = shortcuts > 0 ? c_ContextShortcutGap + shortcuts +
                                      c_ContextShortcutRight
                                : c_TextRight;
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
    const Palette &colors = Colors();
    const PopupItem &item = _items[static_cast<size_t>(index)];
    D2D1_RECT_F slot = SlotRect(index);
    // The keyboard's row gets the ring alone; a held row is lighter than a
    // hovered one, its text unchanged.
    bool held = index == _pressed && index == _hovered;
    bool lit = held || (index == _hovered && item.enabled && !_keyboard);
    D2D1_COLOR_F ink = item.enabled ? colors.textPrimary : colors.textDisabled;
    D2D1_COLOR_F shortcut =
        item.enabled ? colors.textSecondary : colors.textDisabled;
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        ink = !item.enabled ? s.grayText : lit ? s.highlightText : s.buttonText;
        shortcut = !item.enabled ? s.grayText
                   : lit         ? s.highlightText
                                 : s.windowText;
    }
    SubtleFill(canvas, RowRect(index), held, lit);
    float textLeft = slot.left + TextLeft();
    if (item.glyph) {
        float middle = (slot.top + slot.bottom) / 2 - 0.5f;
        float iconLeft = slot.left + c_IconLeft;
        canvas.Glyph(
            item.glyph, Font().glyph16.Get(),
            D2D1::RectF(iconLeft, middle - 8, iconLeft + 16, middle + 8), ink);
    }
    // Menu items set no line height, so their text sits 1 above body text
    // centered in the same slot.
    canvas.Text(item.text, Font().body.Get(),
                D2D1::RectF(textLeft, slot.top - 1, slot.right - c_TextRight,
                            slot.bottom - 1),
                ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (!item.shortcut.empty()) {
        canvas.Text(item.shortcut, Font().caption.Get(),
                    D2D1::RectF(textLeft, slot.top - 1,
                                slot.right - c_ContextShortcutRight,
                                slot.bottom - 1),
                    shortcut, DWRITE_TEXT_ALIGNMENT_TRAILING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    // The ring spans the whole slot, flush with the panel's inner edges: 2
    // outside, 1 inside, in epx.
    if (_keyboard && index == _hovered) {
        DrawFocusRing(canvas,
                      D2D1::RectF(slot.left + 3, slot.top + 3, slot.right - 3,
                                  slot.bottom - 3),
                      1, 3);
    }
}

// A menu slides in whole, labels and all, past a fixed edge; the context
// menu fades in.
void MenuFlyout::Reveal() {
    if (_context) {
        FadeIn(c_FadeDuration);
        return;
    }
    float scale = Scale();
    float edge = (c_MenuShadowMargin - c_ClipEdge) * scale;
    _reveal.TopInset(_above ? 0.0f : edge);
    _reveal.BottomInset(_above ? edge : 0.0f);
    SlideIn((Panel().bottom - Panel().top + 2) / 2 * scale *
                (_above ? 1.0f : -1.0f),
            c_SlideDuration);
}

} // namespace MacishType::Windows
