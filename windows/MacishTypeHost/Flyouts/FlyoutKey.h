#pragma once

namespace MacishType::Windows {

// The keys a flyout answers, forwarded by the TIP: a flyout never holds the
// keyboard focus itself. Enter stands for Space as well. The chord pair is
// Ctrl+Shift while the switcher is up: each completed chord moves its
// selection, and releasing both modifiers picks it. The menu never gets the
// chord -- the TIP takes it down first.
enum class FlyoutKey {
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

} // namespace MacishType::Windows
