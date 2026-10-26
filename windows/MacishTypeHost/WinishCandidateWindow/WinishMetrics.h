#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>

namespace MacishType::Windows::WinishMetrics {

// Geometry of the Windows 11 IME candidate panel, in logical pixels using
// continuous edge coordinates (pixel N covers [N, N+1), the native
// D2D1_RECT_F semantics). Scale by the anchor monitor's DPI at use.

// Panel shell.
constexpr float c_CornerRadius = 8.0f;
constexpr float c_BorderThickness = 1.0f;
constexpr float c_ListPadding = 2.0f; // all four sides of the list area

// Prompt band: fixed-height secondary text above the list, no separator.
constexpr float c_PromptHeight = 32.0f;
constexpr float c_PromptTextInset = 13.0f; // from both panel edges

// Rows and columns.
constexpr float c_RowInset = 2.0f; // highlight box inset within the column
constexpr float c_HighlightCornerRadius = 4.0f;
constexpr float c_ColumnMinWidthCollapsed = 136.0f;
constexpr float c_ColumnMinWidthExpanded = 100.0f;
// Candidate text origin at the lookup sizes, column-local.
constexpr float c_TextStartX = 29.0f;
// Text origin when no index slot is reserved: the indicator's right edge
// (c_IndexSlotLeft) plus the padding the tail leaves inside the highlight
// box (c_TailPadding - c_RowInset).
constexpr float c_TextStartXUnlabeled = 12.0f;
constexpr float c_TailPadding = 9.0f;   // gap after the content
constexpr float c_DotsGutter = 28.0f;   // page-dot lane, collapsed mode only
constexpr float c_AnnotationGap = 18.0f; // candidate-to-annotation spacing

// Selection indicator: a capsule hugging the highlight box's left edge.
constexpr float c_IndicatorX = 2.0f; // column-local
constexpr float c_IndicatorWidth = 3.0f;
constexpr float c_IndicatorHeight = 16.0f;
constexpr float c_IndicatorPressedHeight = 10.0f;
// The index slot starts at the indicator's right edge.
constexpr float c_IndexSlotLeft = c_IndicatorX + c_IndicatorWidth;

// Page dots: a fixed 12-pitch grid centered in the list area; the active
// dot grows concentrically, the grid itself never moves.
constexpr float c_DotActiveDiameter = 6.0f;
constexpr float c_DotInactiveDiameter = 4.0f;
constexpr float c_DotPitch = 12.0f;
constexpr float c_DotCenterFromColumnRight = 10.0f;
constexpr int c_DotWindowLimit = 5; // dots shown at most; beyond this slides
// Under high contrast every dot sits on a capsule filling its slot along the
// rail (one pitch): the active one's is the highlight, the others' the panel
// color, which shows only where a highlighted row runs under the rail. The
// active dot's own box is punched back to the panel color as well.
constexpr float c_DotCapsuleAcross = 20.0f;
constexpr float c_DotCapsuleCornerRadius = 4.5f;
// The only page-dot animation: the sliding window's scroll. Everything
// else snaps in a single frame.
constexpr float c_DotScrollMs = 133.0f;

// Footer: three buttons; expand takes the mirrored rightmost slot.
constexpr float c_FooterHeight = 28.0f;
constexpr float c_ButtonSize = 20.0f;
constexpr float c_ButtonCornerRadius = 4.0f;
constexpr float c_ButtonPrevCenterX = 17.0f;  // from the panel's left edge
constexpr float c_ButtonNextCenterX = 41.0f;
constexpr float c_ButtonExpandCenterFromRight = 17.0f;

// Segoe Fluent Icons code points and their point sizes.
constexpr wchar_t c_IconPrevious = 0xEDDB;       // solid triangle up
constexpr wchar_t c_IconNext = 0xEDDC;           // solid triangle down
constexpr wchar_t c_IconColumnPrevious = 0xEDD9; // solid triangle left
constexpr wchar_t c_IconColumnNext = 0xEDDA;     // solid triangle right
constexpr wchar_t c_IconExpand = 0xEA5B;         // open the expanded view
constexpr wchar_t c_IconCollapse = 0xEA49;       // close the expanded view
constexpr float c_IconArrowSize = 8.0f;
constexpr float c_IconExpandSize = 16.0f;

// Prompt band and radical tooltip text; neither follows the font size.
constexpr float c_CaptionFontSize = 12.0f;

// The contract's smallest font size, where fitting a page to the work area
// stops shrinking it.
constexpr int c_MinimumFontSize = 8;

// Sizes derived past the measurements land on the half-pixel grid the
// measurements use.
inline float OnHalfPixelGrid(float value) {
    return std::round(value * 2.0f) / 2.0f;
}

// Row height is a lookup at the sizes the original offers, not a multiple of
// the font size. Any other size keeps the lookup's padding around the CJK
// ink (about 6/7 of the font size).
struct FontTier {
    int fontSize;
    float rowHeight;
};
constexpr FontTier c_FontTiers[] = {{14, 32.0f}, {18, 35.0f}, {20, 37.5f}};
constexpr int c_SmallestTierFontSize =
    std::ranges::min(c_FontTiers, {}, &FontTier::fontSize).fontSize;
constexpr int c_LargestTierFontSize =
    std::ranges::max(c_FontTiers, {}, &FontTier::fontSize).fontSize;

inline float RowHeightFor(int fontSize) {
    for (const FontTier &tier : c_FontTiers) {
        if (tier.fontSize == fontSize) {
            return tier.rowHeight;
        }
    }
    return OnHalfPixelGrid(20.0f + fontSize * 6.0f / 7.0f);
}

// Index digits run one size class above the candidates.
constexpr float IndexFontSizeFor(int fontSize) {
    return static_cast<float>(fontSize + 1);
}

// The radical column measures 12 beside 14-pixel candidates and keeps that
// ratio at every size.
constexpr float AnnotationFontSizeFor(int fontSize) {
    return static_cast<float>(fontSize) * 12.0f / 14.0f;
}

// The candidate text origin past the index slot, column-local. The slot
// centers its label; outside the lookup sizes it scales with the index font
// from the nearest end, keeping the room that end leaves around the widest
// ASCII label.
inline float TextStartXFor(int fontSize) {
    constexpr float c_LookupSlotWidth = c_TextStartX - c_IndexSlotLeft;
    int nearest = std::clamp(fontSize, c_SmallestTierFontSize,
                             c_LargestTierFontSize);
    return c_IndexSlotLeft +
           OnHalfPixelGrid(c_LookupSlotWidth * IndexFontSizeFor(fontSize) /
                           IndexFontSizeFor(nearest));
}

// What a column keeps after its content.
constexpr float TailWidthFor(bool expanded) {
    return expanded ? c_TailPadding : c_TailPadding + c_DotsGutter;
}

// A column's minimum width from its text origin. The measured minimum
// leaves some room for text between the origin and the tail; below the
// lookup sizes that room shrinks with the font.
inline float ColumnMinWidthFor(int fontSize, bool expanded,
                               float textStartX) {
    float tailWidth = TailWidthFor(expanded);
    float textRoom =
        (expanded ? c_ColumnMinWidthExpanded : c_ColumnMinWidthCollapsed) -
        c_TextStartX - tailWidth;
    float shrink =
        std::min(1.0f, static_cast<float>(fontSize) /
                           static_cast<float>(c_SmallestTierFontSize));
    return OnHalfPixelGrid(textStartX + textRoom * shrink + tailWidth);
}

// Self-drawn shadow: a WS_EX_NOREDIRECTIONBITMAP popup gets none from DWM.
constexpr float c_ShadowMarginLeft = 10.0f;
constexpr float c_ShadowMarginTop = 3.0f;
constexpr float c_ShadowMarginRight = 10.0f;
constexpr float c_ShadowMarginBottom = 18.0f;
constexpr float c_ShadowBlurStandardDeviation = 3.5f;
constexpr float c_ShadowOffsetY = 8.0f;
constexpr float c_ShadowOpacity = 0.18f;

// Tooltips: never-activated flyouts anchored to the highlighted cell
// (selection) or the pointer (hover, over a cell or a footer button). Only
// their opacity animates. The radical tooltip shows the annotation in its own text style;
// the footer button tooltip is a stock ToolTip, taller with larger text.
constexpr float c_CellTooltipHeight = 32.0f;
constexpr float c_ButtonTooltipHeight = 35.0f;
constexpr float c_ButtonTooltipFontSize = 14.0f;
constexpr float c_TooltipPaddingX = 10.0f;
constexpr float c_TooltipCornerRadius = 4.0f;
// Hover tooltips (cell and footer button alike) open with their left edge at
// the pointer and their top this far below it.
constexpr float c_TooltipCursorGapY = 11.0f;
constexpr float c_TooltipShadowMargin = 8.0f;
constexpr float c_TooltipShadowBlurStandardDeviation = 2.0f;
constexpr float c_TooltipShadowOffsetY = 3.0f;
constexpr float c_TooltipShadowOpacity = 0.12f;
// Hover delays count from the pointer entering the target; the tooltip also
// needs the pointer still for c_TooltipStillMs.
constexpr float c_TooltipHoverDelayMs = 700.0f;
// While another hover tooltip is still up.
constexpr float c_TooltipReshowDelayMs = 350.0f;
constexpr float c_TooltipStillMs = 80.0f;
constexpr float c_TooltipAutoPopMs = 5000.0f;
constexpr float c_TooltipFadeMs = 167.0f;

// Positioning: hug the caret; keep the visible panel frame
// c_WorkAreaPadding from every work-area edge; when neither below nor
// above fits, fall back beside the composition.
constexpr float c_CaretGapY = 1.0f;
constexpr float c_CaretGapX = 0.0f; // side-fallback horizontal gap
constexpr float c_WorkAreaPadding = 11.0f;

inline float ScaleFor(UINT dpi) {
    return static_cast<float>(dpi) / 96.0f;
}

} // namespace MacishType::Windows::WinishMetrics
