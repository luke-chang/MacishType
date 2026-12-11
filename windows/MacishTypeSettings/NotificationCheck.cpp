#include "NotificationCheck.h"

#include <objbase.h>

#include <winrt/Windows.UI.Notifications.h>

#include "../Common/Log.h"
#include "../Common/NotificationApp.h"

namespace MacishType::Windows {

bool NotificationsAllowed() {
    using namespace winrt::Windows::UI::Notifications;
    try {
        return ToastNotificationManager::CreateToastNotifier(
                   NotificationApp::c_AppUserModelId)
                   .Setting() == NotificationSetting::Enabled;
    } catch (const winrt::hresult_error &) {
        // Windows keeps no setting until the host's first notification,
        // and nobody has turned off what it does not know.
        return true;
    }
}

NotificationCheck::~NotificationCheck() {
    if (_work != nullptr) {
        WaitForThreadpoolWorkCallbacks(_work, TRUE);
        CloseThreadpoolWork(_work);
    }
}

void NotificationCheck::Start(HWND window, UINT message) {
    _window = window;
    _message = message;
    _work = CreateThreadpoolWork(OnWork, this, nullptr);
    if (_work == nullptr) {
        MACISHTYPE_ERROR() << "cannot check the notifications, error "
                           << GetLastError();
    }
}

void NotificationCheck::Ask() {
    if (_work != nullptr) {
        SubmitThreadpoolWork(_work);
    }
}

void NotificationCheck::OnWork(PTP_CALLBACK_INSTANCE, void *context, PTP_WORK) {
    const auto *check = static_cast<NotificationCheck *>(context);
    // The pool's threads come in no apartment of their own.
    HRESULT entered = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool allowed = NotificationsAllowed();
    if (SUCCEEDED(entered)) {
        CoUninitialize();
    }
    PostMessageW(check->_window, check->_message, allowed, 0);
}

} // namespace MacishType::Windows
