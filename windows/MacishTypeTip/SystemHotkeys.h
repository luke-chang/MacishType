#pragma once

namespace MacishType::Windows {

// Whether pressing Ctrl+Shift on their own switches engines: the user's
// switch is on, and the shell's own keyboard-switching hotkey does not hold
// the chord, which it otherwise takes over. The key sink sees the whole
// chord either way; the TIP's hints leave it out when it does not switch.
bool CtrlShiftCyclesEngines();

} // namespace MacishType::Windows
