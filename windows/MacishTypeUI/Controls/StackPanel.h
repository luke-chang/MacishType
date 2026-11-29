#pragma once

#include <set>

#include "ControlLook.h"

namespace MacishType::Windows {

// Its children stacked top to bottom, `spacing` apart. A child it does not
// show takes no room, and is not drawn, hit or focused.
class StackPanel : public Widget {
public:
    explicit StackPanel(float spacing) : _spacing(spacing) {}
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    bool ShowsChild(const Widget *child) const override {
        return !_hidden.contains(child) && Widget::ShowsChild(child);
    }
    // True when the child was not already so.
    bool SetShown(const Widget *child, bool shown);

private:
    float _spacing;
    std::set<const Widget *> _hidden;
};

} // namespace MacishType::Windows
