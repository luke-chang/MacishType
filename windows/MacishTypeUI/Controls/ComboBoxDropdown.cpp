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
// The most rows it shows without scrolling.
constexpr int c_MaxRows = 13;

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
    _box = owner->ToScreenPixels(anchor, anchor->bounds);
    float scale = Scale();
    float boxWidth = static_cast<float>(_box.right - _box.left) / scale;
    float natural =
        WidestText(&PopupItem::text, Look::Font(_language).body.Get()) +
        Look::c_ComboRowTextLeft + 11 + c_RowSide;
    RECT work = WorkArea();
    float boxMiddle = static_cast<float>(_box.top + _box.bottom) / 2;
    auto rowsIn = [](float room) {
        return std::max(0, static_cast<int>(room / c_RowPitch));
    };
    int count = static_cast<int>(_items.size());
    float height = static_cast<float>(work.bottom - work.top) / scale;
    _shown = std::clamp(rowsIn(height - 2 * c_PanelPadding), 1,
                        std::min(count, c_MaxRows));
    // The selected row sits over the box, half the rows above it, or fewer
    // where the work area or the list ends and the rest go to the other side.
    float half = c_PanelPadding + c_RowPitch / 2;
    int roomAbove =
        rowsIn((boxMiddle - static_cast<float>(work.top)) / scale - half);
    int roomBelow =
        rowsIn((static_cast<float>(work.bottom) - boxMiddle) / scale - half);
    int firstRow = std::max(
        0, std::min({selected - std::min((_shown - 1) / 2, roomAbove),
                     selected + 1 + roomBelow - _shown, count - _shown}));
    float above = c_RowPitch * static_cast<float>(selected - firstRow);
    ShowAt(static_cast<float>(_box.left) + c_ControlInset * scale,
           boxMiddle - (half + above) * scale,
           D2D1::SizeF(std::max(boxWidth - 2 * c_ControlInset, natural),
                       2 * c_PanelPadding +
                           c_RowPitch * static_cast<float>(_shown)),
           firstRow);
}

// Alt with an arrow takes the highlighted row and closes, as WinUI's list
// does.
bool ComboBoxDropdown::OnKey(UINT key, bool alt) {
    if (alt && (key == VK_UP || key == VK_DOWN)) {
        return ListFlyout::OnKey(VK_RETURN, false);
    }
    int last = static_cast<int>(_items.size()) - 1;
    auto [firstInView, lastInView] = RowsInView();
    int row = CurrentRow();
    switch (key) {
    // Its ends stop the arrows, where a menu's wrap around.
    case VK_UP:
        row--;
        break;
    case VK_DOWN:
        row++;
        break;
    case VK_HOME:
        row = 0;
        break;
    case VK_END:
        row = last;
        break;
    // To the end of the rows in view first, and from there a page on.
    case VK_PRIOR:
        row = row > firstInView ? firstInView : row - _shown;
        break;
    case VK_NEXT:
        row = row < lastInView ? lastInView : row + _shown;
        break;
    default:
        return ListFlyout::OnKey(key, alt);
    }
    MoveTo(std::clamp(row, 0, last));
    return true;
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

// Splits open from the box.
void ComboBoxDropdown::Reveal() {
    winrt::Windows::UI::Composition::Compositor compositor = UICompositor();
    RECT window{};
    GetWindowRect(Hwnd(), &window);
    float topInset = static_cast<float>(_box.top - window.top);
    float bottomInset = static_cast<float>(window.bottom - _box.bottom);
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
