#include "FlyoutWindow.h"

#include <d2d1effects.h>
#include <dwmapi.h>
#include <windows.ui.composition.interop.h>

#include "../../Common/Log.h"
#include "FlyoutMaterial.h"

#pragma comment(lib, "coremessaging")
#pragma comment(lib, "d2d1")
#pragma comment(lib, "d3d11")
#pragma comment(lib, "dwmapi")
#pragma comment(lib, "dwrite")
#pragma comment(lib, "dxguid")
#pragma comment(lib, "windowsapp")

namespace MacishType::Windows {

namespace WUC = winrt::Windows::UI::Composition;
using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeFlyout";

} // namespace

FlyoutWindow::~FlyoutWindow() { ReleaseWindow(); }

bool FlyoutWindow::EnsureWindow() {
    if (_creationFailed) {
        return false;
    }
    if (_window != nullptr) {
        // Only ever under a hidden window, so nothing on screen or in flight
        // goes with the old one. A rebuild that fails keeps it, working
        // without the material, and the next show tries again.
        if (!NeedsNewWindow() || IsWindowVisible(_window) || !Create()) {
            return true;
        }
    } else if (!Create()) {
        _creationFailed = true;
        return false;
    }
    if (!OnWindowCreated()) {
        _creationFailed = true;
        return false;
    }
    return true;
}

// The new window is made beside the one it replaces, which goes only once
// its successor stands.
bool FlyoutWindow::Create() {
    static ATOM classAtom = 0;
    if (classAtom == 0) {
        WNDCLASSW windowClass = {};
        windowClass.lpfnWndProc = &FlyoutWindow::WindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = c_WindowClass;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        classAtom = RegisterClassW(&windowClass);
        if (classAtom == 0) {
            return false;
        }
    }
    HWND window = CreateWindowExW(
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP |
            WS_EX_TOPMOST,
        MAKEINTATOM(classAtom), L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (window == nullptr) {
        return false;
    }
    BOOL useHostBackdrop = TRUE;
    DwmSetWindowAttribute(window, DWMWA_USE_HOSTBACKDROPBRUSH,
                          &useHostBackdrop, sizeof(useHostBackdrop));
    Composition composition;
    if (!CreateDevices() || !CreateComposition(window, composition)) {
        MACISHTYPE_ERROR() << "flyout composition stack unavailable";
        DestroyWindow(window);
        return false;
    }
    ReleaseWindow();
    _window = window;
    _composition = std::move(composition);
    SetWindowLongPtrW(_window, GWLP_USERDATA,
                      reinterpret_cast<LONG_PTR>(this));
    _dpi = GetDpiForWindow(_window);
    _scale = static_cast<float>(_dpi) / 96.0f;
    Subscribe();
    _bornWithEffects = EffectsAvailable();
    return true;
}

// DWM settles whether a window may have a live host backdrop when it
// composes it and never revisits that, so one composed while effects were
// unavailable keeps a dead material, and only a new window brings it back.
bool FlyoutWindow::NeedsNewWindow() const {
    return !_bornWithEffects && EffectsAvailable();
}

bool FlyoutWindow::EffectsAvailable() const {
    return !HighContrastOn() && FlyoutEffectsFast(_capabilities);
}

void FlyoutWindow::ReleaseWindow() {
    Unsubscribe();
    _composition = {};
    _swapChain.Reset();
    _surfaceSize = {};
    if (_window != nullptr) {
        HWND window = _window;
        _window = nullptr;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        DestroyWindow(window);
    }
}

// The factories are made once and kept; the device below them goes with a
// driver reset or a session change, and comes back on the next Render.
bool FlyoutWindow::CreateDevices() {
    if (_d2d != nullptr) {
        return true;
    }
    D2D1_FACTORY_OPTIONS options = {};
    if (_d2dFactory == nullptr &&
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                 __uuidof(ID2D1Factory1), &options,
                                 &_d2dFactory))) {
        return false;
    }
    if (_dwrite == nullptr &&
        FAILED(DWriteCreateFactory(
            DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
            reinterpret_cast<IUnknown **>(_dwrite.GetAddressOf())))) {
        return false;
    }

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   flags, nullptr, 0, D3D11_SDK_VERSION, &_d3d,
                                   nullptr, nullptr);
    if (FAILED(hr)) {
        // Software rasterizer fallback: no GPU (RDP, driver resets).
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                               nullptr, 0, D3D11_SDK_VERSION, &_d3d, nullptr,
                               nullptr);
    }
    if (FAILED(hr)) {
        return false;
    }
    ComPtr<IDXGIDevice> dxgi;
    _d3d.As(&dxgi);
    if (FAILED(_d2dFactory->CreateDevice(dxgi.Get(), &_d2dDevice)) ||
        FAILED(_d2dDevice->CreateDeviceContext(
            D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &_d2d))) {
        ReleaseDevices();
        return false;
    }
    // Everything is laid out in device pixels already.
    _d2d->SetDpi(96.0f, 96.0f);
    _d2d->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

