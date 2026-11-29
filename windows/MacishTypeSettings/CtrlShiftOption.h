#pragma once

#include <windows.h>

#include "../Common/RegistryKey.h"

// The switch for changing engines with Ctrl+Shift, which needs the chord
// from the shell's own keyboard-switching hotkeys (Common\ToggleHotkeys.h).

namespace MacishType::Windows {

// Turns off the hotkeys that hold Ctrl+Shift, recording what they held,
// then the switch on. False, with the hotkeys put back, when the shell
// keeps the chord or the switch cannot be written; true when the switch
// was written, as SettingsWritten takes it.
bool TakeOverCtrlShift();

// Turns the switch off, then puts back the hotkeys TakeOverCtrlShift turned
// off. Whether the switch was written.
bool GiveBackCtrlShift();

// With the switch on while the shell holds the chord again, the user having
// turned a hotkey back on: turns the switch off and forgets the record.
void SettleCtrlShiftSwitch();

// Asks for the next change to the shell's hotkeys, for a SettingsMonitor.
LSTATUS WatchToggleHotkeys(RegistryKey &key, HANDLE event);

} // namespace MacishType::Windows
