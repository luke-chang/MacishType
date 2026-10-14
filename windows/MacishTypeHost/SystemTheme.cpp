#include "SystemTheme.h"

namespace MacishType::Windows {

namespace {

// DWM took about a second when measured. Too long only keeps the flyouts
// flat a little longer; too short leaves one with a dead material for good.
constexpr ULONGLONG c_ContrastSettle = 5000;

// UI thread only, as every surface is.
bool g_contrastOn = false;
// 0 until high contrast is first seen to go off.
ULONGLONG g_contrastOffAt = 0;

void Observe(bool on, bool announced) {
    if (!on && (g_contrastOn || announced)) {
        g_contrastOffAt = GetTickCount64();
    }
    g_contrastOn = on;
}

} // namespace

void NoteThemeNotification(UINT message, WPARAM wparam) {
    // SPI_SETHIGHCONTRAST's own broadcast is a switch even when the flag
    // reads as it did before: never seen on, or already back off.
    Observe(HighContrastOn(),
            message == WM_SETTINGCHANGE && wparam == SPI_SETHIGHCONTRAST);
}

bool HighContrastSettling() {
    Observe(HighContrastOn(), false);
    return g_contrastOffAt != 0 &&
           GetTickCount64() - g_contrastOffAt < c_ContrastSettle;
}

} // namespace MacishType::Windows
