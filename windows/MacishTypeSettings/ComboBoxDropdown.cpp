#include "ComboBoxDropdown.h"

#include <algorithm>
#include <chrono>

#include "../MacishTypeUI/Platform/UICompositor.h"

namespace MacishType::Windows {

namespace {

using namespace std::chrono_literals;

// Measured on the WinUI combo box: rows 37 apart, each a 33-tall fill inset
// 5 from the panel's sides, the panel 4 taller than its rows at both ends
// and 5 narrower than the control on each side.
constexpr float c_RowPitch = 37;
constexpr float c_RowInset = 2;
constexpr float c_RowSide = 5;
constexpr float c_PanelPadding = 4;
constexpr float c_ControlInset = 5;
constexpr float c_TextLeft = 17.5f;
constexpr auto c_RevealDuration = 250ms;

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
    float scale = Scale();
    RECT anchorRect = owner->ToScreenPixels(anchor, anchor->bounds);
    float anchorWidth =
        static_cast<float>(anchorRect.right - anchorRect.left) / scale;
    float natural = WidestText(&PopupItem::text, Font().body.Get()) +
                    (HasGlyphs() ? 28.0f : 0.0f) + c_TextLeft + 11 + c_RowSide;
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
    const Palette &colors = Colors();
    D2D1_RECT_F row = RowRect(index);
    bool selected = index == _selected;
    bool contrast = HighContrast();
    bool lit = index == _hovered || selected;
    D2D1_COLOR_F ink = contrast ? (lit ? colors.system.highlightText
                                       : colors.system.buttonText)
                                : colors.textPrimary;
    SubtleFill(canvas, row, index == _pressed && index == _hovered, lit);
    // High contrast marks the selection by its fill alone.
    if (selected && !contrast) {
        float middle = (row.top + row.bottom) / 2;
        canvas.FillRounded(D2D1::RectF(row.left + 1.5f, middle - 8,
                                       row.left + 4.5f, middle + 8),
                           1.5f, colors.accent);
    }
    const PopupItem &item = _items[static_cast<size_t>(index)];
    float textLeft = Panel().left + c_TextLeft;
    if (item.glyph) {
        canvas.Glyph(
            item.glyph, Font().glyph16.Get(),
            D2D1::RectF(textLeft, row.top + 4, textLeft + 16, row.bottom - 4),
            ink);
        textLeft += 28;
    }
    canvas.Text(item.text, Font().body.Get(),
                D2D1::RectF(textLeft, row.top, row.right - 11, row.bottom), ink,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (_keyboard && index == _hovered) {
        DrawFocusRing(canvas,
                      D2D1::RectF(row.left + 1, row.top + 1, row.right - 1,
                                  row.bottom - 1),
                      3);
    }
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
        bottomInset = windowHeight - c_MenuShadowMargin * scale;
    }
    auto easing =
        compositor.CreateCubicBezierEasingFunction({0.0f, 0.0f}, {0.0f, 1.0f});
    auto animate = [&](const wchar_t *property, float from) {
        auto animation = compositor.CreateScalarKeyFrameAnimation();
        animation.InsertKeyFrame(0.0f, from);
        animation.InsertKeyFrame(1.0f, 0.0f, easing);
        animation.Duration(c_RevealDuration);
        _reveal.StartAnimation(property, animation);
    };
    _reveal.TopInset(topInset);
    _reveal.BottomInset(bottomInset);
    animate(L"TopInset", topInset);
    animate(L"BottomInset", bottomInset);
}

} // namespace MacishType::Windows
