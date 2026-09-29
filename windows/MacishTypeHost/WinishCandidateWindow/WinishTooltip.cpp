#include "WinishTooltip.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "../D2DHelpers.h"
#include "../DWriteHelpers.h"
#include "WinishBand.h"
#include "WinishMetrics.h"

namespace MacishType::Windows {

namespace M = WinishMetrics;
using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t c_TooltipClass[] = L"MacishTypeTooltip";

} // namespace

WinishTooltip::~WinishTooltip() {
    if (_window != nullptr) {
        DestroyWindow(_window);
    }
}

float WinishTooltip::VisibleWidth(const Devices &devices,
                                  const std::wstring &text, float scale) {
    return MeasureTextWidth(devices.dwrite, devices.format, text) +
           2.0f * M::c_TooltipPaddingX * scale;
}

LRESULT CALLBACK WinishTooltip::WindowProc(HWND window, UINT message,
                                           WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_PAINT:
        ValidateRect(window, nullptr);
        return 0;
    // The pointer reaches the panel underneath; HTTRANSPARENT requires it to
    // be on this thread, which it is.
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

void WinishTooltip::EnsureWindow(HWND owner) {
    if (_window != nullptr) {
        return;
    }
    static ATOM classAtom = 0;
    if (classAtom == 0) {
        WNDCLASSW windowClass = {};
        windowClass.lpfnWndProc = &WinishTooltip::WindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = c_TooltipClass;
        classAtom = RegisterClassW(&windowClass);
    }
    // Owned by the panel so the window manager keeps it above; see
    // WM_NCHITTEST for the mouse pass-through. The flyout follows the panel
    // in both orderings that matter: topmost only when the panel is, and in
    // the panel's z-order band -- without the band it would be left behind
    // the shell surface the panel has climbed past.
    DWORD exStyle =
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP;
    if ((GetWindowLongPtrW(owner, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) {
        exStyle |= WS_EX_TOPMOST;
    }
    _window = CreateBandedWindow(exStyle, classAtom, WS_POPUP, 0, 0, 10, 10,
                                 owner, WindowBand(owner));
}

bool WinishTooltip::EnsureComposition(const Devices &devices, SIZE size) {
    if (!_composition.Create(_window) ||
        !_composition.EnsureSwapChain(devices.d3d, size)) {
        ReleaseDeviceResources();
        return false;
    }
    return true;
}

bool WinishTooltip::Show(const Devices &devices, HWND owner,
                         std::wstring text, float scale,
                         const ThemeColors &theme, POINT topLeft) {
    EnsureWindow(owner);
    if (_window == nullptr || text.empty()) {
        return false;
    }
    _text = std::move(text);
    _scale = scale;
    _visibleWidth = VisibleWidth(devices, _text, scale);
    _visibleHeight = M::c_TooltipHeight * scale;
    float margin = M::c_TooltipShadowMargin * scale;
    SIZE windowSize = {
        static_cast<LONG>(_visibleWidth + 2.0f * margin + 0.5f),
        static_cast<LONG>(_visibleHeight + 2.0f * margin + 0.5f)};
    if (!EnsureComposition(devices, windowSize) || !Render(devices, theme)) {
        return false;
    }
    bool topmost =
        (GetWindowLongPtrW(_window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    SetWindowPos(_window, topmost ? HWND_TOPMOST : HWND_TOP,
                 topLeft.x - static_cast<int>(margin + 0.5f),
                 topLeft.y - static_cast<int>(margin + 0.5f), windowSize.cx,
                 windowSize.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}

bool WinishTooltip::Render(const Devices &devices,
                           const ThemeColors &theme) {
    if (_composition.SwapChain() == nullptr || devices.d2d == nullptr) {
        return false;
    }
    if (!_composition.BeginDraw(devices.d2d)) {
        ReleaseDeviceResources();
        return false;
    }

    float scale = _scale;
    float margin = M::c_TooltipShadowMargin * scale;
    float border = M::c_BorderThickness * scale;
    float radius = M::c_TooltipCornerRadius * scale;
    D2D1_RECT_F visible = D2D1::RectF(margin, margin,
                                      margin + _visibleWidth,
                                      margin + _visibleHeight);

    DrawRoundedShadow(
        devices.d2d,
        {D2D1::RectF(0, 0, _visibleWidth, _visibleHeight), radius, radius},
        D2D1::SizeF(_visibleWidth, _visibleHeight),
        M::c_TooltipShadowBlurStandardDeviation * scale, theme.tooltipShadow,
        D2D1::Point2F(margin, margin + M::c_TooltipShadowOffsetY * scale));

    // Fill inside the 1px frame so the semi-transparent frame composites
    // over whatever is behind.
    ComPtr<ID2D1SolidColorBrush> brush;
    devices.d2d->CreateSolidColorBrush(theme.panelFill, &brush);
    devices.d2d->FillRoundedRectangle(
        {D2D1::RectF(visible.left + border, visible.top + border,
                     visible.right - border, visible.bottom - border),
         radius - border, radius - border},
        brush.Get());

    ComPtr<IDWriteTextLayout> textLayout;
    if (SUCCEEDED(devices.dwrite->CreateTextLayout(
            _text.c_str(), static_cast<UINT32>(_text.size()),
            devices.format, _visibleWidth, _visibleHeight, &textLayout))) {
        DWRITE_TEXT_METRICS metrics = {};
        textLayout->GetMetrics(&metrics);
        brush->SetColor(theme.textPrimary);
        devices.d2d->DrawTextLayout(
            D2D1::Point2F(visible.left + M::c_TooltipPaddingX * scale,
                          visible.top +
                              (_visibleHeight - metrics.height) / 2.0f),
            textLayout.Get(), brush.Get());
    }

    brush->SetColor(theme.flyoutStroke);
    devices.d2d->DrawRoundedRectangle(
        {D2D1::RectF(visible.left + border / 2.0f,
                     visible.top + border / 2.0f,
                     visible.right - border / 2.0f,
                     visible.bottom - border / 2.0f),
         radius, radius},
        brush.Get(), border);

    if (FAILED(_composition.EndDraw(devices.d2d))) {
        ReleaseDeviceResources();
        return false;
    }
    return true;
}

void WinishTooltip::Fade(float from, float to) {
    namespace WUC = winrt::Windows::UI::Composition;
    WUC::ContainerVisual root = _composition.Root();
    if (root == nullptr) {
        return;
    }
    try {
        if (from == to) {
            root.Opacity(to);
            return;
        }
        WUC::Compositor compositor = root.Compositor();
        WUC::ScalarKeyFrameAnimation animation =
            compositor.CreateScalarKeyFrameAnimation();
        WUC::LinearEasingFunction linear =
            compositor.CreateLinearEasingFunction();
        animation.InsertKeyFrame(0.0f, from, linear);
        animation.InsertKeyFrame(1.0f, to, linear);
        float ms = std::max(1.0f, std::fabs(to - from) * M::c_TooltipFadeMs);
        animation.Duration(
            std::chrono::duration_cast<winrt::Windows::Foundation::TimeSpan>(
                std::chrono::duration<float, std::milli>(ms)));
        root.StartAnimation(L"Opacity", animation);
    } catch (winrt::hresult_error const &) {
    }
}

void WinishTooltip::MoveTo(POINT topLeft) {
    if (_window == nullptr) {
        return;
    }
    int margin = static_cast<int>(M::c_TooltipShadowMargin * _scale + 0.5f);
    SetWindowPos(_window, nullptr, topLeft.x - margin, topLeft.y - margin, 0,
                 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOZORDER);
}

void WinishTooltip::Hide() {
    if (_window != nullptr) {
        ShowWindow(_window, SW_HIDE);
    }
    _composition.Detach();
}

void WinishTooltip::ReleaseDeviceResources() { _composition.Reset(); }

} // namespace MacishType::Windows
