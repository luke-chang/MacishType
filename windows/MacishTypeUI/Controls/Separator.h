#pragma once

#include "ControlLook.h"

namespace MacishType::Windows {

class Separator : public Widget {
public:
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
};

} // namespace MacishType::Windows
