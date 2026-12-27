#pragma once

#include <windows.h>

#include <unknwn.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.Composition.h>

#include <windows.ui.composition.interop.h>

#include "D2DDevices.h"
#include "UICompositor.h"

#pragma comment(lib, "windowsapp")

namespace MacishType::Windows {

// A window's composition: the desktop window target on it, a container root
// the owner can hang more visuals off, and a content sprite on top showing
// the swap chain at its own size from the window's top-left.
class WindowComposition {
public:
    // `topmost` puts the visuals over the window's child windows rather than
    // under them.
    bool Create(HWND window, bool topmost) {
        if (_root != nullptr) {
            return true;
        }
        winrt::Windows::UI::Composition::Compositor compositor = UICompositor();
        if (compositor == nullptr) {
            return false;
        }
        try {
            namespace AbiDesktop = ABI::Windows::UI::Composition::Desktop;
            auto interop =
                compositor.as<AbiDesktop::ICompositorDesktopInterop>();
            if (FAILED(interop->CreateDesktopWindowTarget(
                    window, topmost,
                    reinterpret_cast<AbiDesktop::IDesktopWindowTarget **>(
                        winrt::put_abi(_target))))) {
                return false;
            }
            _interop = compositor.as<
                ABI::Windows::UI::Composition::ICompositorInterop>();
            _brush = compositor.CreateSurfaceBrush();
            _brush.Stretch(
                winrt::Windows::UI::Composition::CompositionStretch::None);
            _brush.HorizontalAlignmentRatio(0.0f);
            _brush.VerticalAlignmentRatio(0.0f);
            _content = compositor.CreateSpriteVisual();
            _content.RelativeSizeAdjustment({1.0f, 1.0f});
            _root = compositor.CreateContainerVisual();
            _root.RelativeSizeAdjustment({1.0f, 1.0f});
            _root.Children().InsertAtTop(_content);
            _target.Root(_root);
            return true;
        } catch (winrt::hresult_error const &) {
            return false;
        }
    }

    winrt::Windows::UI::Composition::ContainerVisual Root() const {
        return _root;
    }

    // Draws a frame of `size` at `dpi` with the thread's devices, making
    // whatever is missing, and presents it. A lost device shows only as a
    // failed frame, and nothing asks for the next one, so the frame that finds
    // it lost is drawn again on a new device. False when none was presented,
    // which also drops the swap chain.
    template <typename DrawContent>
    bool Render(SIZE size, float dpi, const DrawContent &draw) {
        return TryRender(size, dpi, draw) ||
               (UIDevices().ReleaseIfLost() && TryRender(size, dpi, draw));
    }

    IDXGISwapChain1 *SwapChain() const { return _swapChain.Get(); }

    // Drops the swap chain and takes it off the content; the tree stays for
    // the next Render. Also the hide step: a window carries its last presented
    // frame across a hide, which the next reveal would show until the new
    // frame lands, while a visual with no brush composites nothing.
    void Detach() {
        if (_swapChain == nullptr) {
            return;
        }
        try {
            _content.Brush(nullptr);
        } catch (winrt::hresult_error const &) {
        }
        _swapChain.Reset();
        _device.Reset();
        _size = {};
    }

private:
    template <typename DrawContent>
    bool TryRender(SIZE size, float dpi, const DrawContent &draw) {
        D2DDevices &devices = UIDevices();
        if (devices.Create() && EnsureSwapChain(devices.d3d.Get(), size) &&
            BeginDraw(devices.context.Get(), dpi)) {
            draw();
            if (SUCCEEDED(EndDraw(devices.context.Get()))) {
                return true;
            }
        }
        Detach();
        return false;
    }

