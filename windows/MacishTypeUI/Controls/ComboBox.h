#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "ControlLook.h"

namespace MacishType::Windows {

class ComboBox : public Widget {
public:
    // `index` is clamped to the options; with none there is nothing to
    // choose.
    ComboBox(std::vector<std::wstring> options, int index,
             std::function<void(int)> onChange = {});
    float DesiredWidth() override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    bool OnKey(UINT key, bool alt) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ComboBoxControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_ExpandCollapsePatternId ||
               pattern == UIA_ValuePatternId;
    }
    ExpandCollapseState GetExpandState() const override;
    void SetExpanded(bool expanded) override;
    std::wstring Value() const override {
        return _index < 0 ? std::wstring()
                          : _options[static_cast<size_t>(_index)];
    }

private:
    void Choose(int index);
    float WidestOption();

    std::vector<std::wstring> _options;
    // Kept, as the options may be many and the box is laid out on every
    // resize.
    std::optional<float> _widest;
    int _index;
    std::function<void(int)> _onChange;
};

} // namespace MacishType::Windows
