#include "Popup.h"

#include <dwmapi.h>
#include <windowsx.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.Numerics.h>

#include <algorithm>
#include <cmath>

#include "../Platform/UICompositor.h"
#include "../Platform/WindowComposition.h"
#include "Window.h"

#pragma comment(lib, "dwmapi")
#pragma comment(lib, "windowsapp")

namespace MacishType::Windows {

namespace {

namespace WUC = winrt::Windows::UI::Composition;

// What the EffectsWatch posts to the window.
constexpr UINT c_EffectsMessage = WM_APP;

} // namespace

Popup::Popup(const wchar_t *className, float margin, float radius)
    : _className(className), _margin(margin), _radius(radius) {}

Popup::~Popup() {
    // Nothing held, so the capture going with the window draws nothing.
    ResetPointer();
    if (_hwnd != nullptr) {
        DestroyWindow(_hwnd);
    }
}

bool Popup::IsOpen() const {
    return _owner != nullptr && _owner->_popup == this;
}

void Popup::Close() {
    ResetPointer();
    if (_hwnd != nullptr) {
        if (GetCapture() == _hwnd) {
            ReleaseCapture();
        }
        ShowWindow(_hwnd, SW_HIDE);
    }
    _surface.Detach();
    if (IsOpen()) {
        _owner->_popup = nullptr;
        _owner->Invalidate();
    }
}

bool Popup::Prepare(Window &owner) {
    if (_hwnd != nullptr && _owner == &owner && !_effects.NeedsNewWindow()) {
        return true;
    }
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW windowClass{sizeof(windowClass)};
    windowClass.lpfnWndProc = Proc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = _className;
    RegisterClassExW(&windowClass);
    HWND hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOOLWINDOW |
                                    WS_EX_NOACTIVATE,
                                _className, L"", WS_POPUP, 0, 0, 10, 10,
                                owner.Hwnd(), nullptr, instance, nullptr);
    if (hwnd == nullptr) {
        return _hwnd != nullptr && _owner == &owner;
    }
    BOOL useHostBackdrop = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_HOSTBACKDROPBRUSH, &useHostBackdrop,
                          sizeof(useHostBackdrop));
    Surface surface;
    if (!surface.Create(hwnd, false)) {
        DestroyWindow(hwnd);
        return _hwnd != nullptr && _owner == &owner;
    }
    // The old window, if any, goes only once the new one stands.
    if (_hwnd != nullptr) {
        if (IsOpen()) {
            Close();
        }
        SetWindowLongPtrW(_hwnd, GWLP_USERDATA, 0);
        DestroyWindow(_hwnd);
    }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    WUC::Compositor compositor = UICompositor();
    ResetPointer();
    _owner = &owner;
    _hwnd = hwnd;
    _surface = surface;
    _material = compositor.CreateSpriteVisual();
    _shape = compositor.CreateRoundedRectangleGeometry();
    _material.Clip(compositor.CreateGeometricClip(_shape));
    _surface.Composition().Root().Children().InsertAtBottom(_material);
    _effects.Release();
    _effects.Watch(hwnd, c_EffectsMessage);
    _effects.NoteHostBackdrop();
    OnCreated();
    return true;
}

UINT Popup::Dpi() const {
    return _owner != nullptr ? _owner->Dpi() : USER_DEFAULT_SCREEN_DPI;
}

float Popup::Scale() const { return static_cast<float>(Dpi()) / 96.0f; }

D2D1_POINT_2F Popup::ToEpx(POINT point) const {
    float scale = Scale();
    return D2D1::Point2F(static_cast<float>(point.x) / scale,
                         static_cast<float>(point.y) / scale);
}

