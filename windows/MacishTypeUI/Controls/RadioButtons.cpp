#include "RadioButtons.h"

#include <algorithm>
#include <optional>

#include "../Core/Uia.h"
#include "../Core/Window.h"
#include "../Look/InputLook.h"

namespace MacishType::Windows {

namespace {

// WinUI's RadioButtons row spacing, between 32 epx choices.
constexpr float c_RowSpacing = 8;
// The margin under WinUI's group header, which it keeps with no header.
constexpr float c_HeaderGap = 8;

class RadioButton : public Widget {
public:
    RadioButton(std::wstring label, int index) : _index(index) {
        name = std::move(label);
    }
    float DesiredWidth() override {
        if (!_width) {
            _width = Look::RadioButtonWidth(name, Language());
        }
        return *_width;
    }
    void Draw(Canvas &canvas) override {
        Look::DrawRadioButton(canvas, bounds, name, Language(), IsSelected(),
                              VisualOf(*this));
    }
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override { Group().Choose(_index, false); }
    bool OnKey(UINT key, bool) override {
        if (key != VK_UP && key != VK_DOWN) {
            return false;
        }
        Group().Choose(_index + (key == VK_DOWN ? 1 : -1), true);
        return true;
    }
    const Widget *TabGroup() const override { return parent; }
    bool PreferredTabStop() const override { return IsSelected(); }
    // WinUI's focus visual sits 7 epx out to the sides and 3 above and
    // below; the ring itself reaches 4 past these bounds.
    D2D1_RECT_F FocusBounds() const override {
        return D2D1::RectF(bounds.left - 3, bounds.top + 1, bounds.right + 3,
                           bounds.bottom - 1);
    }
    CONTROLTYPEID ControlType() const override {
        return UIA_RadioButtonControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_SelectionItemPatternId;
    }
    bool IsSelected() const override { return Group().Index() == _index; }

private:
    RadioButtons &Group() const { return *static_cast<RadioButtons *>(parent); }

    int _index;
    // Kept, as a group may be long and is laid out on every resize.
    std::optional<float> _width;
};

} // namespace

RadioButtons::RadioButtons(std::vector<std::wstring> options, int index,
                           std::function<void(int)> onChange)
    : _index(ClampedIndex(index, options.size())),
      _onChange(std::move(onChange)) {
    for (size_t i = 0; i < options.size(); i++) {
        Add(std::make_unique<RadioButton>(std::move(options[i]),
                                          static_cast<int>(i)));
    }
}

float RadioButtons::Layout(float left, float top, float width) {
    float y = top + c_HeaderGap;
    for (auto &child : children) {
        y += child->Layout(left, y, child->DesiredWidth()) + c_RowSpacing;
    }
    return Widget::Layout(left, top, width);
}

float RadioButtons::DesiredWidth() {
    float widest = 0;
    for (auto &child : children) {
        widest = std::max(widest, child->DesiredWidth());
    }
    return widest;
}

float RadioButtons::DesiredHeight() {
    if (children.empty()) {
        return 0;
    }
    float height = c_HeaderGap - c_RowSpacing;
    for (auto &child : children) {
        height += child->DesiredHeight() + c_RowSpacing;
    }
    return height;
}

void RadioButtons::Choose(int index, bool focus) {
    if (index < 0 || index >= static_cast<int>(children.size())) {
        return;
    }
    Widget *choice = children[static_cast<size_t>(index)].get();
    if (focus) {
        if (Window *window = OwnerWindow()) {
            window->SetFocusWidget(choice, true);
        }
    }
    if (index == _index) {
        return;
    }
    _index = index;
    Invalidate();
    RaiseElementSelected(choice);
    if (_onChange) {
        _onChange(index);
    }
}

} // namespace MacishType::Windows
