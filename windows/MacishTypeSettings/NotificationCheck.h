#pragma once

#include <windows.h>

namespace MacishType::Windows {

// Whether Windows lets the host's notifications through.
bool NotificationsAllowed();

// Asks the same off the UI thread, and posts `message` to `window` with the
// answer in wParam. While the UI thread waits for Windows' answer, COM takes
// the SC_RESTORE a click on the taskbar posts off its queue, drops it and
// beeps.
class NotificationCheck {
public:
    NotificationCheck() = default;
    ~NotificationCheck();
    NotificationCheck(const NotificationCheck &) = delete;
    NotificationCheck &operator=(const NotificationCheck &) = delete;

    void Start(HWND window, UINT message);
    void Ask();

private:
    static void CALLBACK OnWork(PTP_CALLBACK_INSTANCE, void *context, PTP_WORK);

    HWND _window = nullptr;
    UINT _message = 0;
    PTP_WORK _work = nullptr;
};

} // namespace MacishType::Windows
