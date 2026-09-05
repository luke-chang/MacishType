#include "WinishTooltip.h"

#include <d2d1effects.h>

#include <algorithm>

#include "WinishBand.h"
#include "WinishComposition.h"
#include "WinishMetrics.h"

namespace MacishType::Windows {

namespace M = WinishMetrics;
using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t c_TooltipClass[] = L"MacishTypeTooltip";

float MeasureWidth(IDWriteFactory *factory, IDWriteTextFormat *format,
                   const std::wstring &text) {
    if (text.empty()) {
        return 0.0f;
    }
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(factory->CreateTextLayout(text.c_str(),
                                         static_cast<UINT32>(text.size()),
                                         format, 1e6f, 1e6f, &layout))) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics = {};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

} // namespace

WinishTooltip::~WinishTooltip() {
    if (_window != nullptr) {
        DestroyWindow(_window);
    }
}

float WinishTooltip::VisibleWidth(const Devices &devices,
                                  const std::wstring &text, float scale) {
    return MeasureWidth(devices.dwrite, devices.format, text) +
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
    if (_swapChain != nullptr && size.cx == _swapChainSize.cx &&
        size.cy == _swapChainSize.cy) {
        return true;
    }
    HRESULT hr = S_OK;
    if (_swapChain == nullptr) {
        ComPtr<IDXGIDevice> dxgiDevice;
        devices.d3d->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
        ComPtr<IDXGIAdapter> adapter;
        dxgiDevice->GetAdapter(&adapter);
        ComPtr<IDXGIFactory2> dxgiFactory;
        adapter->GetParent(IID_PPV_ARGS(&dxgiFactory));

        DXGI_SWAP_CHAIN_DESC1 description = {};
        description.Width = static_cast<UINT>(size.cx);
        description.Height = static_cast<UINT>(size.cy);
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        description.BufferCount = 2;
        description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        description.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        hr = dxgiFactory->CreateSwapChainForComposition(
            devices.d3d, &description, nullptr, &_swapChain);
        if (SUCCEEDED(hr) && _dcompTarget == nullptr) {
            hr = devices.dcomp->CreateTargetForHwnd(_window, TRUE,
                                                    &_dcompTarget);
            if (SUCCEEDED(hr)) {
                hr = devices.dcomp->CreateVisual(&_dcompVisual);
            }
        }
        if (SUCCEEDED(hr)) {
            _dcompVisual->SetContent(_swapChain.Get());
            _dcompTarget->SetRoot(_dcompVisual.Get());
            devices.dcomp->Commit();
        }
    } else {
        devices.d2d->SetTarget(nullptr);
        hr = _swapChain->ResizeBuffers(2, static_cast<UINT>(size.cx),
                                       static_cast<UINT>(size.cy),
                                       DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    }
    if (FAILED(hr)) {
        ReleaseDeviceResources();
        return false;
    }
    _swapChainSize = size;
    return true;
}

bool WinishTooltip::Show(const Devices &devices, HWND owner,
                         std::wstring text, float scale,
                         const ThemeColors &theme, POINT topLeft,
                         float opacity) {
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
    if (!EnsureComposition(devices, windowSize) ||
        !Render(devices, theme, opacity)) {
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

bool WinishTooltip::Render(const Devices &devices, const ThemeColors &theme,
                           float opacity) {
    if (_swapChain == nullptr || devices.d2d == nullptr) {
        return false;
    }
    ComPtr<IDXGISurface> surface;
    _swapChain->GetBuffer(0, IID_PPV_ARGS(&surface));
    D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap1> target;
    if (FAILED(devices.d2d->CreateBitmapFromDxgiSurface(
            surface.Get(), &properties, &target))) {
        ReleaseDeviceResources();
        return false;
    }
    devices.d2d->SetTarget(target.Get());
    devices.d2d->BeginDraw();
    devices.d2d->Clear(D2D1::ColorF(0, 0.0f));

    float scale = _scale;
    float margin = M::c_TooltipShadowMargin * scale;
    float border = M::c_BorderThickness * scale;
    float radius = M::c_TooltipCornerRadius * scale;
    D2D1_RECT_F visible = D2D1::RectF(margin, margin,
                                      margin + _visibleWidth,
                                      margin + _visibleHeight);

    // The whole flyout fades as one: a layer carries the opacity.
    devices.d2d->PushLayer(
        D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr,
                               D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                               D2D1::IdentityMatrix(), opacity),
        nullptr);

    ComPtr<ID2D1SolidColorBrush> brush;
    devices.d2d->CreateSolidColorBrush(theme.tooltipShadow, &brush);

    // Self-drawn shadow, same family as the panel's but lighter.
    ComPtr<ID2D1BitmapRenderTarget> maskTarget;
    if (SUCCEEDED(devices.d2d->CreateCompatibleRenderTarget(
            D2D1::SizeF(_visibleWidth, _visibleHeight), &maskTarget))) {
        ComPtr<ID2D1SolidColorBrush> maskBrush;
        maskTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black),
                                          &maskBrush);
        maskTarget->BeginDraw();
        maskTarget->Clear(D2D1::ColorF(0, 0.0f));
        maskTarget->FillRoundedRectangle(
            {D2D1::RectF(0, 0, _visibleWidth, _visibleHeight), radius,
             radius},
            maskBrush.Get());
        maskTarget->EndDraw();
        ComPtr<ID2D1Bitmap> mask;
        maskTarget->GetBitmap(&mask);
        ComPtr<ID2D1Effect> shadow;
        if (SUCCEEDED(devices.d2d->CreateEffect(CLSID_D2D1Shadow,
                                                &shadow))) {
            shadow->SetInput(0, mask.Get());
            shadow->SetValue(
                D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION,
                M::c_TooltipShadowBlurStandardDeviation * scale);
            D2D1_VECTOR_4F color = {theme.tooltipShadow.r,
                                    theme.tooltipShadow.g,
                                    theme.tooltipShadow.b,
                                    theme.tooltipShadow.a};
            shadow->SetValue(D2D1_SHADOW_PROP_COLOR, color);
            devices.d2d->DrawImage(
                shadow.Get(),
                D2D1::Point2F(margin,
                              margin +
                                  M::c_TooltipShadowOffsetY * scale));
        }
    }

    // Fill inside the 1px frame so the semi-transparent frame composites
    // over whatever is behind.
    brush->SetColor(theme.panelFill);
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

    devices.d2d->PopLayer();
    HRESULT hr = devices.d2d->EndDraw();
    devices.d2d->SetTarget(nullptr);
    if (SUCCEEDED(hr)) {
        hr = _swapChain->Present(0, 0);
    }
    if (FAILED(hr)) {
        ReleaseDeviceResources();
        return false;
    }
    return true;
}

void WinishTooltip::MoveTo(POINT topLeft) {
    if (_window == nullptr) {
        return;
    }
    int margin = static_cast<int>(M::c_TooltipShadowMargin * _scale + 0.5f);
    SetWindowPos(_window, nullptr, topLeft.x - margin, topLeft.y - margin, 0,
                 0, SWP_NOACTIVATE | SWP_NOSIZE | SWP_NOZORDER);
}

// Dropping the swap chain is what keeps the previous text off the next
// reveal: a window carries its last presented frame across a hide.
void WinishTooltip::Hide(const Devices &devices) {
    if (_window != nullptr) {
        ShowWindow(_window, SW_HIDE);
    }
    DropSwapChain(devices.dcomp, _dcompVisual.Get(), _swapChain,
                  _swapChainSize);
}

void WinishTooltip::ReleaseDeviceResources() {
    _dcompVisual.Reset();
    _dcompTarget.Reset();
    _swapChain.Reset();
    _swapChainSize = {};
}

} // namespace MacishType::Windows
