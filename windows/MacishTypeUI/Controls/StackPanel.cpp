#include "StackPanel.h"

namespace MacishType::Windows {

float StackPanel::Layout(float left, float top, float width) {
    return StackChildren(*this, left, top, width, _spacing);
}

} // namespace MacishType::Windows
