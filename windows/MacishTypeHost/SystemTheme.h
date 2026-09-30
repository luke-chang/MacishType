#pragma once

#include <windows.h>

namespace MacishType::Windows {

// What the system reports about its own theme, independent of any surface.

inline bool HighContrastOn() {
    HIGHCONTRASTW contrast = {sizeof(contrast)};
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast),
                               &contrast, 0)) {
        return false;
    }
    return (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

// GetSysColor as 0xRRGGBB.
inline UINT32 SysColor(int index) {
    DWORD value = GetSysColor(index);
    return (static_cast<UINT32>(GetRValue(value)) << 16) |
           (static_cast<UINT32>(GetGValue(value)) << 8) |
           static_cast<UINT32>(GetBValue(value));
}

} // namespace MacishType::Windows
