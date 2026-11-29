#pragma once

#include <windows.h>

#include "RegistryKey.h"
#include "SettingsNames.h"
#include "TextServiceSettings.h"

namespace MacishType::Windows {

// What a watch asks to hear of: names and values changing, from any thread.
inline constexpr DWORD c_SettingsNotifyFilter = REG_NOTIFY_CHANGE_NAME |
                                                REG_NOTIFY_CHANGE_LAST_SET |
                                                REG_NOTIFY_THREAD_AGNOSTIC;

// Asks for the next change under the settings key, signaling `event`. Opens
// the key into `key` when it holds none, and makes it again when the request
// finds it deleted (regedit removing the whole tree). Thread-agnostic, so
// the watch does not hang on the thread that armed it.
//
// Before each arming it also sees to the text service key, so the key and
// its grant to sandboxes come back whenever they are deleted. Doing it
// first keeps it from waking this watch.
inline LSTATUS WatchSettings(RegistryKey &key, HANDLE event) {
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
        EnsureTextServiceKey();
        status = RegNotifyChangeKeyValue(key.Get(), TRUE,
                                         c_SettingsNotifyFilter, event, TRUE);
        if (status != ERROR_KEY_DELETED) {
            return status;
        }
        key = RegistryKey();
    }
    return status;
}

} // namespace MacishType::Windows