void FlyoutWindow::ReleaseDevices() {
    // Nothing of the old swap chain stays on screen while the new one comes.
    try {
        if (_composition.content != nullptr) {
            _composition.content.Brush(nullptr);
        }
    } catch (winrt::hresult_error const &) {
    }
    _swapChain.Reset();
    _surfaceSize = {};
    _d2d.Reset();
    _d2dDevice.Reset();
    _d3d.Reset();
}

bool FlyoutWindow::CreateComposition(HWND window, Composition &composition) {
    WUC::Compositor compositor = UICompositor();
    if (compositor == nullptr) {
        return false;
    }
    try {
        namespace AbiDesktop = ABI::Windows::UI::Composition::Desktop;
        auto interop = compositor.as<AbiDesktop::ICompositorDesktopInterop>();
        if (FAILED(interop->CreateDesktopWindowTarget(
                window, true,
                reinterpret_cast<AbiDesktop::IDesktopWindowTarget **>(
                    winrt::put_abi(composition.target))))) {
            return false;
        }
        composition.root = compositor.CreateContainerVisual();
        composition.root.RelativeSizeAdjustment({1.0f, 1.0f});
        composition.target.Root(composition.root);

        // The material sits under the swap chain; the D2D pass paints a
        // translucent tint over it. Without the rounded clip the blur
        // squares off the corners.
        composition.backdrop = compositor.CreateSpriteVisual();
        composition.clip = compositor.CreateRoundedRectangleGeometry();
        composition.backdrop.Clip(
            compositor.CreateGeometricClip(composition.clip));
        composition.root.Children().InsertAtTop(composition.backdrop);

        composition.content = compositor.CreateSpriteVisual();
        composition.content.RelativeSizeAdjustment({1.0f, 1.0f});
        composition.root.Children().InsertAtTop(composition.content);
    } catch (winrt::hresult_error const &) {
        return false;
    }
    return true;
}

bool FlyoutWindow::BindSurface() {
    try {
        WUC::Compositor compositor = UICompositor();
        auto interop =
            compositor.as<ABI::Windows::UI::Composition::ICompositorInterop>();
        WUC::ICompositionSurface surface{nullptr};
        if (FAILED(interop->CreateCompositionSurfaceForSwapChain(
                _swapChain.Get(),
                reinterpret_cast<
                    ABI::Windows::UI::Composition::ICompositionSurface **>(
                    winrt::put_abi(surface))))) {
            return false;
        }
        _composition.content.Brush(compositor.CreateSurfaceBrush(surface));
        return true;
    } catch (winrt::hresult_error const &) {
        return false;
    }
}

