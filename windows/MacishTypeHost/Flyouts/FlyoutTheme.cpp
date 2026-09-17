#include "FlyoutTheme.h"

#include "../WinishCandidateWindow/WinishTheme.h"

namespace MacishType::Windows {

namespace {

// The subtle fills are 09/06 black in light and 0F/0A white in dark, the
// text alphas E4/9E/72 black against FF/C5/87 white.
constexpr FlyoutTheme c_LightTheme = {
    .panel = 0xF2F2F2,
    .footer = 0xEEEEEE,
    .border = {0x757575, 0.40f},
    .borderWidth = 1.0f,
    .shadow = true,
    .subtleSecondary = {0x000000, 9.0f / 255.0f},
    .subtleTertiary = {0x000000, 6.0f / 255.0f},
    .divider = {0x000000, 0.059f},
    .textPrimary = {0x000000, 228.0f / 255.0f},
    .textSecondary = {0x000000, 158.0f / 255.0f},
    .textOnFill = {0x000000, 228.0f / 255.0f},
    .footerText = {0x000000, 158.0f / 255.0f},
    .footerTextHover = {0x000000, 228.0f / 255.0f},
    .footerTextPressed = {0x000000, 114.0f / 255.0f},
    .chipBorder = {0x000000, 41.0f / 255.0f},
    .chipText = {0x000000, 114.0f / 255.0f},
    .scrollThumb = {0x868686, 1.0f},
    .scrollTrack = {0xFFFFFF, 0.538f},
    .scrollThumbExpanded = {0x8A8A8A, 1.0f},
    .focusOuter = {0x1A1A1A, 1.0f},
    .focusInner = {0xFBFBFB, 1.0f},
    .highContrast = false,
    // No tint: the tone alone lands on the stock's 245 over white and 229
    // over near-black. The footer is a 3% black wash, the closest one
    // material gets to a stock footer that follows the backdrop more than
    // the body does.
    .tintLevel = 1.0f,
    .tintOpacity = 0.0f,
    .toneLevel = 0.957f,
    .toneAlpha = 0.93f,
    .saturation = 0.80f,
    .footerTintLevel = 0.0f,
    .footerTintScale = 0.97f,
};

constexpr FlyoutTheme c_DarkTheme = {
    .panel = 0x242424,
    .footer = 0x1C1C1C,
    .border = {0x757575, 0.40f},
    .borderWidth = 1.0f,
    .shadow = true,
    .subtleSecondary = {0xFFFFFF, 15.0f / 255.0f},
    .subtleTertiary = {0xFFFFFF, 10.0f / 255.0f},
    .divider = {0x000000, 0.09f},
    .textPrimary = {0xFFFFFF, 1.0f},
    .textSecondary = {0xFFFFFF, 197.0f / 255.0f},
    .textOnFill = {0xFFFFFF, 1.0f},
    .footerText = {0xFFFFFF, 197.0f / 255.0f},
    .footerTextHover = {0xFFFFFF, 1.0f},
    .footerTextPressed = {0xFFFFFF, 135.0f / 255.0f},
    .chipBorder = {0xFFFFFF, 24.0f / 255.0f},
    .chipText = {0xFFFFFF, 135.0f / 255.0f},
    .scrollThumb = {0x9B9B9B, 1.0f},
    .scrollTrack = {0xFFFFFF, 0.0365f},
    .scrollThumbExpanded = {0x9F9F9F, 1.0f},
    .focusOuter = {0xFFFFFF, 1.0f},
    .focusInner = {0x0B0B0B, 1.0f},
    .highContrast = false,
    // Fluent's dark acrylic: a 0x2C tint at 0.15 over a luminosity blend at
    // 0.96. Saturation is lower than light's because lifting a saturated
    // backdrop to a bright tone clips most of its chroma away, while pulling
    // it down to a dark one keeps it.
    .tintLevel = 0.1725f,
    .tintOpacity = 0.15f,
    .toneLevel = 0.161f,
    .toneAlpha = 0.96f,
    .saturation = 0.32f,
    .footerTintLevel = 0.103f,
    .footerTintScale = 0.576f,
};

UINT32 SysColor(int index) {
    DWORD value = GetSysColor(index);
    return (static_cast<UINT32>(GetRValue(value)) << 16) |
           (static_cast<UINT32>(GetGValue(value)) << 8) |
           static_cast<UINT32>(GetBValue(value));
}

// The user picked these colors and every surface has to come from
// GetSysColor. Mapping confirmed against the stock flyout: selection and
// hover are both the plain HIGHLIGHT fill (they are indistinguishable), row
// text on a fill switches to HIGHLIGHTTEXT, and the footer link runs
// HOTLIGHT / WINDOWTEXT / HIGHLIGHT across its three states while its
// background never changes.
FlyoutTheme BuildHighContrastTheme() {
    FlyoutTheme theme = c_LightTheme;
    UINT32 window = SysColor(COLOR_WINDOW);
    UINT32 text = SysColor(COLOR_WINDOWTEXT);
    UINT32 highlight = SysColor(COLOR_HIGHLIGHT);
    UINT32 highlightText = SysColor(COLOR_HIGHLIGHTTEXT);
    UINT32 hotlight = SysColor(COLOR_HOTLIGHT);
    theme.panel = window;
    theme.footer = window;
    theme.border = {text, 1.0f};
    theme.borderWidth = 2.0f;
    theme.shadow = false;
    theme.subtleSecondary = {highlight, 1.0f};
    theme.subtleTertiary = {highlight, 1.0f};
    theme.divider = {text, 1.0f};
    theme.textPrimary = {text, 1.0f};
    theme.textSecondary = {text, 1.0f};
    theme.textOnFill = {highlightText, 1.0f};
    theme.footerText = {hotlight, 1.0f};
    theme.footerTextHover = {text, 1.0f};
    theme.footerTextPressed = {highlight, 1.0f};
    theme.chipBorder = {text, 1.0f};
    theme.chipText = {text, 1.0f};
    theme.scrollThumb = {text, 1.0f};
    theme.scrollTrack = {window, 1.0f};
    theme.scrollThumbExpanded = {text, 1.0f};
    theme.focusOuter = {text, 1.0f};
    theme.focusInner = {window, 1.0f};
    theme.highContrast = true;
    return theme;
}

} // namespace

bool HighContrastOn() {
    HIGHCONTRASTW contrast = {sizeof(contrast)};
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast),
                               &contrast, 0)) {
        return false;
    }
    return (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

ResolvedFlyoutTheme ResolveFlyoutTheme(ThemeMode mode) {
    ResolvedFlyoutTheme resolved = {};
    if (HighContrastOn()) {
        resolved.colors = BuildHighContrastTheme();
        resolved.accent = WashColor(resolved.colors.textOnFill);
        return resolved;
    }
    ThemeColors base = ResolveTheme(mode);
    resolved.colors = base.isLight ? c_LightTheme : c_DarkTheme;
    resolved.accent = base.accent;
    return resolved;
}

} // namespace MacishType::Windows
