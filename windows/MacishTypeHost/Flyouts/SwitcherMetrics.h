#pragma once

// Logical metrics, scaled by DPI at draw time. Measured off a 200% capture of
// the stock switcher with transparency effects turned off, so every value is
// a halved pixel count rather than a guess.

namespace MacishType::Windows::SwitcherMetrics {

inline constexpr float c_PanelWidth = 358.5f;
inline constexpr float c_HeaderHeight = 42.0f;
inline constexpr float c_RowHeight = 53.125f;
// The stock viewport is 260, which shows four rows and 0.89 of a fifth, so
// the cut row reads as a layout accident. Ours shows exactly half of it, so
// the cut reads as "more below".
inline constexpr float c_ListVisibleRows = 4.5f;
inline constexpr float c_ListHeightMax = c_RowHeight * c_ListVisibleRows;
inline constexpr float c_FooterHeight = 49.0f;
inline constexpr float c_DividerHeight = 1.0f;

inline constexpr float c_IconSize = 16.0f;
inline constexpr float c_IconLeft = 20.0f;
inline constexpr float c_IconTop = 8.0f;
inline constexpr float c_TextLeft = 48.0f;
// Kept clear at the end of a line too long for the row; ours, as the stock
// has no such line.
inline constexpr float c_TextRight = 12.0f;
inline constexpr float c_TitleTop = 6.0f;
inline constexpr float c_SubtitleTop = 26.0f;
inline constexpr float c_HeaderTextLeft = 15.0f;
inline constexpr float c_HeaderTextTop = 12.0f;
inline constexpr float c_FooterTextLeft = 11.0f;
inline constexpr float c_FooterTextTop = 17.0f;

inline constexpr float c_IndicatorLeft = 4.0f;
inline constexpr float c_IndicatorWidth = 3.0f;
inline constexpr float c_IndicatorHeight = 16.0f;
inline constexpr float c_IndicatorPressed = 10.0f;
inline constexpr float c_IndicatorRadius = 1.5f;
inline constexpr float c_HighlightInset = 4.0f;
inline constexpr float c_HighlightHeight = 49.0f;
// Centered in the pitch, so the gap between rows also clears the first row
// from the list's top edge and the last from its bottom. What a row draws is
// measured from here; only the focus ring frames the whole pitch.
inline constexpr float c_HighlightTop = (c_RowHeight - c_HighlightHeight) / 2;
inline constexpr float c_HighlightRadius = 4.0f;

// The shortcut chips beside the header: 16 and 39 wide in the stock header,
// for one CJK glyph and for three.
inline constexpr float c_ChipTop = 13.0f;
inline constexpr float c_ChipBottom = 29.0f;
inline constexpr float c_ChipMinWidth = 16.0f;
inline constexpr float c_ChipPadding = 6.0f;
inline constexpr float c_ChipGap = 8.0f;
inline constexpr float c_ChipRadius = 3.0f;
inline constexpr float c_ChipBorderWidth = 1.0f;

// The focus ring frames the row's whole pitch inset by 1 and the panel's
// full width. The footer's is inset further: 2 at the sides, 5 below the
// divider.
inline constexpr float c_FocusInset = 1.0f;
inline constexpr float c_FocusFooterInset = 2.0f;
inline constexpr float c_FocusFooterTop = 5.0f;

// The flyout slides out from behind the taskbar and back again, with no fade:
// five frames at 60Hz in either direction.
inline constexpr float c_SlideMs = 83.0f;

// Raised by the chord instead of a click, the switcher comes up without its
// header and footer, and only after a pause: a chord let go inside it
// switches without the panel ever showing. Its scrollbar holds a little
// longer after settling than the full flyout's does.
inline constexpr float c_HudDelayMs = 300.0f;
inline constexpr float c_HudRailOpenHoldMs = 650.0f;

// Hover is instantaneous in the stock flyout, with no fade in or out. The
// accent bar does not simply resize between its two heights: it collapses to
// nothing first and springs back at the new size, overshooting by a tenth.
inline constexpr float c_IndicatorCollapseMs = 12.0f;
inline constexpr float c_IndicatorMs = 40.0f;
inline constexpr float c_IndicatorOvershoot = 1.1f;
// A chord moving the selection does not move the bar either, while the
// highlight jumps at once: the old bar fades out where it stands as the new
// one fades in, both linearly, and the new one also grows out of its center
// on the slide's curve, starting half a frame behind the fade.
inline constexpr float c_IndicatorFadeMs = 83.0f;
inline constexpr float c_IndicatorGrowDelayMs = 8.0f;
inline constexpr float c_IndicatorGrowMs = 145.0f;

// Segoe UI throughout; the header is the same weight as a row title.
inline constexpr float c_TitleSize = 14.0f;
inline constexpr float c_SubtitleSize = 12.0f;
inline constexpr float c_HeaderSize = 14.0f;
inline constexpr float c_FooterSize = 12.0f;
inline constexpr float c_ChipSize = 11.0f;

} // namespace MacishType::Windows::SwitcherMetrics
