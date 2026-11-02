#include "App.h"

#include <algorithm>

#include "../MacishTypeUI/Platform/D2DDevices.h"
#include "../MacishTypeUI/Platform/D2DHelpers.h"
#include "../MacishTypeUI/Platform/WindowComposition.h"

namespace MacishType::Windows {

bool Surface::Create(HWND window) {
    auto composition = std::make_shared<WindowComposition>();
    if (!composition->Create(window, false)) {
        return false;
    }
    _window = window;
    _composition = std::move(composition);
    return true;
}

void Surface::Render(const std::function<void(Canvas &)> &draw) {
    // A frame change before Create already sends WM_SIZE.
    if (_composition == nullptr) {
        return;
    }
    RECT client;
    GetClientRect(_window, &client);
    SIZE size{std::max<LONG>(client.right, 1),
              std::max<LONG>(client.bottom, 1)};
    D2DDevices &devices = UIDevices();
    float dpi = static_cast<float>(GetDpiForWindow(_window));
    if (!devices.Create() ||
        !_composition->EnsureSwapChain(devices.d3d.Get(), size) ||
        !_composition->BeginDraw(devices.context.Get(), dpi)) {
        _composition->Detach();
        devices.ReleaseIfLost();
        return;
    }
    Canvas canvas(devices.context.Get(), dpi);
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

void DrawShadow(Canvas &canvas, const D2D1_ROUNDED_RECT &panel,
                D2D1_SIZE_F size, const ShadowLook &look, bool clearPanel) {
    ID2D1DeviceContext *context = canvas.Context();
    DrawRoundedShadow(context, panel, size, look.blur,
                      D2D1::ColorF(0, 0, 0, look.opacity),
                      D2D1::Point2F(0, look.offset));
    if (clearPanel) {
        ComPtr<ID2D1SolidColorBrush> eraser;
        context->CreateSolidColorBrush(D2D1::ColorF(0, 0.0f), &eraser);
        context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        context->FillRoundedRectangle(panel, eraser.Get());
        context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }
}

} // namespace MacishType::Windows
