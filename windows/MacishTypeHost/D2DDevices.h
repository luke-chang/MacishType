#pragma once

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <wrl/client.h>

#pragma comment(lib, "d2d1")
#pragma comment(lib, "d3d11")
#pragma comment(lib, "dwrite")

namespace MacishType::Windows {

// The Direct2D stack the surfaces of one thread draw with. ReleaseDevice
// drops the device and context after a loss; the factories stay, and Create
// makes the device again. The context is shared, so a drawing pass leaves
// no state behind (blend, clip, transform) for the next surface to inherit.
struct D2DDevices {
    Microsoft::WRL::ComPtr<ID3D11Device> d3d;
    Microsoft::WRL::ComPtr<ID2D1Factory1> factory;
    Microsoft::WRL::ComPtr<ID2D1Device> device;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> context;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite;

    bool Create() {
        if (context != nullptr) {
            return true;
        }
        D2D1_FACTORY_OPTIONS options = {};
        if (factory == nullptr &&
            FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                     __uuidof(ID2D1Factory1), &options,
                                     &factory))) {
            return false;
        }
        if (dwrite == nullptr &&
            FAILED(DWriteCreateFactory(
                DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown **>(dwrite.GetAddressOf())))) {
            return false;
        }

        UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE,
                                       nullptr, flags, nullptr, 0,
                                       D3D11_SDK_VERSION, &d3d, nullptr,
                                       nullptr);
        if (FAILED(hr)) {
            // Software rasterizer fallback: no GPU (RDP, driver resets).
            hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
                                   flags, nullptr, 0, D3D11_SDK_VERSION, &d3d,
                                   nullptr, nullptr);
        }
        if (FAILED(hr)) {
            return false;
        }
        Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
        d3d.As(&dxgi);
        if (FAILED(factory->CreateDevice(dxgi.Get(), &device)) ||
            FAILED(device->CreateDeviceContext(
                D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context))) {
            ReleaseDevice();
            return false;
        }
        // Everything is laid out in device pixels already: one DIP stays one
        // pixel.
        context->SetDpi(96.0f, 96.0f);
        context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        return true;
    }

    void ReleaseDevice() {
        context.Reset();
        device.Reset();
        d3d.Reset();
    }

    // A failed frame is a device loss only when the device says so; any
    // other failure stays with the surface that had it, and the device goes
    // on serving the others.
    bool Lost() const {
        return d3d != nullptr && FAILED(d3d->GetDeviceRemovedReason());
    }
    void ReleaseIfLost() {
        if (Lost()) {
            ReleaseDevice();
        }
    }
};

// The UI thread's devices, shared by every surface on the thread; any other
// thread gets a set of its own that nothing shares.
D2DDevices &UIDevices();

} // namespace MacishType::Windows
