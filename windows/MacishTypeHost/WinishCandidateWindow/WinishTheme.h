#pragma once

#include <d2d1_1.h>

#include "../ThemeMode.h"

namespace MacishType::Windows {

// Fluent token values resolved against the current system theme and accent
// palette. Subtle fills are stored pre-composited over the opaque panel
// fill. Under high contrast every value is a system color instead.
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
    // What primary and secondary text become over a subtle fill: the same
    // colors, except that high contrast fills with the system highlight,
    // which brings its own text color.
    D2D1_COLOR_F textPrimaryOnFill;
    D2D1_COLOR_F textSecondaryOnFill;
    D2D1_COLOR_F accent; // selection indicator
    D2D1_COLOR_F shadow;
    D2D1_COLOR_F flyoutStroke;  // tooltip frame
    D2D1_COLOR_F tooltipShadow; // same family as the panel's, lighter
    bool isLight;               // which branch the values above came from
    bool highContrast;          // every value above is a system color
};

// Reads the theme and accent registry values on each call; high contrast
// wins over the mode.
ThemeColors ResolveTheme(ThemeMode mode);

} // namespace MacishType::Windows