bool FlyoutWindow::EnsureSwapChain(SIZE size) {
    // Against the buffers, not against the window: the caller hands over the
    // size the layout just decided, so comparing with that one would make
    // every resize a no-op and leave the compositor scaling stale buffers
    // into the new window.
    if (_swapChain != nullptr && size.cx == _surfaceSize.cx &&
        size.cy == _surfaceSize.cy) {
        return true;
    }
    HRESULT hr = S_OK;
    if (_swapChain == nullptr) {
        ComPtr<IDXGIDevice> dxgi;
        _d3d.As(&dxgi);
        ComPtr<IDXGIAdapter> adapter;
        dxgi->GetAdapter(&adapter);
        ComPtr<IDXGIFactory2> factory;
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
        hr = factory->CreateSwapChainForComposition(_d3d.Get(), &description,
                                                    nullptr, &_swapChain);
    } else {
        _d2d->SetTarget(nullptr);
        hr = _swapChain->ResizeBuffers(2, static_cast<UINT>(size.cx),
                                       static_cast<UINT>(size.cy),
                                       DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    }
    // The surface binds the buffer set that existed when it was made, so it
    // has to be rebuilt after every resize as well as on creation.
    if (FAILED(hr) || !BindSurface()) {
        return false;
    }
    _surfaceSize = size;
    return true;
}

void FlyoutWindow::Subscribe() {
    namespace ViewManagement = winrt::Windows::UI::ViewManagement;
    HWND window = _window;
    // The callbacks arrive on other threads, so they only post to the window
    // and let the UI thread do the work.
    auto notify = [window](auto &&, auto &&) {
        PostMessageW(window, c_ThemeMessage, 0, 0);
    };
    try {
        _settings = ViewManagement::UISettings();
        _colorsToken = _settings.ColorValuesChanged(notify);
        _effectsToken = _settings.AdvancedEffectsEnabledChanged(notify);
    } catch (winrt::hresult_error const &) {
    }
    try {
        namespace AbiComposition = ABI::Windows::UI::Composition;
        auto factory =
            winrt::get_activation_factory<WUC::CompositionCapabilities>();
        auto interop =
            factory.as<AbiComposition::Desktop::
                           ICompositionCapabilitiesInteropFactory>();
        winrt::com_ptr<AbiComposition::ICompositionCapabilities> abi;
        if (SUCCEEDED(interop->GetForWindow(_window, abi.put()))) {
            _capabilities = abi.as<WUC::CompositionCapabilities>();
            _capabilitiesToken = _capabilities.Changed(notify);
        }
    } catch (winrt::hresult_error const &) {
    }
}

void FlyoutWindow::Unsubscribe() {
    try {
        if (_settings != nullptr) {
            _settings.ColorValuesChanged(_colorsToken);
            _settings.AdvancedEffectsEnabledChanged(_effectsToken);
            _settings = nullptr;
        }
        if (_capabilities != nullptr) {
            _capabilities.Changed(_capabilitiesToken);
            _capabilities = nullptr;
        }
    } catch (winrt::hresult_error const &) {
    }
}

void FlyoutWindow::RefreshMaterial(ThemeMode mode) {
    _themeMode = mode;
    _theme = ResolveFlyoutTheme(mode);
    _acrylic = _window != nullptr && !_theme.colors.highContrast &&
               FlyoutEffectsFast(_capabilities);
    if (_composition.backdrop == nullptr) {
        return;
    }
    try {
        if (_acrylic) {
            _composition.backdrop.Brush(
                MakeFlyoutMaterial(UICompositor(), _theme.colors));
        } else {
            _composition.backdrop.Brush(nullptr);
        }
    } catch (winrt::hresult_error const &) {
        _acrylic = false;
    }
}

void FlyoutWindow::SetDpi(UINT dpi) {
    if (dpi == 0 || dpi == _dpi) {
        return;
    }
    _dpi = dpi;
    _scale = static_cast<float>(dpi) / 96.0f;
    OnScaleChanged();
}

void FlyoutWindow::PaintFill(const D2D1_ROUNDED_RECT &panel,
                             const D2D1_RECT_F &clip, UINT32 flat,
                             float tintLevel, float tintOpacity) {
    ComPtr<ID2D1SolidColorBrush> brush;
    D2D1_COLOR_F color = D2D1::ColorF(flat);
    if (_acrylic) {
        auto gray = static_cast<UINT32>(tintLevel * 255.0f + 0.5f);
        color = D2D1::ColorF((gray << 16) | (gray << 8) | gray, tintOpacity);
    }
    if (FAILED(_d2d->CreateSolidColorBrush(color, &brush))) {
        return;
    }
    _d2d->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
    _d2d->FillRoundedRectangle(panel, brush.Get());
    _d2d->PopAxisAlignedClip();
}

void FlyoutWindow::DrawShadow(const D2D1_ROUNDED_RECT &panel) {
    ComPtr<ID2D1BitmapRenderTarget> maskTarget;
    if (FAILED(_d2d->CreateCompatibleRenderTarget(
            D2D1::SizeF(static_cast<float>(_windowSize.cx),
                        static_cast<float>(_windowSize.cy)),
            &maskTarget))) {
        return;
    }
    ComPtr<ID2D1SolidColorBrush> maskBrush;
    maskTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black),
                                      &maskBrush);
    maskTarget->BeginDraw();
    maskTarget->Clear(D2D1::ColorF(0, 0.0f));
    maskTarget->FillRoundedRectangle(panel, maskBrush.Get());
    maskTarget->EndDraw();
    ComPtr<ID2D1Bitmap> mask;
    maskTarget->GetBitmap(&mask);
    ComPtr<ID2D1Effect> shadow;
    if (SUCCEEDED(_d2d->CreateEffect(CLSID_D2D1Shadow, &shadow))) {
        shadow->SetInput(0, mask.Get());
        shadow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION,
                         FlyoutMetrics::c_ShadowBlur * _scale);
        D2D1_VECTOR_4F color = {0.0f, 0.0f, 0.0f,
                                FlyoutMetrics::c_ShadowOpacity};
        shadow->SetValue(D2D1_SHADOW_PROP_COLOR, color);
        _d2d->DrawImage(
            shadow.Get(),
            D2D1::Point2F(0, FlyoutMetrics::c_ShadowOffsetY * _scale));
    }
    // The panel body is translucent, so a shadow left underneath it shows
    // through as a veil over the material. Erase the silhouette.
    ComPtr<ID2D1SolidColorBrush> eraser;
    if (SUCCEEDED(_d2d->CreateSolidColorBrush(D2D1::ColorF(0, 0.0f),
                                              &eraser))) {
        _d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        _d2d->FillRoundedRectangle(panel, eraser.Get());
        _d2d->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }
}

