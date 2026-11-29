#include "SystemTheme.h"

namespace MacishType::Windows {

namespace {

// DWM took about a second when measured. Too long only keeps materials flat
// a little longer; too short leaves a window with a dead one for good.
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

bool AppsUseLightTheme() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes"
                     L"\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value,
                     &size) != ERROR_SUCCESS) {
        return true;
    }
    return value != 0;
}

} // namespace MacishType::Windows
