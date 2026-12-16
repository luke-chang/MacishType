#pragma once

#include <chrono>

#include "../../MacishTypeUI/Platform/Easing.h"

namespace MacishType::Windows {

using FlyoutClock = std::chrono::steady_clock;

inline float ElapsedMs(FlyoutClock::time_point since) {
    return std::chrono::duration<float, std::milli>(FlyoutClock::now() - since)
        .count();
}

// The stock flyout's motion decelerates hard, but for the wheel's, which slows
// evenly to a stop.
inline float EaseOut(float progress) {
    return CubicBezier(0.0f, 0.0f, 0.0f, 1.0f, progress);
}
inline float EaseOutEvenly(float progress) {
    return 1.0f - (1.0f - progress) * (1.0f - progress);
}

} // namespace MacishType::Windows
