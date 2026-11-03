#include "ComboBoxDropdown.h"

#include <algorithm>

#include "../Look/Metrics.h"
#include "../Look/Motion.h"
#include "../Platform/UICompositor.h"

namespace MacishType::Windows {

namespace {

// Measured on the WinUI combo box: rows 37 apart, each a 33-tall fill inset
// 5 from the panel's sides, the panel 4 taller than its rows at both ends
// and 5 narrower than the control on each side.
constexpr float c_RowPitch = 37;
constexpr float c_RowInset = 2;
constexpr float c_RowSide = 5;
constexpr float c_PanelPadding = 4;
constexpr float c_ControlInset = 5;

} // namespace

ComboBoxDropdown &ComboBoxDropdown::Shared() {
    static ComboBoxDropdown dropdown;
    return dropdown;
}

ComboBoxDropdown::ComboBoxDropdown()
    : ListFlyout(L"MacishTypeUI.ComboBoxDropdown") {}

void ComboBoxDropdown::Open(Widget *anchor, std::vector<PopupItem> items,
                            int selected, std::function<void(int)> onChoose) {
    Window *owner = anchor->OwnerWindow();
    if (owner == nullptr ||
        !Begin(*owner, anchor->id, std::move(items), selected,
               owner->FocusVisible(), std::move(onChoose))) {
        return;
    }
    _language = anchor->Language();
    float scale = Scale();
    RECT anchorRect = owner->ToScreenPixels(anchor, anchor->bounds);
    float anchorWidth =
        static_cast<float>(anchorRect.right - anchorRect.left) / scale;
    float natural =
        WidestText(&PopupItem::text, Look::Font(_language).body.Get()) +
        (HasGlyphs() ? 28.0f : 0.0f) + Look::c_ComboRowTextLeft + 11 +
        c_RowSide;
    D2D1_SIZE_F panel = D2D1::SizeF(
        std::max(anchorWidth - 2 * c_ControlInset, natural),
        2 * c_PanelPadding + c_RowPitch * static_cast<float>(_items.size()));
    float panelLeft;
    float panelTop;
    if (selected >= 0) {
        panelLeft =
            static_cast<float>(anchorRect.left) + c_ControlInset * scale;
        float anchorMiddle =
            static_cast<float>(anchorRect.top + anchorRect.bottom) / 2;
        panelTop = anchorMiddle -
                   (c_PanelPadding +
                    c_RowPitch * (static_cast<float>(selected) + 0.5f)) *
                       scale;
    } else {
        panelLeft = static_cast<float>(anchorRect.right) - panel.width * scale;
        panelTop = static_cast<float>(anchorRect.bottom) + 4 * scale;
    }
    ShowAt(panelLeft, panelTop, panel);
}

D2D1_RECT_F ComboBoxDropdown::SlotRect(int index) const {
    D2D1_RECT_F panel = Panel();
    float top =
        panel.top + c_PanelPadding + c_RowPitch * static_cast<float>(index);
    return D2D1::RectF(panel.left, top, panel.right, top + c_RowPitch);
}

D2D1_RECT_F ComboBoxDropdown::RowRect(int index) const {
    D2D1_RECT_F slot = SlotRect(index);
    return D2D1::RectF(slot.left + c_RowSide, slot.top + c_RowInset,
                       slot.right - c_RowSide, slot.bottom - c_RowInset);
}

void ComboBoxDropdown::DrawRow(Canvas &canvas, int index) {
    const PopupItem &item = _items[static_cast<size_t>(index)];
    Look::ListRowVisual visual;
    visual.text = item.text;
    visual.language = _language;
    visual.glyph = item.glyph;
    visual.enabled = item.enabled;
    visual.hovered = index == _hovered;
    visual.pressed = index == _pressed;
    visual.selected = index == _selected;
    visual.keyboard = _keyboard;
    Look::DrawComboRow(canvas, RowRect(index),
                       Panel().left + Look::c_ComboRowTextLeft, visual);
}

// Splits open from the chosen row, or drops from the top without one.
void ComboBoxDropdown::Reveal() {
    winrt::Windows::UI::Composition::Compositor compositor = UICompositor();
    float scale = Scale();
    float windowHeight = Extent().height * scale;
    float topInset = 0;
    float bottomInset = 0;
    if (_selected >= 0) {
        D2D1_RECT_F row = RowRect(_selected);
        topInset = row.top * scale;
        bottomInset = windowHeight - row.bottom * scale;
    } else {
        bottomInset = windowHeight - Look::c_MenuShadowMargin * scale;
    }
    auto easing =
        compositor.CreateCubicBezierEasingFunction({0.0f, 0.0f}, {0.0f, 1.0f});
    auto animate = [&](const wchar_t *property, float from) {
        auto animation = compositor.CreateScalarKeyFrameAnimation();
        animation.InsertKeyFrame(0.0f, from);
        animation.InsertKeyFrame(1.0f, 0.0f, easing);
        animation.Duration(Look::c_ComboBoxReveal);
        _reveal.StartAnimation(property, animation);
    };
    _reveal.TopInset(topInset);
    _reveal.BottomInset(bottomInset);
    animate(L"TopInset", topInset);
    animate(L"BottomInset", bottomInset);
}

} // namespace MacishType::Windows
