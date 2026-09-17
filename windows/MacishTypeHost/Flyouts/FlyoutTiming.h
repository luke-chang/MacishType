#pragma once

#include <chrono>

namespace MacishType::Windows {

using FlyoutClock = std::chrono::steady_clock;

inline float ElapsedMs(FlyoutClock::time_point since) {
    return std::chrono::duration<float, std::milli>(FlyoutClock::now() - since)
        .count();
}

// The stock flyout's motion all decelerates hard: a cubic bezier with the
// first control point on the origin and the second at (0, 1). Solved by
// bisection on x; the range is tiny so precision is cheap.
inline float EaseOut(float progress) {
    float lo = 0.0f;
    float hi = 1.0f;
    float s = progress;
    for (int i = 0; i < 20; i++) {
        float x = s * s * s;
        if (x < progress) {
            lo = s;
        } else {
            hi = s;
        }
        s = (lo + hi) / 2;
    }
    return 3 * (1 - s) * s * s + s * s * s;
}

} // namespace MacishType::Windows
