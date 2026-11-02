#pragma once

namespace MacishType::Windows::Look {

// In epx, as measured on WinUI.

// The title bar, as tall as the caption buttons DWM draws.
inline constexpr float c_TitleBarHeight = 29;
inline constexpr float c_CaptionButtonWidth = 46;
// NavigationView's pane.
inline constexpr float c_PaneWidth = 300;

// A settings card's padding, and the room its icon takes before the text.
inline constexpr float c_CardPadding = 16;
inline constexpr float c_CardIconSpace = 42;

// A flyout panel's corners, and the room around it for the menus' shadow.
inline constexpr float c_FlyoutRadius = 8;
inline constexpr float c_MenuShadowMargin = 24;
// A menu row's icon and the end of its text, from the panel's inner edges;
// a shortcut ends further in.
inline constexpr float c_MenuIconLeft = 15;
inline constexpr float c_MenuTextRight = 15;
inline constexpr float c_MenuShortcutRight = 16;
// A combo box list row's text, from the panel's inner edge.
inline constexpr float c_ComboRowTextLeft = 17.5f;

} // namespace MacishType::Windows::Look