    // The composition surface binds the buffer set it was made from, so it is
    // bound again after a resize as well as on creation. A swap chain also
    // belongs to the device it was made on: when the thread's device has been
    // lost and made again since, `d3d` is a different one and the chain is
    // made again too. Not for use inside a BeginDraw/EndDraw pass: a resize
    // needs every buffer released.
    bool EnsureSwapChain(ID3D11Device *d3d, SIZE size) {
        if (_swapChain != nullptr && _device.Get() != d3d) {
            Detach();
        }
        if (_swapChain != nullptr && size.cx == _size.cx &&
            size.cy == _size.cy) {
            return true;
        }
        HRESULT hr = S_OK;
        if (_swapChain == nullptr) {
            Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
            d3d->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
            Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
            dxgiDevice->GetAdapter(&adapter);
            Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
            adapter->GetParent(IID_PPV_ARGS(&factory));

            DXGI_SWAP_CHAIN_DESC1 description = {};
            description.Width = static_cast<UINT>(size.cx);
            description.Height = static_cast<UINT>(size.cy);
            description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            description.SampleDesc.Count = 1;
            description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            description.BufferCount = 2;
            description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
            description.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
            hr = factory->CreateSwapChainForComposition(d3d, &description,
                                                        nullptr, &_swapChain);
        } else {
            hr = _swapChain->ResizeBuffers(2, static_cast<UINT>(size.cx),
                                           static_cast<UINT>(size.cy),
                                           DXGI_FORMAT_B8G8R8A8_UNORM, 0);
        }
        if (FAILED(hr) || !BindSurface()) {
            return false;
        }
        _device = d3d;
        _size = size;
        return true;
    }

    // Aims `context` at the back buffer at `dpi`, cleared to transparent;
    // at 96 a DIP is a device pixel. False is a back buffer the context
    // cannot draw into: a lost device, or a chain from a different one.
    bool BeginDraw(ID2D1DeviceContext *context, float dpi) {
        Microsoft::WRL::ComPtr<IDXGISurface> surface;
        D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              D2D1_ALPHA_MODE_PREMULTIPLIED));
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> target;
        if (FAILED(_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface))) ||
            FAILED(context->CreateBitmapFromDxgiSurface(
                surface.Get(), &properties, &target))) {
            return false;
        }
        context->SetTarget(target.Get());
        // The context is the thread's: the pass starts from the defaults
        // whatever the previous surface's pass left.
        context->SetDpi(dpi, dpi);
        context->SetTransform(D2D1::IdentityMatrix());
        context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        context->BeginDraw();
        context->Clear(D2D1::ColorF(0, 0.0f));
        return true;
    }

    // Ends the pass BeginDraw opened and presents it. A failure is a lost
    // device.
    HRESULT EndDraw(ID2D1DeviceContext *context) {
        HRESULT hr = context->EndDraw();
        context->SetTarget(nullptr);
        if (SUCCEEDED(hr)) {
            hr = _swapChain->Present(0, 0);
        }
        return hr;
    }

    bool BindSurface() {
        try {
            namespace Abi = ABI::Windows::UI::Composition;
            winrt::Windows::UI::Composition::ICompositionSurface surface{
                nullptr};
            if (FAILED(_interop->CreateCompositionSurfaceForSwapChain(
                    _swapChain.Get(),
                    reinterpret_cast<Abi::ICompositionSurface **>(
                        winrt::put_abi(surface))))) {
                return false;
            }
            _brush.Surface(surface);
            _content.Brush(_brush);
            return true;
        } catch (winrt::hresult_error const &) {
            return false;
        }
    }

    Microsoft::WRL::ComPtr<IDXGISwapChain1> _swapChain;
    Microsoft::WRL::ComPtr<ID3D11Device> _device; // the swap chain's
    SIZE _size = {};
    winrt::Windows::UI::Composition::Desktop::DesktopWindowTarget _target{
        nullptr};
    winrt::com_ptr<ABI::Windows::UI::Composition::ICompositorInterop>
        _interop;
    winrt::Windows::UI::Composition::CompositionSurfaceBrush _brush{nullptr};
    winrt::Windows::UI::Composition::ContainerVisual _root{nullptr};
    winrt::Windows::UI::Composition::SpriteVisual _content{nullptr};
};

} // namespace MacishType::Windows
