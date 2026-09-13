#pragma once

namespace MacishType::Windows {

// Whether the shell's own keyboard-switching hotkey holds Ctrl+Shift.
// Advisory, for deciding what to offer the user: the shell enforces it on
// its own by eating the modifier key-down that would complete the chord,
// which is why engine cycling needs no check of its own.
bool SystemHoldsCtrlShift();

} // namespace MacishType::Windows
