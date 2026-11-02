#pragma once

#include "ControlLook.h"

namespace MacishType::Windows {

// Its children stacked top to bottom, `spacing` apart.
class StackPanel : public Widget {
public:
    explicit StackPanel(float spacing) : _spacing(spacing) {}
    float Layout(float left, float top, float width) override;

private:
    float _spacing;
};

} // namespace MacishType::Windows
