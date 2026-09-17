#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "../ThemeMode.h"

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

// What one show of the switcher displays.
struct SwitcherSnapshot {
    std::vector<SwitcherEntry> entries;
    int selected = 0;
    // The Ctrl+Shift chips beside the header; left out while the shell holds
    // that chord, since it never reaches us then.
    bool chordHint = true;
    // Where the flyout was asked for, in screen pixels; picks the monitor.
    POINT anchor = {};
    ThemeMode themeMode = ThemeMode::Auto;
    // Raised by the chord: no header, no footer, no shield, and shown only
    // after a delay, so a chord let go at once switches unseen.
    bool hud = false;
    // Stamped on every event, so the owner can drop those of a show it has
    // moved past.
    uint64_t generation = 0;
};

} // namespace MacishType::Windows
