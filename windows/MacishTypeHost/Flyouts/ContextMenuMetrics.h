#pragma once

// Logical metrics of the stock's flyout-type menu, the kind the taskbar and
// the Start button open, measured off 200% captures. The shell's own
// right-click menu has a different grid and is not this one.

namespace MacishType::Windows::ContextMenuMetrics {

inline constexpr float c_PanelPadding = 2.0f;
inline constexpr float c_RowHeight = 32.0f;
// The row wash is shorter than the row and inset from the panel, which is
// where the gap between two washed rows comes from.
inline constexpr float c_HighlightHeight = 28.0f;
inline constexpr float c_HighlightTop = (c_RowHeight - c_HighlightHeight) / 2;
inline constexpr float c_HighlightInset = 4.0f;
inline constexpr float c_HighlightRadius = 4.0f;
// A separator is its line with a margin either side, the line running the
// panel's full width.
inline constexpr float c_DividerHeight = 1.0f;
inline constexpr float c_SeparatorMargin = 1.0f;
inline constexpr float c_SeparatorHeight =
    c_DividerHeight + 2 * c_SeparatorMargin;

// Columns, from the panel's inner left edge. Labels move right to make room
// for a check column when any row is a toggle; the mark's ink is centered on
// c_CheckCenter.
inline constexpr float c_TextLeft = 16.0f;
inline constexpr float c_CheckColumnTextLeft = 44.0f;
inline constexpr float c_CheckCenter = 20.0f;
inline constexpr float c_CheckSize = 12.0f;
inline constexpr float c_TextRightPad = 16.0f;
// Shortcut text is right-aligned 15 in from the right edge, and keeps at
// least this much air from its label.
inline constexpr float c_AcceleratorRight = 15.0f;
inline constexpr float c_AcceleratorGap = 24.0f;
inline constexpr float c_MinPanelWidth = 120.0f;

inline constexpr float c_TitleSize = 14.0f;
inline constexpr float c_AcceleratorSize = 12.0f;

// The whole panel slides out from behind the taskbar on a hard decelerate;
// it leaves without animating, as the stock's does.
inline constexpr float c_SlideMs = 180.0f;

} // namespace MacishType::Windows::ContextMenuMetrics
