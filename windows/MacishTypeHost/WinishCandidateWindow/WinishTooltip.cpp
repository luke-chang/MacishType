#include "WinishTooltip.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "../../MacishTypeUI/Platform/D2DDevices.h"
#include "../../MacishTypeUI/Platform/D2DHelpers.h"
#include "../../MacishTypeUI/Platform/DWriteHelpers.h"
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

float WinishTooltip::VisibleWidth(IDWriteTextFormat *format,
                                  const std::wstring &text, float scale) {
    return MeasureTextWidth(UIDevices().dwrite.Get(), format, text) +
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

bool WinishTooltip::EnsureComposition(SIZE size) {
    bool fresh = _composition.Root() == nullptr;
    if (!_composition.Create(_window, true) ||
        !_composition.EnsureSwapChain(UIDevices().d3d.Get(), size)) {
        _composition.Detach();
        UIDevices().ReleaseIfLost();
        return false;
    }
    if (fresh) {
        ResetOpacity();
    }
    return true;
}

// Fades run from the compositor's current value, so a new tree (which
// starts opaque) and a hidden one (which a hide mid-fade would leave partway
// up) are both put at zero.
void WinishTooltip::ResetOpacity() {
    winrt::Windows::UI::Composition::ContainerVisual root = _composition.Root();
    if (root == nullptr) {
        return;
    }
    try {
        root.StopAnimation(L"Opacity");
        root.Opacity(0.0f);
    } catch (winrt::hresult_error const &) {
    }
}

bool WinishTooltip::Show(IDWriteTextFormat *format, HWND owner,
                         std::wstring text, float scale, float height,
                         const ThemeColors &theme, bool shadows,
                         POINT topLeft) {
    EnsureWindow(owner);
    if (_window == nullptr || text.empty()) {
        return false;
    }
    _format = format;
    _text = std::move(text);
    _scale = scale;
    _visibleWidth = VisibleWidth(format, _text, scale);
    _visibleHeight = height * scale;
    float margin = M::c_TooltipShadowMargin * scale;
    SIZE windowSize = {
        static_cast<LONG>(_visibleWidth + 2.0f * margin + 0.5f),
        static_cast<LONG>(_visibleHeight + 2.0f * margin + 0.5f)};
    if (!EnsureComposition(windowSize) || !Render(theme, shadows)) {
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

bool WinishTooltip::Render(const ThemeColors &theme, bool shadows) {
    ID2D1DeviceContext *context = UIDevices().context.Get();
    if (_composition.SwapChain() == nullptr || context == nullptr ||
        _format == nullptr) {
        return false;
    }
    if (!_composition.BeginDraw(context, 96.0f)) {
        _composition.Detach();
        UIDevices().ReleaseIfLost();
        return false;
    }

    float scale = _scale;
    float margin = M::c_TooltipShadowMargin * scale;
    float border = M::c_BorderThickness * scale;
    float radius = M::c_TooltipCornerRadius * scale;
    D2D1_RECT_F visible = D2D1::RectF(margin, margin,
                                      margin + _visibleWidth,
                                      margin + _visibleHeight);

    if (shadows) {
        DrawRoundedShadow(
            context,
            {D2D1::RectF(0, 0, _visibleWidth, _visibleHeight), radius,
             radius},
            D2D1::SizeF(_visibleWidth, _visibleHeight),
            M::c_TooltipShadowBlurStandardDeviation * scale,
            theme.tooltipShadow,
            D2D1::Point2F(margin,
                          margin + M::c_TooltipShadowOffsetY * scale));
    }

    // Fill inside the 1px frame so the semi-transparent frame composites
    // over whatever is behind.
    ComPtr<ID2D1SolidColorBrush> brush;
    context->CreateSolidColorBrush(theme.panelFill, &brush);
    context->FillRoundedRectangle(
        {D2D1::RectF(visible.left + border, visible.top + border,
                     visible.right - border, visible.bottom - border),
         radius - border, radius - border},
        brush.Get());

    ComPtr<IDWriteTextLayout> textLayout;
    if (SUCCEEDED(UIDevices().dwrite->CreateTextLayout(
            _text.c_str(), static_cast<UINT32>(_text.size()), _format.Get(),
            _visibleWidth, _visibleHeight, &textLayout))) {
        DWRITE_TEXT_METRICS metrics = {};
        textLayout->GetMetrics(&metrics);
        brush->SetColor(theme.textPrimary);
        context->DrawTextLayout(
            D2D1::Point2F(visible.left + M::c_TooltipPaddingX * scale,
                          visible.top +
                              (_visibleHeight - metrics.height) / 2.0f),
            textLayout.Get(), brush.Get());
    }

    brush->SetColor(theme.flyoutStroke);
    context->DrawRoundedRectangle(
        {D2D1::RectF(visible.left + border / 2.0f,
                     visible.top + border / 2.0f,
                     visible.right - border / 2.0f,
                     visible.bottom - border / 2.0f),
         radius, radius},
        brush.Get(), border);

    if (FAILED(_composition.EndDraw(context))) {
        _composition.Detach();
        UIDevices().ReleaseIfLost();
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
        WUC::Compositor compositor = root.Compositor();
        WUC::ScalarKeyFrameAnimation animation =
            compositor.CreateScalarKeyFrameAnimation();
        // The compositor's own current value starts the run, so a retarget
        // mid-fade never steps; `from` only sizes the duration.
        animation.InsertExpressionKeyFrame(0.0f, L"this.StartingValue");
        animation.InsertKeyFrame(1.0f, to,
                                 compositor.CreateLinearEasingFunction());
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
    ResetOpacity();
}

} // namespace MacishType::Windows
