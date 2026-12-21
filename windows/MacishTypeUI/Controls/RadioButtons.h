#pragma once

#include <functional>
#include <string>
#include <vector>

#include "ControlLook.h"

namespace MacishType::Windows {

// A group of choices stacked as WinUI's RadioButtons stacks them. The group
// takes one Tab stop, at its choice; Up and Down move the choice with the
// focus, stopping at either end.
class RadioButtons : public Widget {
public:
    // `index` is clamped to the options.
    RadioButtons(std::vector<std::wstring> options, int index,
                 std::function<void(int)> onChange = {});
    float Layout(float left, float top, float width) override;
    float DesiredWidth() override;
    float DesiredHeight() override;
    void Draw(Canvas &canvas) override { DrawChildrenInView(canvas); }
    CONTROLTYPEID ControlType() const override {
        return UIA_GroupControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_SelectionPatternId;
    }

    int Index() const { return _index; }
    // Picks choice `index`; with `focus`, the focus goes with it.
    void Choose(int index, bool focus);

private:
    int _index;
    std::function<void(int)> _onChange;
};

} // namespace MacishType::Windows
