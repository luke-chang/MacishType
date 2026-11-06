#pragma once

#include <windows.h>

#include "../Common/RegistryKey.h"

namespace MacishType::Windows {

// Watches the settings tree under HKEY_CURRENT_USER and posts `message` to
// `window` after a change. A notification fires once and does not say what
// changed: the receiver calls Rearm, then rereads.
class SettingsMonitor {
public:
    SettingsMonitor() = default;
    ~SettingsMonitor();
    SettingsMonitor(const SettingsMonitor &) = delete;
    SettingsMonitor &operator=(const SettingsMonitor &) = delete;

    bool Start(HWND window, UINT message);
    // Watches for the next change.
    void Rearm();

private:
    static void CALLBACK OnSignaled(PTP_CALLBACK_INSTANCE, void *context,
                                    PTP_WAIT, TP_WAIT_RESULT);
    bool Watch();

    HWND _window = nullptr;
    UINT _message = 0;
    HANDLE _event = nullptr;
    PTP_WAIT _wait = nullptr;
    RegistryKey _key;
};

} // namespace MacishType::Windows
