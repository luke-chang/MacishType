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
    D2DDevices &devices = UIDevices();
    if (!devices.Create() ||
        !_composition->EnsureSwapChain(devices.d3d.Get(), size) ||
        !_composition->BeginDraw(devices.context.Get(),
                                 static_cast<float>(dpi))) {
        _composition->Detach();
        devices.ReleaseIfLost();
        return;
    }
    Canvas canvas(devices.context.Get(), static_cast<float>(dpi));
    draw(canvas);
    if (FAILED(_composition->EndDraw(devices.context.Get()))) {
        _composition->Detach();
        devices.ReleaseIfLost();
    }
}

void Surface::Detach() {
    if (_composition != nullptr) {
        _composition->Detach();
    }
}

} // namespace MacishType::Windows
