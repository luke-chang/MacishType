#pragma once

#include <string>

namespace MacishType::Windows {

// One row of the switcher: the badge the tray draws for it, the display name
// of the language bucket it is registered under, and its name.
struct SwitcherEntry {
    std::wstring badge;
    std::wstring language;
    std::wstring name;
};

// The keys the switcher answers, forwarded by the TIP: the flyout never holds
// the keyboard focus itself. Enter stands for Space as well. The chord pair
// is Ctrl+Shift while the flyout is up: each completed chord moves the
// selection, and releasing both modifiers picks it.
enum class SwitcherKey {
    Up,
    Down,
    Left,
    Right,
    Tab,
    Enter,
    Escape,
    ChordNext,
    ChordReleased,
};

// What the switcher reports: a row picked (its index) followed by the flyout
// closing, or the flyout closing on its own.
enum class SwitcherEvent {
    Picked,
    Closed,
};

} // namespace MacishType::Windows
