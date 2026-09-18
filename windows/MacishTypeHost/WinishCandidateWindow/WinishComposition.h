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

#include "../UICompositor.h"

namespace MacishType::Windows {

// A popup's swap chain and the desktop window target that shows it, at its
// own size from the window's top-left.
class WinishComposition {
public:
    bool Create(HWND window) {
        if (_visual != nullptr) {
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
                    window, true,
                    reinterpret_cast<AbiDesktop::IDesktopWindowTarget **>(
                        winrt::put_abi(_target))))) {
                return false;
            }
            _interop =
                compositor.as<ABI::Windows::UI::Composition::ICompositorInterop>();
            _brush = compositor.CreateSurfaceBrush();
            _brush.Stretch(
                winrt::Windows::UI::Composition::CompositionStretch::None);
            _brush.HorizontalAlignmentRatio(0.0f);
            _brush.VerticalAlignmentRatio(0.0f);
            _visual = compositor.CreateSpriteVisual();
            _visual.RelativeSizeAdjustment({1.0f, 1.0f});
            _target.Root(_visual);
            return true;
        } catch (winrt::hresult_error const &) {
            return false;
        }
    }

    // The composition surface binds the buffer set it was made from, so it
    // is made again after a resize as well as on creation.
    bool EnsureSwapChain(ID3D11Device *d3d, ID2D1DeviceContext *d2d,
                         SIZE size) {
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
            d2d->SetTarget(nullptr);
            hr = _swapChain->ResizeBuffers(2, static_cast<UINT>(size.cx),
                                           static_cast<UINT>(size.cy),
                                           DXGI_FORMAT_B8G8R8A8_UNORM, 0);
        }
        if (FAILED(hr) || !BindSurface()) {
            return false;
        }
        _size = size;
        return true;
    }

    IDXGISwapChain1 *SwapChain() const { return _swapChain.Get(); }

    // A window carries its last presented frame across a hide, which the
    // next reveal would show until the new frame lands; a visual with no
    // brush composites nothing.
    void Detach() {
        if (_swapChain == nullptr) {
            return;
        }
        try {
            _visual.Brush(nullptr);
        } catch (winrt::hresult_error const &) {
        }
        _swapChain.Reset();
        _size = {};
    }

    void Reset() {
        _swapChain.Reset();
        _size = {};
        _visual = nullptr;
        _brush = nullptr;
        _interop = nullptr;
        _target = nullptr;
    }

private:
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
            _visual.Brush(_brush);
            return true;
        } catch (winrt::hresult_error const &) {
            return false;
        }
    }

    Microsoft::WRL::ComPtr<IDXGISwapChain1> _swapChain;
    SIZE _size = {};
    winrt::Windows::UI::Composition::Desktop::DesktopWindowTarget _target{
        nullptr};
    winrt::com_ptr<ABI::Windows::UI::Composition::ICompositorInterop>
        _interop;
    winrt::Windows::UI::Composition::CompositionSurfaceBrush _brush{nullptr};
    winrt::Windows::UI::Composition::SpriteVisual _visual{nullptr};
};

} // namespace MacishType::Windows
