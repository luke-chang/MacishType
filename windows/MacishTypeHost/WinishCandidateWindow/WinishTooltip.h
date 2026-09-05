#pragma once

#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <string>

#include "WinishTheme.h"

namespace MacishType::Windows {

// One tooltip flyout: a mouse-transparent, never-activated popup owned by
// the candidate panel, which computes its placement and drives its fade.
// Rendering borrows the panel's devices per call; the tooltip owns only
// its window, swap chain, and composition target.
class WinishTooltip {
public:
    struct Devices {
        ID3D11Device *d3d = nullptr;
        ID2D1DeviceContext *d2d = nullptr;
        IDCompositionDevice *dcomp = nullptr;
        IDWriteFactory *dwrite = nullptr;
        IDWriteTextFormat *format = nullptr; // 12px, pre-scaled
    };

    ~WinishTooltip();

    // Measures `text` at the panel's 12px format; the visible flyout is
    // the text plus its paddings.
    static float VisibleWidth(const Devices &devices,
                              const std::wstring &text, float scale);

    // Positions and presents `text` with the flyout's visible top-left at
    // `topLeft` (physical screen pixels).
    bool Show(const Devices &devices, HWND owner, std::wstring text,
              float scale, const ThemeColors &theme, POINT topLeft,
              float opacity);
    // Re-presents the current text at a new opacity.
    bool Render(const Devices &devices, const ThemeColors &theme,
                float opacity);
    // Unlike Show, leaves the text, size and fade state untouched.
    void MoveTo(POINT topLeft);
    float ShownWidth() const { return _visibleWidth; }
    // Borrows the devices to drop the swap chain along with the window.
    void Hide(const Devices &devices);
    // Drops the swap chain and composition target (the devices belong to
    // the panel); the next Show rebuilds them lazily.
    void ReleaseDeviceResources();

private:
    void EnsureWindow(HWND owner);
    bool EnsureComposition(const Devices &devices, SIZE size);
    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);

    HWND _window = nullptr;
    std::wstring _text;
    float _scale = 1.0f;
    float _visibleWidth = 0.0f;
    float _visibleHeight = 0.0f;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> _swapChain;
    SIZE _swapChainSize = {};
    Microsoft::WRL::ComPtr<IDCompositionTarget> _dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> _dcompVisual;
};

} // namespace MacishType::Windows
