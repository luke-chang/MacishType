#pragma once

#include <windows.h>

namespace MacishType::Windows {

inline bool HighContrastOn() {
    HIGHCONTRASTW contrast = {sizeof(contrast)};
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast),
                               &contrast, 0)) {
        return false;
    }
    return (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

// The user's app mode; light when the setting cannot be read.
bool AppsUseLightTheme();

// DWM brings the blur back up to about a second after high contrast goes
// off, later than the flag says, and a window composed before then keeps a
// dead host backdrop. These two share one process-wide record of the switch
// and are UI thread only. Surfaces pass every theme notification they get
// here, shown or not, so the settle counts from the switch.
void NoteThemeNotification(UINT message, WPARAM wparam);

// Whether high contrast went off too recently for DWM's blur to be back.
// It reads the flag too, catching a switch no notification has reached
// this process for yet.
bool HighContrastSettling();

// GetSysColor as 0xRRGGBB.
inline UINT32 SysColor(int index) {
    DWORD value = GetSysColor(index);
    return (static_cast<UINT32>(GetRValue(value)) << 16) |
           (static_cast<UINT32>(GetGValue(value)) << 8) |
           static_cast<UINT32>(GetBValue(value));
}

} // namespace MacishType::Windows
