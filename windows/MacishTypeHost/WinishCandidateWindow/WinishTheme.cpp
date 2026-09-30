#include "WinishTheme.h"

#include <windows.h>

#include "WinishMetrics.h"

namespace MacishType::Windows {

namespace {

D2D1_COLOR_F FromRgb(UINT32 rgb, float alpha = 1.0f) {
    return D2D1::ColorF(rgb, alpha);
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

// AccentPalette holds eight RGBA entries: [0]Light3 [1]Light2 [2]Light1
// [3]Accent [4]Dark1 [5]Dark2 [6]Dark3 [7]unused. The indicator uses
// Dark1 in light theme and Light2 in dark theme.
D2D1_COLOR_F AccentFor(bool isLight) {
    BYTE palette[32] = {};
    DWORD size = sizeof(palette);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion"
                     L"\\Explorer\\Accent",
                     L"AccentPalette", RRF_RT_REG_BINARY, nullptr, palette,
                     &size) != ERROR_SUCCESS ||
        size < 32) {
        return isLight ? FromRgb(0x0067C0) : FromRgb(0x4CC2FF);
    }
    const BYTE *entry = palette + (isLight ? 4 : 1) * 4;
    return D2D1::ColorF(entry[0] / 255.0f, entry[1] / 255.0f,
                        entry[2] / 255.0f, 1.0f);
}

} // namespace

ThemeColors ResolveTheme(ThemeMode mode) {
    bool isLight = mode == ThemeMode::Auto ? AppsUseLightTheme()
                                           : (mode == ThemeMode::Light);
    ThemeColors colors = {};
    if (isLight) {
        colors.panelFill = FromRgb(0xF9F9F9);
        colors.divider = FromRgb(0xEAEAEA);
        colors.subtleSecondary = FromRgb(0xF0F0F0);
        colors.subtleTertiary = FromRgb(0xF3F3F3);
        colors.textPrimary = FromRgb(0x1A1A1A);
        colors.textSecondary = FromRgb(0x5F5F5F);
        colors.textTertiary = FromRgb(0x8A8A8A);
        colors.textDisabled = FromRgb(0xAAAAAA);
    } else {
        colors.panelFill = FromRgb(0x2C2C2C);
        colors.divider = FromRgb(0x3D3D3D);
        colors.subtleSecondary = FromRgb(0x383838);
        colors.subtleTertiary = FromRgb(0x343434);
        colors.textPrimary = FromRgb(0xFFFFFF);
        colors.textSecondary = FromRgb(0xD2D2D2);
        colors.textTertiary = FromRgb(0x9F9F9F);
        colors.textDisabled = FromRgb(0x616161);
    }
    colors.border = FromRgb(0x000000, 15.0f / 255.0f);
    colors.accent = AccentFor(isLight);
    colors.shadow = FromRgb(0x000000, WinishMetrics::c_ShadowOpacity);
    colors.flyoutStroke =
        FromRgb(0x000000, isLight ? 15.0f / 255.0f : 51.0f / 255.0f);
    colors.tooltipShadow =
        FromRgb(0x000000, WinishMetrics::c_TooltipShadowOpacity);
    colors.isLight = isLight;
    return colors;
}

bool HighContrastOn() {
    HIGHCONTRASTW contrast = {sizeof(contrast)};
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast),
                               &contrast, 0)) {
        return false;
    }
    return (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

} // namespace MacishType::Windows
