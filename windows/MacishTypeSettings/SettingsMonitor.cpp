#include "SettingsMonitor.h"

#include "../Common/Log.h"

namespace MacishType::Windows {

SettingsMonitor::~SettingsMonitor() {
    if (_wait != nullptr) {
        SetThreadpoolWait(_wait, nullptr, nullptr);
        WaitForThreadpoolWaitCallbacks(_wait, TRUE);
        CloseThreadpoolWait(_wait);
    }
    // Closing the key ends its notification, which signals the event.
    _key = RegistryKey();
    if (_event != nullptr) {
        CloseHandle(_event);
    }
}

bool SettingsMonitor::Start(HWND window, UINT message, RegistryWatch watch,
                            const char *name) {
    _window = window;
    _message = message;
    _watch = watch;
    _name = name;
    _event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    _wait = _event != nullptr ? CreateThreadpoolWait(OnSignaled, this, nullptr)
                              : nullptr;
    if (_wait == nullptr) {
        MACISHTYPE_ERROR() << "settings: cannot wait for changes to the "
                           << _name << ", error " << GetLastError();
        return false;
    }
    return Watch();
}

void SettingsMonitor::Rearm() {
    if (_wait != nullptr) {
        Watch();
    }
}

bool SettingsMonitor::Watch() {
    LSTATUS status = _watch(_key, _event);
    if (status != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "settings: cannot watch for changes to the "
                           << _name << ", error " << status;
        return false;
    }
    SetThreadpoolWait(_wait, _event, nullptr);
    return true;
}

void CALLBACK SettingsMonitor::OnSignaled(PTP_CALLBACK_INSTANCE,
                                          void *context, PTP_WAIT,
                                          TP_WAIT_RESULT) {
    auto *monitor = static_cast<SettingsMonitor *>(context);
    PostMessageW(monitor->_window, monitor->_message, 0, 0);
}

} // namespace MacishType::Windows
