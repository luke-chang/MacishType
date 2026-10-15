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

// REG_MULTI_SZ of engine ids, the order the engines rotate in. Engines it
// leaves out follow in discovery order.
inline constexpr wchar_t c_EngineOrder[] = L"engineOrder";

// One subkey per engine, named by the engine's full id, so an id may not
// outrun a key name.
inline constexpr wchar_t c_EnginesPath[] = L"Engines";

// REG_DWORD 0 or 1 under an engine's key.
inline constexpr wchar_t c_Enabled[] = L"enabled";
inline constexpr bool c_EnabledDefault = true;

} // namespace MacishType::Windows::SettingsNames
