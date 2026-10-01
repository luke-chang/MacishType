#pragma once

#include <windows.h>

#include <d2d1_1.h>

#include "../ThemeMode.h"

namespace MacishType::Windows {

// A color at an opacity, laid over whatever is underneath.
struct Wash {
    UINT32 color;
    float alpha;
};

inline D2D1_COLOR_F WashColor(Wash wash) {
    return D2D1::ColorF(wash.color, wash.alpha);
}

// Every color a flyout paints, per theme. Light and dark were solved from
// stills of the stock switcher taken with transparency effects off, and every
// value landed on a documented Fluent token; the pairs are not mirror images,
// so dark is not derived from light. High contrast is a third kind of thing:
// nothing is baked, every color comes from GetSysColor, the washes become
// opaque fills, and text on a filled row switches to the highlight's own text
// color.
struct FlyoutTheme {
    UINT32 panel;
    UINT32 footer;
    // Every theme outlines the panel; high contrast makes it opaque and twice
    // as wide.
    Wash border;
    float borderWidth;
    Wash subtleSecondary;
    Wash subtleTertiary;
    // A wash over the footer, not over the panel: the reading that holds in
    // both themes, over acrylic as well as flat.
    Wash divider;
    Wash textPrimary;
    Wash textSecondary;
    // A row that cannot be chosen; the menu's only.
    Wash textDisabled;
    // What row text turns into once the row carries a fill.
    Wash textOnFill;
    Wash footerText;
    Wash footerTextHover;
    Wash footerTextPressed;
    // A chip is quieter than the header beside it: ControlStrokeColorSecondary
    // around TextFillColorTertiary, so both read as a pale gray.
    Wash chipBorder;
    Wash chipText;
    Wash scrollThumb;
    // The expanded bar's own background. The stock one is in-app acrylic;
    // this reproduces its flat fallback exactly and stays a wash rather than
    // a second acrylic layer.
    Wash scrollTrack;
    Wash scrollThumbExpanded;
    Wash focusOuter;
    Wash focusInner;
    // High contrast forbids material and dims nothing: no acrylic, no washes.
    bool highContrast;

    // Acrylic recipe, measured per theme against the stock switcher. The
    // backdrop's chroma is scaled, then a gray tone is blended in by
    // luminosity: the panel takes the tone's brightness and keeps only the
    // backdrop's hue and chroma, which is why the stock panel stays at its
    // own gray over both black and white instead of following them. The
    // tone's alpha is how much of the backdrop's brightness still shows. A
    // gray tint may be painted over the result, and the footer gets a tint
    // of its own on the same material.
    float tintLevel;
    float tintOpacity;
    float toneLevel;
    float toneAlpha;
    float saturation;
    float footerTintLevel;
    float footerTintScale;
};

struct ResolvedFlyoutTheme {
    FlyoutTheme colors;
    D2D1_COLOR_F accent; // the selection bar
};

// Reads the system state on every call. High contrast wins; otherwise the
// mode resolves light or dark the way the candidate window does, so the two
// surfaces cannot disagree.
ResolvedFlyoutTheme ResolveFlyoutTheme(ThemeMode mode);

// The same, for the input method's menu: the stock's flyout-type menu shares
// the subtle fills and text alphas with the switcher but has a palette and an
// acrylic recipe of its own. The footer, chip and scrollbar fields go unused.
ResolvedFlyoutTheme ResolveMenuTheme(ThemeMode mode);

} // namespace MacishType::Windows