// The border sits wholly outside the panel, so the interior keeps its
// measured size with the stroke around it.
void FlyoutWindow::DrawBorder(const D2D1_ROUNDED_RECT &panel) {
    const FlyoutTheme &theme = _theme.colors;
    if (theme.borderWidth <= 0.0f) {
        return;
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(_d2d->CreateSolidColorBrush(WashColor(theme.border), &brush))) {
        return;
    }
    float inflate = theme.borderWidth / 2 * _scale;
    D2D1_ROUNDED_RECT outline = {
        D2D1::RectF(panel.rect.left - inflate, panel.rect.top - inflate,
                    panel.rect.right + inflate, panel.rect.bottom + inflate),
        panel.radiusX + inflate, panel.radiusY + inflate};
    _d2d->DrawRoundedRectangle(outline, brush.Get(),
                               theme.borderWidth * _scale);
}

bool FlyoutWindow::Render() {
    if (_window == nullptr || _windowSize.cx <= 0 || _windowSize.cy <= 0 ||
        !CreateDevices()) {
        return false;
    }
    if (!EnsureSwapChain(_windowSize)) {
        ReleaseDevices();
        return false;
    }
    D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<IDXGISurface> surface;
    ComPtr<ID2D1Bitmap1> bitmap;
    if (FAILED(_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface))) ||
        FAILED(_d2d->CreateBitmapFromDxgiSurface(surface.Get(), &properties,
                                                 &bitmap))) {
        ReleaseDevices();
        return false;
    }
    _d2d->SetTarget(bitmap.Get());
    _d2d->BeginDraw();
    _d2d->Clear(D2D1::ColorF(0, 0.0f));

    D2D1_RECT_F rect = PanelRect();
    float radius = FlyoutMetrics::c_CornerRadius * _scale;
    D2D1_ROUNDED_RECT panel = {rect, radius, radius};
    if (_theme.colors.shadow) {
        DrawShadow(panel);
    }
    DrawFill(panel);
    DrawBorder(panel);
    DrawContent();

    HRESULT endDraw = _d2d->EndDraw();
    _d2d->SetTarget(nullptr);
    HRESULT present = _swapChain->Present(0, 0);
    if (FAILED(endDraw) || FAILED(present)) {
        ReleaseDevices();
        return false;
    }

    // Keep the material clipped to the panel, shadow margin excluded.
    try {
        winrt::Windows::Foundation::Numerics::float2 size = {
            rect.right - rect.left, rect.bottom - rect.top};
        _composition.backdrop.Offset({rect.left, rect.top, 0.0f});
        _composition.backdrop.Size(size);
        _composition.clip.Size(size);
        _composition.clip.CornerRadius({radius, radius});
    } catch (winrt::hresult_error const &) {
        return false;
    }
    return true;
}

LRESULT FlyoutWindow::HandleMessage(UINT message, WPARAM wparam,
                                    LPARAM lparam) {
    switch (message) {
    case WM_PAINT:
        ValidateRect(_window, nullptr);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    // An IME surface never takes the focus, whatever is clicked on it.
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    // High contrast switches announce themselves only through these two.
    case c_ThemeMessage:
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
        if (IsWindowVisible(_window)) {
            RefreshMaterial(_themeMode);
            OnThemeChanged();
            Render();
        }
        return 0;
    // Also carries SPI_SETWORKAREA, which moves whatever hangs off the work
    // area.
    case WM_SETTINGCHANGE:
        if (IsWindowVisible(_window)) {
            RefreshMaterial(_themeMode);
            OnThemeChanged();
            OnDisplayChanged();
            Render();
        }
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        if (IsWindowVisible(_window)) {
            OnDisplayChanged();
            Render();
        }
        return 0;
    default:
        return DefWindowProcW(_window, message, wparam, lparam);
    }
}

LRESULT CALLBACK FlyoutWindow::WindowProc(HWND window, UINT message,
                                          WPARAM wparam, LPARAM lparam) {
    auto *self = reinterpret_cast<FlyoutWindow *>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    return self->HandleMessage(message, wparam, lparam);
}

} // namespace MacishType::Windows
