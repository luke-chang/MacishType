#include "StackPanel.h"

namespace MacishType::Windows {

float StackPanel::Layout(float left, float top, float width) {
    float y = top;
    bool any = false;
    for (auto &child : children) {
        if (ShowsChild(child.get())) {
            y += child->Layout(left, y, width) + _spacing;
            any = true;
        }
    }
    float height = any ? y - top - _spacing : 0;
    bounds = D2D1::RectF(left, top, left + width, top + height);
    return height;
}

void StackPanel::Draw(Canvas &canvas) {
    for (auto &child : children) {
        if (ShowsChild(child.get())) {
            DrawChild(canvas, child.get());
        }
    }
}

bool StackPanel::SetShown(const Widget *child, bool shown) {
    if (shown ? _hidden.erase(child) == 0 : !_hidden.insert(child).second) {
        return false;
    }
    Relayout();
    return true;
}

} // namespace MacishType::Windows
