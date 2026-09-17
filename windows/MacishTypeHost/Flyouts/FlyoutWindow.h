#pragma once

#include <windows.h>

#include <unknwn.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include "../ThemeMode.h"
#include "../UICompositor.h"
#include "FlyoutTheme.h"

namespace MacishType::Windows {

namespace FlyoutMetrics {
// Logical, scaled by DPI at draw time.
inline constexpr float c_CornerRadius = 8.0f;
// Room around the panel for the self-drawn shadow.
inline constexpr float c_ShadowMargin = 24.0f;
inline constexpr float c_ShadowBlur = 6.0f;
inline constexpr float c_ShadowOffsetY = 6.0f;
inline constexpr float c_ShadowOpacity = 0.22f;
} // namespace FlyoutMetrics

// UI-thread base of every flyout: a never-activated, non-redirected popup
// composed through WinRT -- the material under a swap chain the D2D pass
// paints into -- along with the theme, the signals that rebuild the
// material, the self-drawn shadow (a NOREDIRECTIONBITMAP popup gets none from
// DWM) and the border. Where the panel sits inside the window, how it moves
// and what it shows are the subclass's.
class FlyoutWindow {
public:
    virtual ~FlyoutWindow();
    FlyoutWindow(const FlyoutWindow &) = delete;
    FlyoutWindow &operator=(const FlyoutWindow &) = delete;

protected:
    FlyoutWindow() = default;

    // Makes the window before the first show, and again once only a new one
    // can bring the material back; false means no flyout at all. Called
    // before every show.
    bool EnsureWindow();
    HWND Window() const { return _window; }
    float Scale() const { return _scale; }
    const FlyoutTheme &Theme() const { return _theme.colors; }
    const D2D1_COLOR_F &Accent() const { return _theme.accent; }
    bool Acrylic() const { return _acrylic; }
    ID2D1DeviceContext *Context() const { return _d2d.Get(); }
    IDWriteFactory *DWrite() const { return _dwrite.Get(); }
    SIZE WindowSize() const { return _windowSize; }

    // Re-reads the theme and swaps the material in or out. Called before
    // every show as well as on every change signal, since either the theme or
    // the user's transparency setting can have moved in between.
    void RefreshMaterial(ThemeMode mode);
    // Adopts a DPI; a change reaches the subclass through OnScaleChanged, so
    // whatever baked the old scale is rebuilt.
    void SetDpi(UINT dpi);
    void SetWindowSize(SIZE size) { _windowSize = size; }
    // Paints the whole frame and presents it. A failure drops the device,
    // and the next call makes it again under the same composition tree.
    bool Render();
    // The panel's fill inside `clip`: the tint over the material, or the flat
    // token when there is none.
    void PaintFill(const D2D1_ROUNDED_RECT &panel, const D2D1_RECT_F &clip,
                   UINT32 flat, float tintLevel, float tintOpacity);

    // The panel's rectangle in window coordinates, device pixels.
    virtual D2D1_RECT_F PanelRect() const = 0;
    // The fills, then the content over them, both inside the frame Render set
    // up; the shadow goes under the fills and the border between the two.
    virtual void DrawFill(const D2D1_ROUNDED_RECT &panel) = 0;
    virtual void DrawContent() = 0;
    virtual void OnScaleChanged() {}
    // A window was made for the flyout, the first one or a replacement:
    // whatever the subclass hangs off the handle is made again here. False
    // gives the flyout up.
    virtual bool OnWindowCreated() { return true; }
    // The theme or the material changed under a showing window; the material
    // has already been rebuilt, and a Render follows the hook.
    virtual void OnThemeChanged() {}
    // The desktop changed under a showing window: a monitor, a resolution, a
    // work area. A Render follows the hook.
    virtual void OnDisplayChanged() {}
    // Messages the base does not take; the default is DefWindowProc.
    virtual LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);

    // Message ids from here up are the subclass's.
    static constexpr UINT c_FirstSubclassMessage = WM_APP + 16;

private:
    struct Composition {
        winrt::Windows::UI::Composition::Desktop::DesktopWindowTarget target{
            nullptr};
        winrt::Windows::UI::Composition::ContainerVisual root{nullptr};
        winrt::Windows::UI::Composition::SpriteVisual backdrop{nullptr};
        winrt::Windows::UI::Composition::SpriteVisual content{nullptr};
        winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry
            clip{nullptr};
    };

    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);
    bool Create();
    bool NeedsNewWindow() const;
    bool EffectsAvailable() const;
    void ReleaseWindow();
    bool CreateDevices();
    void ReleaseDevices();
    bool CreateComposition(HWND window, Composition &composition);
    bool EnsureSwapChain(SIZE size);
    bool BindSurface();
    void Subscribe();
    void Unsubscribe();
    void DrawShadow(const D2D1_ROUNDED_RECT &panel);
    void DrawBorder(const D2D1_ROUNDED_RECT &panel);

    // Posted from the system's change callbacks, which run off the UI thread.
    static constexpr UINT c_ThemeMessage = WM_APP + 1;

    HWND _window = nullptr;
    UINT _dpi = 96;
    float _scale = 1.0f;
    SIZE _windowSize = {};
    SIZE _surfaceSize = {};
    ThemeMode _themeMode = ThemeMode::Auto;
    ResolvedFlyoutTheme _theme = {};
    bool _acrylic = false;
    bool _bornWithEffects = false;
    bool _creationFailed = false;

    Microsoft::WRL::ComPtr<ID3D11Device> _d3d;
    Microsoft::WRL::ComPtr<ID2D1Factory1> _d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1Device> _d2dDevice;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> _d2d;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> _swapChain;
    Microsoft::WRL::ComPtr<IDWriteFactory> _dwrite;

    Composition _composition;
    winrt::Windows::UI::ViewManagement::UISettings _settings{nullptr};
    winrt::event_token _colorsToken{};
    winrt::event_token _effectsToken{};
    winrt::Windows::UI::Composition::CompositionCapabilities _capabilities{
        nullptr};
    winrt::event_token _capabilitiesToken{};
};

} // namespace MacishType::Windows
