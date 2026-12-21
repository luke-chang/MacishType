#include "ComboBox.h"

#include <vector>

#include "../Look/InputLook.h"
#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"
#include "ComboBoxDropdown.h"

namespace MacishType::Windows {

ComboBox::ComboBox(std::vector<std::wstring> options, int index,
                   std::function<void(int)> onChange)
    : _options(std::move(options)), _index(ClampedIndex(index, _options.size())),
      _onChange(std::move(onChange)) {}

float ComboBox::WidestOption() {
    if (!_widest) {
        // As the lines of one text, far cheaper than one by one.
        std::wstring lines;
        for (const auto &option : _options) {
            lines += option;
            lines += L'\n';
        }
        _widest = MeasureTextWidth(UIDevices().dwrite.Get(),
                                   Look::Font(Language()).body.Get(), lines);
    }
    return *_widest;
}

float ComboBox::DesiredWidth() { return Look::ComboBoxWidth(WidestOption()); }

void ComboBox::Draw(Canvas &canvas) {
    Look::DrawComboBox(canvas, bounds, Value(), Language(), VisualOf(*this));
}

void ComboBox::Activate() { SetExpanded(true); }

void ComboBox::Choose(int index) {
    index = ClampedIndex(index, _options.size());
    if (index == _index) {
        return;
    }
    _index = index;
    Invalidate();
    if (_onChange) {
        _onChange(index);
    }
}

bool ComboBox::OnKey(UINT key, bool alt) {
    if (alt) {
        // Alt+Down opens the list; Alt+Up has nothing to close.
        if (key == VK_DOWN) {
            Activate();
        }
        return key == VK_DOWN || key == VK_UP;
    }
    if (key == VK_F4) {
        Activate();
        return true;
    }
    if (key == VK_UP || key == VK_DOWN) {
        Choose(_index + (key == VK_DOWN ? 1 : -1));
        return true;
    }
    return false;
}

ExpandCollapseState ComboBox::GetExpandState() const {
    const ComboBoxDropdown &dropdown = ComboBoxDropdown::Shared();
    return dropdown.IsOpen() && dropdown.Anchor() == this
               ? ExpandCollapseState_Expanded
               : ExpandCollapseState_Collapsed;
}

void ComboBox::SetExpanded(bool expanded) {
    if (!expanded) {
        ComboBoxDropdown::Shared().Close();
        return;
    }
    if (_options.empty()) {
        return;
    }
    std::vector<PopupItem> items;
    for (const auto &option : _options) {
        items.push_back({option});
    }
    ComboBoxDropdown::Shared().Open(this, std::move(items), _index,
                                    WidestOption(),
                                    [this](int chosen) { Choose(chosen); });
}

} // namespace MacishType::Windows
