#pragma once

#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "../ThemeMode.h"

namespace MacishType::Windows {

// One row of the switcher: the badge the tray draws for it, the display name
// of the language bucket it is registered under, and its name. A disabled
// row is drawn in the disabled color and is never hovered, focused, stepped
// to or picked.
struct SwitcherEntry {
    std::wstring badge;
    std::wstring language;
    std::wstring name;
    bool enabled = true;
};

// What the switcher reports: a row picked (its index) or the settings footer
// chosen, followed by the flyout closing, or the flyout closing on its own.
enum class SwitcherEvent {
    Picked,
    SettingsChosen,
    Closed,
};

// What one show of the switcher displays.
struct SwitcherSnapshot {
    std::vector<SwitcherEntry> entries;
    int selected = 0;
    // The Ctrl+Shift chips beside the header; left out while the shell holds
    // that chord, which turns ours off.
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
