#pragma once

#include <d2d1_1.h>

namespace MacishType::Windows {

enum class ThemeMode {
    Auto, // follow AppsUseLightTheme
    Light,
    Dark,
};

// Fluent token values resolved against the current system theme and accent
// palette. Subtle fills are stored pre-composited over the opaque panel
// fill (the panel base is opaque; see the composition decision record).
struct ThemeColors {
    D2D1_COLOR_F panelFill;
    D2D1_COLOR_F border; // semi-transparent, drawn over whatever is behind
    D2D1_COLOR_F divider;
    D2D1_COLOR_F subtleSecondary; // row hover or selected
    D2D1_COLOR_F subtleTertiary;  // row selected + hover; button pressed
    D2D1_COLOR_F textPrimary;
    D2D1_COLOR_F textSecondary;
    D2D1_COLOR_F textTertiary; // page dots
    D2D1_COLOR_F textDisabled;
    D2D1_COLOR_F accent; // selection indicator
    D2D1_COLOR_F shadow;
    bool isLight;
};

// Reads the theme and accent registry values on each call; cheap enough
// for a per-Show resolve. Live change notification arrives with the
// interaction milestone (WM_SETTINGCHANGE on the panel window).
ThemeColors ResolveTheme(ThemeMode mode);

} // namespace MacishType::Windows
