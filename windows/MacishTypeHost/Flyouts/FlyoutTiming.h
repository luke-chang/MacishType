#pragma once

#include <chrono>

#include "../../MacishTypeUI/Platform/Easing.h"

namespace MacishType::Windows {

using FlyoutClock = std::chrono::steady_clock;

inline float ElapsedMs(FlyoutClock::time_point since) {
    return std::chrono::duration<float, std::milli>(FlyoutClock::now() - since)
        .count();
}

// The stock flyout's motion all decelerates hard.
inline float EaseOut(float progress) {
    return CubicBezier(0.0f, 0.0f, 0.0f, 1.0f, progress);
}

} // namespace MacishType::Windows
