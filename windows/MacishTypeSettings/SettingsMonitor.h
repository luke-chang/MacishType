#pragma once

#include <windows.h>

#include "../Common/RegistryKey.h"

namespace MacishType::Windows {

// Asks for the next change under a key, signaling the event; opens the key
// into the RegistryKey when it holds none (WatchSettings is one).
using RegistryWatch = LSTATUS (*)(RegistryKey &key, HANDLE event);

// Watches a registry tree under HKEY_CURRENT_USER, armed by `watch`, and
// posts `message` to `window` after a change; `name` says which in the log.
// A notification fires once and does not say what changed: the receiver
// calls Rearm, then rereads.
class SettingsMonitor {
public:
    SettingsMonitor() = default;
    ~SettingsMonitor();
    SettingsMonitor(const SettingsMonitor &) = delete;
    SettingsMonitor &operator=(const SettingsMonitor &) = delete;

    bool Start(HWND window, UINT message, RegistryWatch watch,
               const char *name);
    // Watches for the next change.
    void Rearm();

private:
    static void CALLBACK OnSignaled(PTP_CALLBACK_INSTANCE, void *context,
                                    PTP_WAIT, TP_WAIT_RESULT);
    bool Watch();

    HWND _window = nullptr;
    UINT _message = 0;
    RegistryWatch _watch = nullptr;
    const char *_name = "";
    HANDLE _event = nullptr;
    PTP_WAIT _wait = nullptr;
    RegistryKey _key;
};

} // namespace MacishType::Windows
