#pragma once

namespace MacishType::Windows {

// Whether the shell's own keyboard-switching hotkey holds Ctrl+Shift. The
// key sink still sees the whole chord then; engine cycling stands aside
// for the shell, and the TIP's hints leave the chord out.
bool SystemHoldsCtrlShift();

} // namespace MacishType::Windows
