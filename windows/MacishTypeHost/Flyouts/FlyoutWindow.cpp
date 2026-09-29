#include "FlyoutWindow.h"

#include <dwmapi.h>
#include <windows.ui.composition.interop.h>

#include "../../Common/Log.h"
#include "../D2DHelpers.h"
#include "FlyoutMaterial.h"

#pragma comment(lib, "coremessaging")
#pragma comment(lib, "dwmapi")
#pragma comment(lib, "dxguid")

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
    if (!_devices.Create() || !CreateComposition(window, composition)) {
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
    if (_window != nullptr) {
        HWND window = _window;
        _window = nullptr;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        DestroyWindow(window);
    }
}

void FlyoutWindow::ReleaseDevices() {
    _composition.window.Detach();
    _devices.ReleaseDevice();
}

bool FlyoutWindow::CreateComposition(HWND window, Composition &composition) {
    if (!composition.window.Create(window)) {
        return false;
    }
    try {
        // The material sits under the swap chain; the D2D pass paints a
        // translucent tint over it. Without the rounded clip the blur
        // squares off the corners.
        WUC::Compositor compositor = UICompositor();
        composition.backdrop = compositor.CreateSpriteVisual();
        composition.clip = compositor.CreateRoundedRectangleGeometry();
        composition.backdrop.Clip(
            compositor.CreateGeometricClip(composition.clip));
        composition.window.Root().Children().InsertAtBottom(
            composition.backdrop);
    } catch (winrt::hresult_error const &) {
        return false;
    }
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
    if (FAILED(_devices.context->CreateSolidColorBrush(color, &brush))) {
        return;
    }
    _devices.context->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
    _devices.context->FillRoundedRectangle(panel, brush.Get());
    _devices.context->PopAxisAlignedClip();
}

void FlyoutWindow::DrawShadow(const D2D1_ROUNDED_RECT &panel) {
    DrawRoundedShadow(_devices.context.Get(), panel,
                      D2D1::SizeF(static_cast<float>(_windowSize.cx),
                                  static_cast<float>(_windowSize.cy)),
                      FlyoutMetrics::c_ShadowBlur * _scale,
                      D2D1::ColorF(0, FlyoutMetrics::c_ShadowOpacity),
                      D2D1::Point2F(0, FlyoutMetrics::c_ShadowOffsetY * _scale));
    // The panel body is translucent, so a shadow left underneath it shows
    // through as a veil over the material. Erase the silhouette.
    ComPtr<ID2D1SolidColorBrush> eraser;
    if (SUCCEEDED(_devices.context->CreateSolidColorBrush(D2D1::ColorF(0, 0.0f),
                                                          &eraser))) {
        _devices.context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        _devices.context->FillRoundedRectangle(panel, eraser.Get());
        _devices.context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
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
    if (FAILED(_devices.context->CreateSolidColorBrush(WashColor(theme.border),
                                                       &brush))) {
        return;
    }
    float inflate = theme.borderWidth / 2 * _scale;
    D2D1_ROUNDED_RECT outline = {
        D2D1::RectF(panel.rect.left - inflate, panel.rect.top - inflate,
                    panel.rect.right + inflate, panel.rect.bottom + inflate),
        panel.radiusX + inflate, panel.radiusY + inflate};
    _devices.context->DrawRoundedRectangle(outline, brush.Get(),
                                           theme.borderWidth * _scale);
}

bool FlyoutWindow::Render() {
    if (_window == nullptr || _windowSize.cx <= 0 || _windowSize.cy <= 0 ||
        !_devices.Create()) {
        return false;
    }
    if (!_composition.window.EnsureSwapChain(_devices.d3d.Get(),
                                             _windowSize) ||
        !_composition.window.BeginDraw(_devices.context.Get())) {
        ReleaseDevices();
        return false;
    }

    D2D1_RECT_F rect = PanelRect();
    float radius = FlyoutMetrics::c_CornerRadius * _scale;
    D2D1_ROUNDED_RECT panel = {rect, radius, radius};
    if (_theme.colors.shadow) {
        DrawShadow(panel);
    }
    DrawFill(panel);
    DrawBorder(panel);
    DrawContent();

    if (FAILED(_composition.window.EndDraw(_devices.context.Get()))) {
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
