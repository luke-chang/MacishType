#include "Application.h"

#include "Window.h"

namespace MacishType::Windows {

bool Application::Start() { return UIDevices().Create(); }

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
