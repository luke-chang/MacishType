#include "Application.h"

#include "Popup.h"
#include "Window.h"

namespace MacishType::Windows {

namespace {

thread_local Application *t_application = nullptr;

} // namespace

Application::Application() { t_application = this; }

Application::~Application() { t_application = nullptr; }

bool Application::Start() { return UIDevices().Create(); }

void Application::KeepPopup(std::unique_ptr<Popup> popup) {
    t_application->_popups.push_back(std::move(popup));
}

int Application::Run() {
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0)) {
        if (Window::PreTranslateAll(message)) {
            continue;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

} // namespace MacishType::Windows
