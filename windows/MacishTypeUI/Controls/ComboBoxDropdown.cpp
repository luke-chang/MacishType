#include "ComboBoxDropdown.h"

#include <algorithm>

#include "../Core/Application.h"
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
    static ComboBoxDropdown &dropdown = Application::Keep(
        std::unique_ptr<ComboBoxDropdown>(new ComboBoxDropdown()));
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
        Look::c_ComboRowTextLeft + 11 + c_RowSide;
    D2D1_SIZE_F panel = D2D1::SizeF(
        std::max(anchorWidth - 2 * c_ControlInset, natural),
        2 * c_PanelPadding + c_RowPitch * static_cast<float>(_items.size()));
    // The selected row sits over the box.
    float panelLeft =
        static_cast<float>(anchorRect.left) + c_ControlInset * scale;
    float anchorMiddle =
        static_cast<float>(anchorRect.top + anchorRect.bottom) / 2;
    float panelTop =
        anchorMiddle -
        (c_PanelPadding + c_RowPitch * (static_cast<float>(selected) + 0.5f)) *
            scale;
    ShowAt(panelLeft, panelTop, panel);
}

// Alt with an arrow takes the highlighted row and closes, as WinUI's list
// does.
bool ComboBoxDropdown::OnKey(UINT key, bool alt) {
    if (alt && (key == VK_UP || key == VK_DOWN)) {
        return ListFlyout::OnKey(VK_RETURN, false);
    }
    return ListFlyout::OnKey(key, alt);
}

ListFlyout::RowMetrics ComboBoxDropdown::Rows() const {
    return {c_RowPitch, c_PanelPadding, c_RowSide, c_RowInset};
}

void ComboBoxDropdown::DrawRow(Canvas &canvas, int index) {
    const PopupItem &item = _items[static_cast<size_t>(index)];
    Look::ListRowVisual visual;
    visual.text = item.text;
    visual.language = _language;
    visual.hovered = index == HoveredPart();
    visual.pressed = index == PressedPart();
    visual.selected = index == _selected;
    visual.keyboard = KeyboardHover();
    Look::DrawComboRow(canvas, RowRect(index),
                       Panel().left + Look::c_ComboRowTextLeft, visual);
}

// Splits open from the selected row.
void ComboBoxDropdown::Reveal() {
    winrt::Windows::UI::Composition::Compositor compositor = UICompositor();
    float scale = Scale();
    D2D1_RECT_F row = RowRect(_selected);
    float topInset = row.top * scale;
    float bottomInset = Extent().height * scale - row.bottom * scale;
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
