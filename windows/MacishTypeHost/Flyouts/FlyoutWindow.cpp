#include "FlyoutWindow.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <optional>

#include "../../Common/Log.h"
#include "../../MacishTypeUI/Platform/D2DHelpers.h"
#include "../../MacishTypeUI/Platform/Material.h"
#include "../../MacishTypeUI/Platform/MonitorDpi.h"
#include "../../MacishTypeUI/Platform/SystemTheme.h"

#pragma comment(lib, "dwmapi")

namespace MacishType::Windows {

namespace WUC = winrt::Windows::UI::Composition;
using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeFlyout";

// The shell's windows are read, never sent to: a hung Explorer cannot stall
// the UI thread. One worth reading is shown and placed.
bool ShownRect(HWND window, RECT *rect) {
    return window != nullptr && IsWindowVisible(window) &&
           GetWindowRect(window, rect) && !IsRectEmpty(rect);
}

// The edge of the monitor the taskbar hangs off, if it hangs off this one: a
// strip spanning the monitor along one side, wholly on screen or, auto-
// hidden, all but a sliver past that side.
std::optional<DockEdge> EdgeOf(const RECT &bar, const RECT &monitor) {
    if (bar.right - bar.left >= bar.bottom - bar.top) {
        if (bar.left > monitor.left || bar.right < monitor.right) {
            return std::nullopt;
        }
        if (bar.top <= monitor.top && bar.bottom > monitor.top) {
            return DockEdge::Top;
        }
        if (bar.bottom >= monitor.bottom && bar.top < monitor.bottom) {
            return DockEdge::Bottom;
        }
        return std::nullopt;
    }
    if (bar.top > monitor.top || bar.bottom < monitor.bottom) {
        return std::nullopt;
    }
    if (bar.left <= monitor.left && bar.right > monitor.left) {
        return DockEdge::Left;
    }
    if (bar.right >= monitor.right && bar.left < monitor.right) {
        return DockEdge::Right;
    }
    return std::nullopt;
}

// The primary taskbar lives on the primary monitor and alone has the tray.
// Another monitor's own taskbar may sit on another edge (Windows 10 lets
// each be moved apart); where a monitor has none, the flyout takes the
// primary's edge. Off the primary, it goes to the end matching the side the
// tray is on there. Without a taskbar to read, the bottom-right corner.
FlyoutDock DockOn(const MONITORINFO &info) {
    FlyoutDock dock;
    dock.bounds = info.rcWork;
    dock.tray = {info.rcWork.right, info.rcWork.bottom};
    bool onPrimary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    MONITORINFO primaryInfo = info;
    if (!onPrimary &&
        !GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY),
                         &primaryInfo)) {
        return dock;
    }
    HWND primary = FindWindowW(L"Shell_TrayWnd", nullptr);
    RECT primaryBar = {};
    std::optional<DockEdge> primaryEdge;
    if (ShownRect(primary, &primaryBar)) {
        primaryEdge = EdgeOf(primaryBar, primaryInfo.rcMonitor);
    }
    if (!primaryEdge) {
        return dock;
    }
    RECT bar = primaryBar;
    std::optional<DockEdge> barEdge;
    if (onPrimary) {
        barEdge = primaryEdge;
    } else {
        for (HWND secondary = FindWindowExW(nullptr, nullptr,
                                            L"Shell_SecondaryTrayWnd", nullptr);
             secondary != nullptr && !barEdge;
             secondary = FindWindowExW(nullptr, secondary,
                                       L"Shell_SecondaryTrayWnd", nullptr)) {
            if (ShownRect(secondary, &bar)) {
                barEdge = EdgeOf(bar, info.rcMonitor);
            }
        }
    }
    dock.edge = barEdge.value_or(*primaryEdge);
    RECT tray = {};
    bool trayKnown = ShownRect(
        FindWindowExW(primary, nullptr, L"TrayNotifyWnd", nullptr), &tray);
    if (onPrimary && trayKnown) {
        dock.tray = {(tray.left + tray.right) / 2,
                     (tray.top + tray.bottom) / 2};
    } else {
        // Past the middle of its own taskbar, the tray is at the far end:
        // the right, or the bottom.
        bool farEnd = !trayKnown ||
                      (IsHorizontal(*primaryEdge)
                           ? tray.left + tray.right >=
                                 primaryBar.left + primaryBar.right
                           : tray.top + tray.bottom >=
                                 primaryBar.top + primaryBar.bottom);
        dock.tray = farEnd ? POINT{dock.bounds.right, dock.bounds.bottom}
                           : POINT{dock.bounds.left, dock.bounds.top};
    }
    if (!barEdge) {
        return dock;
    }
    RECT &bounds = dock.bounds;
    switch (dock.edge) {
    case DockEdge::Left:
        bounds.left = std::max(bounds.left, bar.right);
        break;
    case DockEdge::Top:
        bounds.top = std::max(bounds.top, bar.bottom);
        break;
    case DockEdge::Right:
        bounds.right = std::min(bounds.right, bar.left);
        break;
    case DockEdge::Bottom:
        bounds.bottom = std::min(bounds.bottom, bar.top);
        break;
    }
    return dock;
}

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
        if (!_effects.NeedsNewWindow() || IsWindowVisible(_window) ||
            !Create()) {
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
    if (!UIDevices().Create() || !CreateComposition(window, composition)) {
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
    _effects.Watch(_window, c_ThemeMessage);
    _effects.NoteHostBackdrop();
    return true;
}

void FlyoutWindow::ReleaseWindow() {
    _effects.Release();
    _composition = {};
    if (_window != nullptr) {
        HWND window = _window;
        _window = nullptr;
        // The timer and the mouse tracking go with the window.
        _ticking = false;
        _mouseTracked = false;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
        DestroyWindow(window);
    }
}

void FlyoutWindow::ReleaseDevices() {
    _composition.window.Detach();
    UIDevices().ReleaseIfLost();
}

bool FlyoutWindow::CreateComposition(HWND window, Composition &composition) {
    if (!composition.window.Create(window, true)) {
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

void FlyoutWindow::RefreshMaterial(ThemeMode mode) {
    _themeMode = mode;
    _theme = ThemeFor(mode);
    _acrylic = _effects.MaterialLive();
    if (_composition.backdrop == nullptr) {
        return;
    }
    try {
        if (_acrylic) {
            _composition.backdrop.Brush(
                MakeMaterial(UICompositor(), _theme.colors.material));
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

void FlyoutWindow::Reposition(POINT anchor) {
    _anchor = anchor;
    PlaceWindow(anchor, true);
}

// The dock is taken when the flyout opens and kept while it stays up: an
// auto-hidden taskbar sliding in or out moves neither the edge nor the work
// area, and the stock flyout stays where it opened through that. Whatever
// does move them -- the taskbar to another edge, the work area, a monitor,
// which never shares a work area with another -- lays the panel out afresh.
void FlyoutWindow::PlaceWindow(POINT anchor, bool fresh) {
    if (_repositioning) {
        return;
    }
    _repositioning = true;
    HMONITOR monitor = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    if (!GetMonitorInfoW(monitor, &info)) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &info.rcWork, 0);
    }
    SetDpi(DpiForMonitor(monitor));
    FlyoutDock dock = DockOn(info);
    if (fresh || dock.edge != _dock.edge ||
        !EqualRect(&info.rcWork, &_dockWork)) {
        _dock = dock;
        _dockWork = info.rcWork;
    }
    POINT origin = Layout(_dock);
    SetWindowPos(_window, HWND_TOPMOST, origin.x, origin.y, _windowSize.cx,
                 _windowSize.cy, SWP_NOACTIVATE);
    _repositioning = false;
}

void FlyoutWindow::OnDesktopChanged() {
    PlaceWindow(_anchor, false);
    OnDisplayChanged();
    Raise(false);
}

void FlyoutWindow::Raise(bool show) {
    SetWindowPos(_window, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                     (show ? SWP_SHOWWINDOW : 0));
}

// The span runs along the taskbar, the depth away from it. The taskbar is
// at the window's near end (its origin) when it is on the left or the top.
POINT FlyoutWindow::PlacePanel(const FlyoutDock &dock, float panelWidth,
                               float panelHeight, POINT center) {
    LONG margin = std::lround(FlyoutMetrics::c_ShadowMargin * _scale);
    LONG inset = CornerInset();
    bool horizontal = IsHorizontal(dock.edge);
    bool nearEnd = dock.edge == DockEdge::Left || dock.edge == DockEdge::Top;
    // The margin on both sides of the span; in depth, the inset on the
    // taskbar's side and the margin on the far one.
    LONG span = std::lround(
        ((horizontal ? panelWidth : panelHeight) +
         2 * FlyoutMetrics::c_ShadowMargin) *
        _scale);
    float panelDepth = (horizontal ? panelHeight : panelWidth) * _scale;
    LONG depth = std::lround(panelDepth) + margin + inset;
    _windowSize = horizontal ? SIZE{span, depth} : SIZE{depth, span};
    auto marginOffset = static_cast<float>(margin);
    auto restDepth = static_cast<float>(nearEnd ? inset : margin);
    float step = nearEnd ? -1.0f : 1.0f;
    _frame.panelOrigin = horizontal ? D2D1::Point2F(marginOffset, restDepth)
                                    : D2D1::Point2F(restDepth, marginOffset);
    _frame.panelSize = D2D1::SizeF(panelWidth * _scale, panelHeight * _scale);
    _frame.slideAxis = horizontal ? D2D1::Point2F(0.0f, step)
                                  : D2D1::Point2F(step, 0.0f);
    _frame.slideDistance = nearEnd ? restDepth + panelDepth
                                   : static_cast<float>(depth) - marginOffset;
    // Over the span the panel is the window less a margin on either side.
    const RECT &bounds = dock.bounds;
    LONG panelSpan = span - 2 * margin;
    LONG spanStart = horizontal ? bounds.left : bounds.top;
    LONG spanEnd = horizontal ? bounds.right : bounds.bottom;
    LONG spanCenter = horizontal ? center.x : center.y;
    LONG spanOrigin =
        std::max(spanStart + inset, std::min(spanCenter - panelSpan / 2,
                                             spanEnd - inset - panelSpan)) -
        margin;
    LONG depthOrigin = nearEnd ? (horizontal ? bounds.top : bounds.left)
                               : (horizontal ? bounds.bottom : bounds.right) -
                                     depth;
    return horizontal ? POINT{spanOrigin, depthOrigin}
                      : POINT{depthOrigin, spanOrigin};
}

D2D1_SIZE_F FlyoutWindow::MaxPanelSize(const FlyoutDock &dock) const {
    LONG insets = 2 * CornerInset();
    const RECT &bounds = dock.bounds;
    return D2D1::SizeF(
        static_cast<float>(bounds.right - bounds.left - insets) / _scale,
        static_cast<float>(bounds.bottom - bounds.top - insets) / _scale);
}

LONG FlyoutWindow::CornerInset() const {
    return static_cast<LONG>(FlyoutMetrics::c_CornerInset * _scale);
}

D2D1_RECT_F FlyoutWindow::SlidRect(float offset) const {
    float left = _frame.panelOrigin.x + _frame.slideAxis.x * offset;
    float top = _frame.panelOrigin.y + _frame.slideAxis.y * offset;
    return D2D1::RectF(left, top, left + _frame.panelSize.width,
                       top + _frame.panelSize.height);
}

D2D1_ROUNDED_RECT FlyoutWindow::PanelShape() const {
    float radius = FlyoutMetrics::c_CornerRadius * _scale;
    return {PanelRect(), radius, radius};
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
    if (FAILED(Context()->CreateSolidColorBrush(color, &brush))) {
        return;
    }
    Context()->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_ALIASED);
    Context()->FillRoundedRectangle(panel, brush.Get());
    Context()->PopAxisAlignedClip();
}

// Without the geometry the layer still goes on, unmasked, for the pop.
void FlyoutWindow::PushPanelClip() {
    D2D1_ROUNDED_RECT panel = PanelShape();
    ComPtr<ID2D1Factory> factory;
    Context()->GetFactory(&factory);
    ComPtr<ID2D1RoundedRectangleGeometry> geometry;
    factory->CreateRoundedRectangleGeometry(panel, &geometry);
    Context()->PushLayer(D2D1::LayerParameters1(panel.rect, geometry.Get()),
                         nullptr);
}

void FlyoutWindow::DrawShadow(const D2D1_ROUNDED_RECT &panel) {
    DrawRoundedShadow(Context(), panel,
                      D2D1::SizeF(static_cast<float>(_windowSize.cx),
                                  static_cast<float>(_windowSize.cy)),
                      FlyoutMetrics::c_ShadowBlur * _scale,
                      D2D1::ColorF(0, FlyoutMetrics::c_ShadowOpacity),
                      D2D1::Point2F(0, FlyoutMetrics::c_ShadowOffsetY * _scale));
    EraseRounded(Context(), panel);
}

// The border sits wholly outside the panel, so the interior keeps its
// measured size with the stroke around it.
void FlyoutWindow::DrawBorder(const D2D1_ROUNDED_RECT &panel) {
    const FlyoutTheme &theme = _theme.colors;
    if (theme.borderWidth <= 0.0f) {
        return;
    }
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(Context()->CreateSolidColorBrush(WashColor(theme.border),
                                                       &brush))) {
        return;
    }
    float inflate = theme.borderWidth / 2 * _scale;
    D2D1_ROUNDED_RECT outline = {
        D2D1::RectF(panel.rect.left - inflate, panel.rect.top - inflate,
                    panel.rect.right + inflate, panel.rect.bottom + inflate),
        panel.radiusX + inflate, panel.radiusY + inflate};
    Context()->DrawRoundedRectangle(outline, brush.Get(),
                                           theme.borderWidth * _scale);
}

bool FlyoutWindow::Render() {
    if (_window == nullptr || _windowSize.cx <= 0 || _windowSize.cy <= 0 ||
        !UIDevices().Create()) {
        return false;
    }
    if (!_composition.window.EnsureSwapChain(UIDevices().d3d.Get(),
                                             _windowSize) ||
        !_composition.window.BeginDraw(Context(), 96.0f)) {
        ReleaseDevices();
        return false;
    }

    D2D1_ROUNDED_RECT panel = PanelShape();
    // The shadow goes with the material, as the stock's does.
    if (_acrylic) {
        DrawShadow(panel);
    }
    DrawFill(panel);
    DrawBorder(panel);
    DrawContent();

    if (FAILED(_composition.window.EndDraw(Context()))) {
        ReleaseDevices();
        return false;
    }

    // Keep the material clipped to the panel, shadow margin excluded.
    try {
        const D2D1_RECT_F &rect = panel.rect;
        winrt::Windows::Foundation::Numerics::float2 size = {
            rect.right - rect.left, rect.bottom - rect.top};
        _composition.backdrop.Offset({rect.left, rect.top, 0.0f});
        _composition.backdrop.Size(size);
        _composition.clip.Size(size);
        _composition.clip.CornerRadius({panel.radiusX, panel.radiusY});
    } catch (winrt::hresult_error const &) {
        return false;
    }
    return true;
}

void FlyoutWindow::Invalidate() {
    StartTicking();
    Render();
}

// Setting a timer that is running starts its wait over, and a touchpad's
// wheel messages come fast enough to keep putting it off.
void FlyoutWindow::StartTicking() {
    if (!_ticking) {
        _ticking = SetTimer(_window, c_AnimationTimer, 8, nullptr) != 0;
    }
}

void FlyoutWindow::StopTicking() {
    KillTimer(_window, c_AnimationTimer);
    _ticking = false;
}

// The scrollbar's holds keep the timer alive without moving a pixel; only a
// frame that moved one is worth drawing.
void FlyoutWindow::Tick() {
    bool repaint = false;
    bool busy = Advance(&repaint);
    if (repaint) {
        Render();
    }
    if (!busy) {
        StopTicking();
    }
}

void FlyoutWindow::ReleaseMouse() {
    if (GetCapture() == _window) {
        ReleaseCapture();
    }
}

LRESULT FlyoutWindow::HandleMessage(UINT message, WPARAM wparam,
                                    LPARAM lparam) {
    POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
    switch (message) {
    case WM_MOUSEMOVE:
        if (!_mouseTracked) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, _window, 0};
            TrackMouseEvent(&track);
            _mouseTracked = true;
        }
        OnMouseMove(point);
        return 0;
    case WM_MOUSELEAVE:
        _mouseTracked = false;
        OnMouseLeave();
        return 0;
    case WM_LBUTTONDOWN:
        OnButtonDown(point);
        return 0;
    case WM_LBUTTONUP:
        OnButtonUp(point);
        return 0;
    // Also sent for capturing again what is captured already.
    case WM_CAPTURECHANGED:
        if (reinterpret_cast<HWND>(lparam) != _window) {
            OnCaptureLost();
        }
        return 0;
    case WM_MOUSEWHEEL:
        OnWheel(GET_WHEEL_DELTA_WPARAM(wparam));
        return 0;
    case WM_TIMER:
        if (wparam == c_AnimationTimer) {
            Tick();
        }
        return 0;
    case WM_PAINT:
        ValidateRect(_window, nullptr);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    // An IME surface never takes the focus, whatever is clicked on it.
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    // Theme, color and effects changes.
    case c_ThemeMessage:
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
        NoteThemeNotification(message, wparam);
        if (IsWindowVisible(_window)) {
            RefreshMaterial(_themeMode);
            OnThemeChanged();
            Render();
        }
        return 0;
    // Also carries SPI_SETWORKAREA, which moves whatever hangs off the work
    // area.
    case WM_SETTINGCHANGE:
        NoteThemeNotification(message, wparam);
        if (IsWindowVisible(_window)) {
            RefreshMaterial(_themeMode);
            OnThemeChanged();
            OnDesktopChanged();
            Invalidate();
        }
        return 0;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        if (IsWindowVisible(_window)) {
            OnDesktopChanged();
            Invalidate();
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
