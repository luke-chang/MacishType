#pragma once

#include <windows.h>

namespace MacishType::Windows::WinishMetrics {

// Geometry of the Windows 11 IME candidate panel, in logical pixels using
// continuous edge coordinates (pixel N covers [N, N+1), the native
// D2D1_RECT_F semantics). Values were pixel-scanned from the original at
// 100% scaling; the measurement records live outside the repo in
// ime-candidate-window-spec/. Scale by the anchor monitor's DPI at use.

// Panel shell.
constexpr float c_CornerRadius = 8.0f;
constexpr float c_BorderThickness = 1.0f;
constexpr float c_ListPadding = 2.0f; // all four sides of the list area

// Rows and columns (a column is the vertical list; Table mode adds more).
constexpr float c_RowInset = 2.0f; // highlight box inset within the column
constexpr float c_HighlightCornerRadius = 4.0f;
constexpr float c_ColumnMinWidthList = 136.0f;
constexpr float c_ColumnMinWidthTable = 100.0f;
constexpr float c_TextStartX = 29.0f;   // candidate text origin, column-local
constexpr float c_IndexCenterX = 17.0f; // index digit center, column-local
constexpr float c_TailPadding = 9.0f;   // gap after the content
constexpr float c_DotsGutter = 28.0f;   // page-dot lane, List mode only
constexpr float c_AnnotationGap = 18.0f; // candidate-to-annotation spacing

// Selection indicator: a capsule hugging the highlight box's left edge.
constexpr float c_IndicatorX = 2.0f; // column-local
constexpr float c_IndicatorWidth = 3.0f;
constexpr float c_IndicatorHeight = 16.0f;
constexpr float c_IndicatorPressedHeight = 10.0f;

// Page dots: a fixed 12-pitch grid centered in the list area; the active
// dot grows concentrically, the grid itself never moves.
constexpr float c_DotActiveDiameter = 6.0f;
constexpr float c_DotInactiveDiameter = 4.0f;
constexpr float c_DotPitch = 12.0f;
constexpr float c_DotCenterFromColumnRight = 10.0f;
constexpr int c_DotWindowLimit = 5; // beyond this the grid becomes a slider

// Footer: three buttons (the original's emoji button is not provided;
// the expand button takes its mirrored rightmost slot).
constexpr float c_FooterHeight = 28.0f;
constexpr float c_ButtonSize = 20.0f;
constexpr float c_ButtonCornerRadius = 4.0f;
constexpr float c_ButtonPrevCenterX = 17.0f;  // from the panel's left edge
constexpr float c_ButtonNextCenterX = 41.0f;
constexpr float c_ButtonExpandCenterFromRight = 17.0f; // mirrors the first

// Segoe Fluent Icons code points and their point sizes.
constexpr wchar_t c_IconPrevious = 0xEDDB; // solid triangle up
constexpr wchar_t c_IconNext = 0xEDDC;     // solid triangle down
constexpr wchar_t c_IconExpand = 0xEA5B;   // open/close the table view
constexpr float c_IconArrowSize = 8.0f;
constexpr float c_IconExpandSize = 16.0f;

// Text sizes; the row height is a lookup, not a ratio (14/18/20 →
// 32/35/37.5). Out-of-table sizes snap to the nearest tier.
constexpr float c_AnnotationFontSize = 12.0f;
// The index digits run one size class above the candidates: the original's
// ink caps measure 10.5/13.5/15 logical, which are the cap heights of
// 15/19/21px, not of the candidate sizes (the digit shapes confirm it).
struct FontTier {
    float fontSize;
    float rowHeight;
    float indexFontSize;
};
constexpr FontTier c_FontTiers[] = {{14.0f, 32.0f, 15.0f},
                                    {18.0f, 35.0f, 19.0f},
                                    {20.0f, 37.5f, 21.0f}};

inline FontTier TierFor(int fontSize) {
    const FontTier *best = &c_FontTiers[0];
    float bestDistance = 1e9f;
    for (const FontTier &tier : c_FontTiers) {
        float distance = tier.fontSize - static_cast<float>(fontSize);
        if (distance < 0) {
            distance = -distance;
        }
        if (distance < bestDistance) {
            bestDistance = distance;
            best = &tier;
        }
    }
    return *best;
}

// Self-drawn shadow (the original's is a XAML ThemeShadow; DWM gives this
// popup none). Extents measured from the original: up 3 / sides 10 /
// down 18, i.e. a ~3.5σ blur offset 8 downward at 18% black.
constexpr float c_ShadowMarginLeft = 10.0f;
constexpr float c_ShadowMarginTop = 3.0f;
constexpr float c_ShadowMarginRight = 10.0f;
constexpr float c_ShadowMarginBottom = 18.0f;
constexpr float c_ShadowBlurStandardDeviation = 3.5f;
constexpr float c_ShadowOffsetY = 8.0f;
constexpr float c_ShadowOpacity = 0.18f;

// Positioning: hug the caret; keep the visible panel frame
// at least c_WorkAreaPadding from every work-area edge (project decision,
// not the original's screen-bounds rule); when neither below nor above
// fits, fall back beside the composition like the macOS panel does.
constexpr float c_CaretGapY = 1.0f;
constexpr float c_CaretGapX = 0.0f; // side-fallback horizontal gap
constexpr float c_WorkAreaPadding = 11.0f;

inline float Scaled(float value, UINT dpi) {
    return value * static_cast<float>(dpi) / 96.0f;
}

} // namespace MacishType::Windows::WinishMetrics
