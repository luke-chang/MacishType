#pragma once

#include <chrono>

#include "../Platform/Easing.h"

namespace MacishType::Windows::Look {

// In milliseconds, as measured on WinUI.

inline float EaseOutCubic(float t) {
    return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
}

// A toggle switch's knob crossing.
inline constexpr float c_ToggleMilliseconds = 167;

// An expander's content slides in on cubic-bezier(0, 0, 0, 1) and out on
// cubic-bezier(1, 1, 0, 1).
inline constexpr float c_ExpandMilliseconds = 333;
inline constexpr float c_CollapseMilliseconds = 167;
// How far through the slide the content is at `progress` through it: 0
// hidden above, 1 in place.
inline float ExpanderShown(float progress, bool expanding) {
    if (progress >= 1) {
        return expanding ? 1.0f : 0.0f;
    }
    return expanding ? CubicBezier(0, 0, 0, 1, progress)
                     : 1.0f - CubicBezier(1, 1, 0, 1, progress);
}

// NavigationView's overlaid pane slides open and shut on one curve.
inline constexpr float c_PaneOpenMilliseconds = 350;
inline constexpr float c_PaneCloseMilliseconds = 120;
inline float PaneSlide(float t) {
    return CubicBezier(0.1f, 0.9f, 0.2f, 1.0f, t);
}

// The selection indicator's move between items: for the first third it
// stretches toward the new item easing in, for the rest it shrinks into it
// easing out.
inline constexpr float c_IndicatorMilliseconds = 600;
inline float IndicatorStretch(float t) {
    return CubicBezier(0.9f, 0.1f, 1.0f, 0.2f, t);
}
inline float IndicatorSettle(float t) {
    return CubicBezier(0.1f, 0.9f, 0.2f, 1.0f, t);
}

// The pane button's lines: held, they narrow to about half; released, they
// spring back past full width.
inline constexpr float c_SqueezedWidth = 0.53f;
inline constexpr float c_SqueezeMilliseconds = 120;
inline constexpr float c_SpringMilliseconds = 200;
inline float Squeeze(float t) { return CubicBezier(0, 0, 0, 1, t); }
inline float Spring(float t) { return CubicBezier(0.8f, 0, 0.4f, 1.2f, t); }

// A reorderable list: the other rows shrink and fade while one is dragged,
// and a row moved settles into its place.
inline constexpr float c_ReorderHintMilliseconds = 200;
inline constexpr float c_ReorderSettlePerMillisecond = 0.6f;

// The flyouts' ways in.
inline constexpr std::chrono::milliseconds c_FlyoutFade{83};
inline constexpr std::chrono::milliseconds c_ToolTipFade{167};
inline constexpr std::chrono::milliseconds c_ComboBoxReveal{250};
inline constexpr std::chrono::milliseconds c_MenuSlide{260};
inline constexpr std::chrono::milliseconds c_ConfirmSlide{300};

} // namespace MacishType::Windows::Look
