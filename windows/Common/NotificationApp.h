#pragma once

// The application user model id the host's toast notifications go out
// under. An unpackaged app has none until it registers one: without the key
// below, Windows takes the toast and shows nothing. Windows keeps the user's
// choices for it (Settings > System > Notifications) under
// Software\Microsoft\Windows\CurrentVersion\Notifications\Settings, in a key
// of the same name it creates with the first toast.

namespace MacishType::Windows::NotificationApp {

inline constexpr wchar_t c_AppUserModelId[] = L"MacishType";

// Under HKEY_CURRENT_USER: the key of every registered id, and ours in it,
// holding DisplayName and IconUri, written by the host.
inline constexpr wchar_t c_RegistrationParentPath[] =
    L"Software\\Classes\\AppUserModelId";
inline constexpr wchar_t c_RegistrationPath[] =
    L"Software\\Classes\\AppUserModelId\\MacishType";

} // namespace MacishType::Windows::NotificationApp