D2D1_POINT_2F Popup::ToEpx(LPARAM lParam) const {
    return ToEpx(POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
}

D2D1_RECT_F Popup::Panel() const {
    return D2D1::RectF(_margin, _margin, _margin + _panel.width,
                       _margin + _panel.height);
}

D2D1_SIZE_F Popup::Extent() const {
    return D2D1::SizeF(_panel.width + 2 * _margin, _panel.height + 2 * _margin);
}

Widget *Popup::Anchor() const {
    return _anchorId != 0 ? FindWidget(_anchorId) : nullptr;
}

RECT Popup::WorkArea() const {
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(
        MonitorFromWindow(_owner != nullptr ? _owner->Hwnd() : nullptr,
                          MONITOR_DEFAULTTONEAREST),
        &monitor);
    return monitor.rcWork;
}

void Popup::Place(float panelLeft, float panelTop, D2D1_SIZE_F panel,
                  UINT flags) {
    _panel = panel;
    float scale = Scale();
    SetWindowPos(
        _hwnd, HWND_TOP,
        static_cast<int>(std::lround(panelLeft - _margin * scale)),
        static_cast<int>(std::lround(panelTop - _margin * scale)),
        static_cast<int>(std::lround((panel.width + 2 * _margin) * scale)),
        static_cast<int>(std::lround((panel.height + 2 * _margin) * scale)),
        flags);
}

void Popup::PlaceOnWorkArea(float panelLeft, float panelTop, D2D1_SIZE_F panel,
                            bool acrossOnly) {
    float scale = Scale();
    RECT work = WorkArea();
    auto kept = [scale](float at, LONG low, LONG high, float size) {
        return std::max(static_cast<float>(low),
                        std::min(at, static_cast<float>(high) - size * scale));
    };
    panelLeft = kept(panelLeft, work.left, work.right, panel.width);
    if (!acrossOnly) {
        panelTop = kept(panelTop, work.top, work.bottom, panel.height);
    }
    Place(panelLeft, panelTop, panel, SWP_NOACTIVATE);
    PlaceBacking();
    Render();
}

void Popup::PlaceBacking() {
    float scale = Scale();
    D2D1_RECT_F panel = Panel();
    winrt::Windows::Foundation::Numerics::float2 size{
        (panel.right - panel.left) * scale, (panel.bottom - panel.top) * scale};
    _material.Offset({panel.left * scale, panel.top * scale, 0});
    _material.Size(size);
    _shape.Size(size);
    _shape.CornerRadius({_radius * scale, _radius * scale});
    ApplyBacking();
}

void Popup::Render() {
    if (_hwnd == nullptr) {
        return;
    }
    _surface.Render(Dpi(), [this](Canvas &canvas) { Draw(canvas); });
}

void Popup::Open() {
    if (_owner->_popup != nullptr && _owner->_popup != this) {
        _owner->_popup->Close();
    }
    ShowWindow(_hwnd, SW_SHOWNOACTIVATE);
    _owner->_popup = this;
    _owner->Invalidate();
}

WUC::ContainerVisual Popup::Root() const {
    return _surface.Composition().Root();
}

void Popup::FadeIn(std::chrono::milliseconds duration) {
    WUC::Compositor compositor = UICompositor();
    auto animation = compositor.CreateScalarKeyFrameAnimation();
    animation.InsertKeyFrame(0.0f, 0.0f);
    animation.InsertKeyFrame(1.0f, 1.0f,
                             compositor.CreateLinearEasingFunction());
    animation.Duration(duration);
    Root().StartAnimation(L"Opacity", animation);
}

void Popup::SlideIn(float distance, std::chrono::milliseconds duration) {
    WUC::Compositor compositor = UICompositor();
    auto easing =
        compositor.CreateCubicBezierEasingFunction({0.0f, 0.0f}, {0.0f, 1.0f});
    for (WUC::Visual layer : Root().Children()) {
        float rest = layer.Offset().y;
        auto animation = compositor.CreateScalarKeyFrameAnimation();
        animation.InsertKeyFrame(0.0f, rest + distance);
        animation.InsertKeyFrame(1.0f, rest, easing);
        animation.Duration(duration);
        layer.StartAnimation(L"Offset.Y", animation);
    }
}

void Popup::StopReveal() {
    WUC::ContainerVisual root = Root();
    root.StopAnimation(L"Opacity");
    root.Opacity(1);
    for (WUC::Visual layer : root.Children()) {
        layer.StopAnimation(L"Offset.Y");
    }
}

LRESULT Popup::OnMessage(UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCHITTEST: {
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(_hwnd, &point);
        D2D1_RECT_F panel = Panel();
        D2D1_RECT_F outline = D2D1::RectF(panel.left - 1, panel.top - 1,
                                          panel.right + 1, panel.bottom + 1);
        return Contains(outline, ToEpx(point)) ? HTCLIENT : HTTRANSPARENT;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
    case WM_MOUSELEAVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_CAPTURECHANGED:
        OnPointer(message, lParam);
        return 0;
    case WM_MOUSEWHEEL:
        OnWheel(GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    case c_EffectsMessage:
        ApplyBacking();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(_hwnd, &paint);
        EndPaint(_hwnd, &paint);
        return 0;
    }
    }
    return DefWindowProcW(_hwnd, message, wParam, lParam);
}

LRESULT CALLBACK Popup::Proc(HWND hwnd, UINT message, WPARAM wParam,
                             LPARAM lParam) {
    auto *popup =
        reinterpret_cast<Popup *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (popup == nullptr || popup->_hwnd != hwnd) {
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    if (message == WM_NCDESTROY) {
        // The owner went, taking its popups with it.
        if (popup->IsOpen()) {
            popup->_owner->_popup = nullptr;
        }
        popup->ResetPointer();
        popup->_effects.Release();
        popup->_hwnd = nullptr;
        popup->_owner = nullptr;
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
    return popup->OnMessage(message, wParam, lParam);
}

void Popup::OnPointer(UINT message, LPARAM lParam) {
    switch (message) {
    case WM_MOUSEMOVE: {
        int part = PartAt(ToEpx(lParam));
        if (_pressedPart >= 0 && part != _pressedPart) {
            part = -1;
        }
        if (part != _hoveredPart || _keyboardHover) {
            SetHover(part, false);
            Render();
        }
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, _hwnd, 0};
        TrackMouseEvent(&track);
        break;
    }
    case WM_MOUSELEAVE:
        if (_pressedPart < 0 && _hoveredPart >= 0 && !_keyboardHover) {
            SetHover(-1, false);
            Render();
        }
        break;
    case WM_LBUTTONDOWN: {
        int part = PartAt(ToEpx(lParam));
        if (part >= 0 && CanPress(part)) {
            _pressedPart = part;
            SetHover(part, false);
            SetCapture(_hwnd);
            OnPartPressed(part);
            Render();
        }
        break;
    }
    case WM_LBUTTONUP: {
        int pressed = _pressedPart;
        int part = PartAt(ToEpx(lParam));
        bool changed = pressed >= 0 || part != _hoveredPart || _keyboardHover;
        if (pressed >= 0) {
            _pressedPart = -1;
            ReleaseCapture();
            OnPressEnded();
        }
        SetHover(part, false);
        if (changed) {
            Render();
        }
        // Last, as what it sets off may close or reopen the popup.
        if (part >= 0 && part == pressed) {
            OnPartClicked(part);
        }
        break;
    }
    case WM_CAPTURECHANGED:
        if (_pressedPart >= 0) {
            _pressedPart = -1;
            OnPressEnded();
            Render();
        }
        break;
    }
}

void Popup::ResetPointer() {
    int pressed = _pressedPart;
    _pressedPart = -1;
    SetHover(-1, false);
    if (pressed >= 0) {
        OnPressEnded();
    }
}

// The flat backing is also what shows while effects are off, and while the
// window keeps a dead backdrop until it is made again.
void Popup::ApplyBacking() {
    WUC::Compositor compositor = UICompositor();
    MaterialBacking backing = Backing();
    if (_effects.MaterialLive()) {
        _material.Brush(MakeMaterial(compositor, backing.material));
        return;
    }
    auto channel = [](float value) {
        return static_cast<uint8_t>(std::lround(value * 255));
    };
    _material.Brush(compositor.CreateColorBrush(winrt::Windows::UI::Color{
        255, channel(backing.flat.r), channel(backing.flat.g),
        channel(backing.flat.b)}));
}

} // namespace MacishType::Windows
