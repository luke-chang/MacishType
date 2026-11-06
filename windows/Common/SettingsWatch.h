#pragma once

#include <windows.h>

#include "RegistryKey.h"
#include "SettingsNames.h"

namespace MacishType::Windows {

// Asks for the next change under the settings key, signaling `event`. Opens
// the key into `key` when it holds none, and makes it again when the request
// finds it deleted (regedit removing the whole tree). Thread-agnostic, so
// the watch does not hang on the thread that armed it.
inline LSTATUS WatchSettings(RegistryKey &key, HANDLE event) {
    constexpr DWORD c_NotifyFilter = REG_NOTIFY_CHANGE_NAME |
                                     REG_NOTIFY_CHANGE_LAST_SET |
                                     REG_NOTIFY_THREAD_AGNOSTIC;
    LSTATUS status = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!key) {
            key = RegistryKey::Create(HKEY_CURRENT_USER,
                                      SettingsNames::c_RootPath, KEY_NOTIFY,
                                      &status);
            if (!key) {
                return status;
            }
        }
        status = RegNotifyChangeKeyValue(key.Get(), TRUE, c_NotifyFilter,
                                         event, TRUE);
        if (status != ERROR_KEY_DELETED) {
            return status;
        }
        key = RegistryKey();
    }
    return status;
}

} // namespace MacishType::Windows
