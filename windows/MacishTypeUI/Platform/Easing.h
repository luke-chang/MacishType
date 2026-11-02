#pragma once

namespace MacishType::Windows {

// A CSS cubic-bezier easing from (0, 0) to (1, 1) through control points
// (x1, y1) and (x2, y2): the curve's y where its x is `x`. Solved by
// bisection on x; the range is tiny so precision is cheap.
inline float CubicBezier(float x1, float y1, float x2, float y2, float x) {
    if (x <= 0.0f) {
        return 0.0f;
    }
    if (x >= 1.0f) {
        return 1.0f;
    }
    auto axis = [](float along, float first, float second) {
        float rest = 1.0f - along;
        return 3 * rest * rest * along * first +
               3 * rest * along * along * second + along * along * along;
    };
    float low = 0.0f;
    float high = 1.0f;
    for (int i = 0; i < 24; i++) {
        float middle = (low + high) / 2;
        if (axis(middle, x1, x2) < x) {
            low = middle;
        } else {
            high = middle;
        }
    }
    return axis((low + high) / 2, y1, y2);
}

} // namespace MacishType::Windows
