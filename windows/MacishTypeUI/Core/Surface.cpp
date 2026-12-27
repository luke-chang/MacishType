#include "Surface.h"

#include <algorithm>

#include "../Platform/D2DDevices.h"
#include "../Platform/WindowComposition.h"

namespace MacishType::Windows {

bool Surface::Create(HWND window, bool topmost) {
    auto composition = std::make_shared<WindowComposition>();
    if (!composition->Create(window, topmost)) {
        return false;
    }
    _window = window;
    _composition = std::move(composition);
    return true;
}

void Surface::Render(UINT dpi, const std::function<void(Canvas &)> &draw) {
    // A frame change before Create already sends WM_SIZE.
    if (_composition == nullptr) {
        return;
    }
    RECT client;
    GetClientRect(_window, &client);
    SIZE size{std::max<LONG>(client.right, 1),
              std::max<LONG>(client.bottom, 1)};
    _composition->Render(size, static_cast<float>(dpi), [&]() {
        Canvas canvas(UIDevices().context.Get(), static_cast<float>(dpi));
        draw(canvas);
    });
}

void Surface::Detach() {
    if (_composition != nullptr) {
        _composition->Detach();
    }
}

} // namespace MacishType::Windows
