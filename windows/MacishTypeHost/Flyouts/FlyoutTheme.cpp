#include "FlyoutTheme.h"

#include "../../MacishTypeUI/Platform/SystemTheme.h"
#include "../WinishCandidateWindow/WinishTheme.h"

namespace MacishType::Windows {

namespace {

// The subtle fills are 09/06 black in light and 0F/0A white in dark, the
// text alphas E4/9E/72 black against FF/C5/87 white. Disabled text is
// TextFillColorDisabled, about 36% opacity in both themes.
constexpr FlyoutTheme c_LightTheme = {
    .panel = 0xF2F2F2,
    .footer = 0xEEEEEE,
    .border = {0x757575, 0.40f},
    .borderWidth = 1.0f,
    .subtleSecondary = {0x000000, 9.0f / 255.0f},
    .subtleTertiary = {0x000000, 6.0f / 255.0f},
    .divider = {0x000000, 0.059f},
    .textPrimary = {0x000000, 228.0f / 255.0f},
    .textSecondary = {0x000000, 158.0f / 255.0f},
    .textDisabled = {0x000000, 92.0f / 255.0f},
    .textOnFill = {0x000000, 228.0f / 255.0f},
    .footerText = {0x000000, 158.0f / 255.0f},
    .footerTextHover = {0x000000, 228.0f / 255.0f},
    .footerTextPressed = {0x000000, 114.0f / 255.0f},
    .chipBorder = {0x000000, 41.0f / 255.0f},
    .chipText = {0x000000, 114.0f / 255.0f},
    .scrollThumb = {0x868686, 1.0f},
    .scrollTrack = {0xFFFFFF, 0.538f},
    .scrollTrackBorder = {0x000000, 0.0f},
    .scrollThumbExpanded = {0x8A8A8A, 1.0f},
    .scrollArrowActive = {0x000000, 158.0f / 255.0f},
    .focusOuter = {0x1A1A1A, 1.0f},
    .focusInner = {0xFBFBFB, 1.0f},
    .highContrast = false,
    // No tint: the tone alone lands on the stock's 245 over white and 229
    // over near-black. The footer is a 3% black wash, the closest one
    // material gets to a stock footer that follows the backdrop more than
    // the body does.
    .tintLevel = 1.0f,
    .tintOpacity = 0.0f,
    .material = {.toneLevel = 0.957f,
                 .toneAlpha = 0.93f,
                 .saturation = 0.80f},
    .footerTintLevel = 0.0f,
    .footerTintScale = 0.97f,
};

constexpr FlyoutTheme c_DarkTheme = {
    .panel = 0x242424,
    .footer = 0x1C1C1C,
    .border = {0x757575, 0.40f},
    .borderWidth = 1.0f,
    .subtleSecondary = {0xFFFFFF, 15.0f / 255.0f},
    .subtleTertiary = {0xFFFFFF, 10.0f / 255.0f},
    .divider = {0x000000, 0.09f},
    .textPrimary = {0xFFFFFF, 1.0f},
    .textSecondary = {0xFFFFFF, 197.0f / 255.0f},
    .textDisabled = {0xFFFFFF, 93.0f / 255.0f},
    .textOnFill = {0xFFFFFF, 1.0f},
    .footerText = {0xFFFFFF, 197.0f / 255.0f},
    .footerTextHover = {0xFFFFFF, 1.0f},
    .footerTextPressed = {0xFFFFFF, 135.0f / 255.0f},
    .chipBorder = {0xFFFFFF, 24.0f / 255.0f},
    .chipText = {0xFFFFFF, 135.0f / 255.0f},
    .scrollThumb = {0x9B9B9B, 1.0f},
    .scrollTrack = {0xFFFFFF, 0.0365f},
    .scrollTrackBorder = {0x000000, 0.0f},
    .scrollThumbExpanded = {0x9F9F9F, 1.0f},
    .scrollArrowActive = {0xFFFFFF, 197.0f / 255.0f},
    .focusOuter = {0xFFFFFF, 1.0f},
    .focusInner = {0x0B0B0B, 1.0f},
    .highContrast = false,
    // Fluent's dark acrylic: a 0x2C tint at 0.15 over a luminosity blend at
    // 0.96. Saturation is lower than light's because lifting a saturated
    // backdrop to a bright tone clips most of its chroma away, while pulling
    // it down to a dark one keeps it.
    .tintLevel = 0.1725f,
    .tintOpacity = 0.15f,
    .material = {.toneLevel = 0.161f,
                 .toneAlpha = 0.96f,
                 .saturation = 0.32f},
    .footerTintLevel = 0.103f,
    .footerTintScale = 0.576f,
};

// The user picked these colors and every surface has to come from
// GetSysColor. Mapping confirmed against the stock flyout: selection and
// hover are both the plain HIGHLIGHT fill (they are indistinguishable), row
// text on a fill switches to HIGHLIGHTTEXT, and the footer link runs
// HOTLIGHT / WINDOWTEXT / HIGHLIGHT across its three states while its
// background never changes. The scrollbar runs at BTNTEXT, which parts from
// WINDOWTEXT in schemes like the yellow-on-black one.
FlyoutTheme BuildHighContrastTheme() {
    FlyoutTheme theme = c_LightTheme;
    UINT32 window = SysColor(COLOR_WINDOW);
    UINT32 text = SysColor(COLOR_WINDOWTEXT);
    UINT32 buttonText = SysColor(COLOR_BTNTEXT);
    UINT32 highlight = SysColor(COLOR_HIGHLIGHT);
    UINT32 highlightText = SysColor(COLOR_HIGHLIGHTTEXT);
    UINT32 hotlight = SysColor(COLOR_HOTLIGHT);
    theme.panel = window;
    theme.footer = window;
    theme.border = {text, 1.0f};
    theme.borderWidth = 2.0f;
    theme.subtleSecondary = {highlight, 1.0f};
    theme.subtleTertiary = {highlight, 1.0f};
    theme.divider = {text, 1.0f};
    theme.textPrimary = {text, 1.0f};
    theme.textSecondary = {text, 1.0f};
    theme.textDisabled = {SysColor(COLOR_GRAYTEXT), 1.0f};
    theme.textOnFill = {highlightText, 1.0f};
    theme.footerText = {hotlight, 1.0f};
    theme.footerTextHover = {text, 1.0f};
    theme.footerTextPressed = {highlight, 1.0f};
    theme.chipBorder = {text, 1.0f};
    theme.chipText = {text, 1.0f};
    theme.scrollThumb = {buttonText, 1.0f};
    theme.scrollTrack = {window, 1.0f};
    theme.scrollTrackBorder = {buttonText, 1.0f};
    theme.scrollThumbExpanded = {buttonText, 1.0f};
    theme.scrollArrowActive = {highlight, 1.0f};
    theme.focusOuter = {text, 1.0f};
    theme.focusInner = {window, 1.0f};
    theme.highContrast = true;
    return theme;
}

// The switcher's palette with the menu's differences; the subtle fills, the
// text alphas and the focus ring's outer stroke are the same tokens. The
// menu's outline is not the switcher's gray stroke but a black wash in both
// themes, heavier in dark; its divider is a black wash in light and a white
// one in dark. The tone lands on the flat fallback, so there is no tint over
// the material; the tones themselves are the fitted values, within a level
// of the fallback either way. The scrollbar's expanded track is the flat
// fallback of in-app acrylic, which is this panel's own color: it is drawn as
// nothing, and the thumb, one translucent token in both its states, has the
// same color over either.
constexpr FlyoutTheme c_MenuLightTheme = [] {
    FlyoutTheme theme = c_LightTheme;
    theme.panel = c_LightMenuSurface.panel;
    theme.border = {0x000000, c_LightMenuSurface.borderAlpha};
    theme.divider = {0x000000, 15.0f / 255.0f};
    theme.scrollThumb = theme.scrollThumbExpanded;
    theme.scrollTrack = {0xFFFFFF, 0.0f};
    // Two steps off the documented FocusStrokeColorInner in both themes:
    // these are the measured pixels rather than the token.
    theme.focusInner = {0xFDFDFD, 1.0f};
    theme.material = c_LightMenuSurface.material;
    return theme;
}();

constexpr FlyoutTheme c_MenuDarkTheme = [] {
    FlyoutTheme theme = c_DarkTheme;
    theme.panel = c_DarkMenuSurface.panel;
    theme.border = {0x000000, c_DarkMenuSurface.borderAlpha};
    theme.divider = {0xFFFFFF, 21.0f / 255.0f};
    theme.scrollThumb = theme.scrollThumbExpanded;
    theme.scrollTrack = {0xFFFFFF, 0.0f};
    theme.focusInner = {0x0D0D0D, 1.0f};
    theme.tintOpacity = 0.0f;
    theme.material = c_DarkMenuSurface.material;
    return theme;
}();

// The switcher's mapping with the menu's differences: labels and marks run
// at BTNTEXT, as the scrollbar does, and the focus ring has no inner stroke.
FlyoutTheme BuildMenuHighContrastTheme() {
    FlyoutTheme theme = BuildHighContrastTheme();
    UINT32 menuText = SysColor(COLOR_BTNTEXT);
    theme.textPrimary = {menuText, 1.0f};
    theme.textSecondary = {menuText, 1.0f};
    theme.focusInner.alpha = 0.0f;
    return theme;
}

// Light, dark or high contrast, decided the way the candidate window decides
// it, so the surfaces cannot disagree.
ResolvedFlyoutTheme Resolve(ThemeMode mode, const FlyoutTheme &light,
                            const FlyoutTheme &dark,
                            FlyoutTheme (*highContrast)()) {
    ThemeColors base = ResolveTheme(mode);
    ResolvedFlyoutTheme resolved = {};
    resolved.colors = base.highContrast ? highContrast()
                      : base.isLight    ? light
                                        : dark;
    resolved.accent = base.accent;
    return resolved;
}

} // namespace

FlyoutScrollColors ScrollColors(const FlyoutTheme &theme) {
    return {.thumb = WashColor(theme.scrollThumb),
            .track = WashColor(theme.scrollTrack),
            .thumbExpanded = WashColor(theme.scrollThumbExpanded),
            .arrowActive = WashColor(theme.scrollArrowActive),
            .trackBorder = WashColor(theme.scrollTrackBorder)};
}

ResolvedFlyoutTheme ResolveFlyoutTheme(ThemeMode mode) {
    return Resolve(mode, c_LightTheme, c_DarkTheme, &BuildHighContrastTheme);
}

ResolvedFlyoutTheme ResolveMenuTheme(ThemeMode mode) {
    return Resolve(mode, c_MenuLightTheme, c_MenuDarkTheme,
                   &BuildMenuHighContrastTheme);
}

} // namespace MacishType::Windows
