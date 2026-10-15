#pragma once

// The settings tree under HKEY_CURRENT_USER. It lives in Common so the
// settings app reads the same names as the host. Values shared with macOS
// keep its UserDefaults key names; Windows-only ones follow the same
// convention.

namespace MacishType::Windows::SettingsNames {

inline constexpr wchar_t c_RootPath[] = L"Software\\MacishType";

// REG_DWORD 0 or 1.
inline constexpr wchar_t c_EngineAlertSounds[] = L"engineAlertSounds";
inline constexpr bool c_EngineAlertSoundsDefault = true;

} // namespace MacishType::Windows::SettingsNames
