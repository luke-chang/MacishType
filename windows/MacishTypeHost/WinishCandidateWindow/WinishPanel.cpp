#include "WinishPanel.h"

#include <windowsx.h>

#include <d2d1effects.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <shellscalingapi.h>

#include <algorithm>

#include "WinishMetrics.h"

#pragma comment(lib, "d2d1")
#pragma comment(lib, "d3d11")
#pragma comment(lib, "dcomp")
#pragma comment(lib, "dwrite")
#pragma comment(lib, "dxguid") // effect CLSIDs
#pragma comment(lib, "shcore")

namespace MacishType::Windows {

namespace M = WinishMetrics;
using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeCandidateWindow";

// The IME language, not the user's UI language: keeps the CJK font
// fallback stable on machines whose display language differs.
constexpr wchar_t c_Locale[] = L"zh-TW";

UINT DpiForMonitor(HMONITOR monitor) {
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY))) {
        return 96;
    }
    return dpiX;
}

// Measures a single-line layout's width for the column formula.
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

WinishPanel::WinishPanel(ClickSink onClick) : _onClick(std::move(onClick)) {}

WinishPanel::~WinishPanel() {
    if (_window != nullptr) {
        SetWindowLongPtrW(_window, GWLP_USERDATA, 0);
        DestroyWindow(_window);
    }
}

void WinishPanel::EnsureWindow() {
    if (_window != nullptr) {
        return;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSW windowClass = {};
        windowClass.lpfnWndProc = &WinishPanel::WindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = c_WindowClass;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        RegisterClassW(&windowClass);
        registered = true;
    }
    _window = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
            WS_EX_NOREDIRECTIONBITMAP,
        c_WindowClass, L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    if (_window != nullptr) {
        SetWindowLongPtrW(_window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(this));
    }
}

bool WinishPanel::EnsureDeviceResources() {
    if (_d2dContext != nullptr) {
        return true;
    }

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE,
                                   nullptr, flags, nullptr, 0,
                                   D3D11_SDK_VERSION, &_d3dDevice, nullptr,
                                   nullptr);
    if (FAILED(hr)) {
        // Software rasterizer fallback: no GPU (RDP, driver resets).
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                               nullptr, 0, D3D11_SDK_VERSION, &_d3dDevice,
                               nullptr, nullptr);
    }
    if (FAILED(hr)) {
        return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    _d3dDevice.As(&dxgiDevice);

    D2D1_FACTORY_OPTIONS options = {};
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                 __uuidof(ID2D1Factory1), &options,
                                 &_d2dFactory))) {
        ReleaseDeviceResources();
        return false;
    }
    if (FAILED(_d2dFactory->CreateDevice(dxgiDevice.Get(), &_d2dDevice)) ||
        FAILED(_d2dDevice->CreateDeviceContext(
            D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &_d2dContext))) {
        ReleaseDeviceResources();
        return false;
    }
    // Every metric is pre-scaled to physical pixels: keep the context at
    // 96 DPI so one DIP stays one pixel.
    _d2dContext->SetDpi(96.0f, 96.0f);
    _d2dContext->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    if (FAILED(DCompositionCreateDevice(dxgiDevice.Get(),
                                        IID_PPV_ARGS(&_dcompDevice))) ||
        FAILED(_dcompDevice->CreateTargetForHwnd(_window, TRUE,
                                                 &_dcompTarget)) ||
        FAILED(_dcompDevice->CreateVisual(&_dcompVisual))) {
        ReleaseDeviceResources();
        return false;
    }

    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                                   __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown **>(
                                       _dwriteFactory.GetAddressOf())))) {
        ReleaseDeviceResources();
        return false;
    }
    return true;
}

void WinishPanel::ReleaseDeviceResources() {
    _candidateFormat.Reset();
    _annotationFormat.Reset();
    _iconArrowFormat.Reset();
    _iconExpandFormat.Reset();
    _formatFontSize = 0;
    _formatDpi = 0;
    _dcompVisual.Reset();
    _dcompTarget.Reset();
    _dcompDevice.Reset();
    _d2dContext.Reset();
    _d2dDevice.Reset();
    _d2dFactory.Reset();
    _swapChain.Reset();
    _d3dDevice.Reset();
    _dwriteFactory.Reset();
}

bool WinishPanel::EnsureTextFormats(int fontSize, UINT dpi) {
    if (_candidateFormat != nullptr && _formatFontSize == fontSize &&
        _formatDpi == dpi) {
        return true;
    }
    float scale = M::Scaled(1.0f, dpi);
    auto make = [&](const wchar_t *family, float size,
                    ComPtr<IDWriteTextFormat> &format) {
        format.Reset();
        return SUCCEEDED(_dwriteFactory->CreateTextFormat(
            family, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            size * scale, c_Locale, &format));
    };
    if (!make(L"Segoe UI", static_cast<float>(fontSize),
              _candidateFormat) ||
        !make(L"Segoe UI", M::TierFor(fontSize).indexFontSize,
              _indexFormat) ||
        !make(L"Segoe UI", M::c_AnnotationFontSize,
              _annotationFormat) ||
        !make(L"Segoe Fluent Icons", M::c_IconArrowSize, _iconArrowFormat) ||
        !make(L"Segoe Fluent Icons", M::c_IconExpandSize,
              _iconExpandFormat)) {
        return false;
    }
    _formatFontSize = fontSize;
    _formatDpi = dpi;
    return true;
}

WinishPanel::Layout WinishPanel::ComputeLayout(UINT dpi,
                                               const RECT &workArea) {
    Layout layout;
    layout.scale = static_cast<float>(dpi) / 96.0f;
    float scale = layout.scale;

    M::FontTier tier = M::TierFor(_snapshot.fontSize);
    layout.rowHeight = tier.rowHeight * scale;

    // Column width: max(min, textStart + content + tail + dots gutter).
    // Candidates and annotations are two non-overlapping columns: the
    // annotation column starts after the longest candidate, so the
    // content width is the sum of the two maxima (the original never
    // exhibits mixed-length candidates with annotations; project call).
    // Width follows the rows on screen: the original resizes per page.
    float textWidth = 0.0f;
    float annotationWidth = 0.0f;
    for (const Row &row : _snapshot.rows) {
        textWidth = std::max(
            textWidth, MeasureWidth(_dwriteFactory.Get(),
                                    _candidateFormat.Get(), row.text));
        annotationWidth = std::max(
            annotationWidth,
            MeasureWidth(_dwriteFactory.Get(), _annotationFormat.Get(),
                         row.annotation));
    }
    float contentWidth = textWidth;
    if (annotationWidth > 0.0f) {
        contentWidth += M::c_AnnotationGap * scale + annotationWidth;
    }
    float columnWidth =
        std::max(M::c_ColumnMinWidthList * scale,
                 (M::c_TextStartX + M::c_TailPadding + M::c_DotsGutter) *
                         scale +
                     contentWidth);
    // Pathological long candidates: cap the column at the work area and
    // let the text layouts trim with an ellipsis.
    float chromeWidth =
        2.0f * (M::c_BorderThickness + M::c_ListPadding) * scale;
    float maxColumnWidth = static_cast<float>(workArea.right -
                                              workArea.left) -
                           2.0f * M::c_WorkAreaPadding * scale - chromeWidth;
    layout.columnWidth = std::min(columnWidth, maxColumnWidth);

    layout.panelWidth = chromeWidth + layout.columnWidth;
    int rowSlots = std::max(_snapshot.rowSlots,
                            static_cast<int>(_snapshot.rows.size()));
    layout.panelHeight =
        (2.0f * (M::c_BorderThickness + M::c_ListPadding) +
         M::c_BorderThickness + M::c_FooterHeight) *
            scale +
        static_cast<float>(rowSlots) * layout.rowHeight;

    layout.panelOrigin = {M::c_ShadowMarginLeft * scale,
                          M::c_ShadowMarginTop * scale};
    layout.windowSize = {
        static_cast<LONG>(layout.panelWidth +
                          (M::c_ShadowMarginLeft + M::c_ShadowMarginRight) *
                              scale +
                          0.5f),
        static_cast<LONG>(layout.panelHeight +
                          (M::c_ShadowMarginTop + M::c_ShadowMarginBottom) *
                              scale +
                          0.5f)};
    return layout;
}

// Positioning per the project's rules: hug the caret (zero gap), flip
// above when below does not fit, fall back beside the composition when
// neither fits (left first), and keep the visible frame c_WorkAreaPadding
// away from every work-area edge. All physical pixels.
RECT WinishPanel::PositionPanel(const Layout &layout,
                                const RECT &workArea) const {
    float scale = layout.scale;
    float pad = M::c_WorkAreaPadding * scale;
    float width = layout.panelWidth;
    float height = layout.panelHeight;
    const RECT &anchor = _snapshot.anchor;

    float left = static_cast<float>(anchor.left);
    float top = static_cast<float>(anchor.bottom) + M::c_CaretGapY * scale;

    if (top + height > static_cast<float>(workArea.bottom) - pad) {
        float flippedTop = static_cast<float>(anchor.top) -
                           M::c_CaretGapY * scale - height;
        if (flippedTop >= static_cast<float>(workArea.top) + pad) {
            top = flippedTop;
        } else {
            // Neither below nor above: beside the composition, left first.
            float sideLeft = static_cast<float>(anchor.left) -
                             M::c_CaretGapX * scale - width;
            if (sideLeft >= static_cast<float>(workArea.left) + pad) {
                left = sideLeft;
            } else {
                left = static_cast<float>(anchor.right) +
                       M::c_CaretGapX * scale;
            }
            top = std::clamp(static_cast<float>(anchor.top),
                             static_cast<float>(workArea.top) + pad,
                             std::max(static_cast<float>(workArea.top) + pad,
                                      static_cast<float>(workArea.bottom) -
                                          pad - height));
        }
    }

    left = std::clamp(left, static_cast<float>(workArea.left) + pad,
                      std::max(static_cast<float>(workArea.left) + pad,
                               static_cast<float>(workArea.right) - pad -
                                   width));

    RECT panel;
    panel.left = static_cast<LONG>(left + 0.5f);
    panel.top = static_cast<LONG>(top + 0.5f);
    panel.right = panel.left + static_cast<LONG>(width + 0.5f);
    panel.bottom = panel.top + static_cast<LONG>(height + 0.5f);
    return panel;
}

void WinishPanel::Show(Snapshot snapshot) {
    EnsureWindow();
    if (_window == nullptr) {
        return;
    }
    _snapshot = std::move(snapshot);
    if (_snapshot.rows.empty()) {
        Hide();
        return;
    }
    if (!EnsureDeviceResources()) {
        return;
    }

    HMONITOR monitor =
        MonitorFromRect(&_snapshot.anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    UINT dpi = DpiForMonitor(monitor);
    if (!EnsureTextFormats(_snapshot.fontSize, dpi)) {
        return;
    }

    _layout = ComputeLayout(dpi, info.rcWork);
    RECT panelRect = PositionPanel(_layout, info.rcWork);

    // (Re)size the swap chain to the window, then render.
    SIZE size = _layout.windowSize;
    HRESULT hr = S_OK;
    if (_swapChain == nullptr) {
        ComPtr<IDXGIDevice> dxgiDevice;
        _d3dDevice.As(&dxgiDevice);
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
            _d3dDevice.Get(), &description, nullptr, &_swapChain);
        if (SUCCEEDED(hr)) {
            _dcompVisual->SetContent(_swapChain.Get());
            _dcompTarget->SetRoot(_dcompVisual.Get());
            _dcompDevice->Commit();
        }
    } else {
        _d2dContext->SetTarget(nullptr);
        hr = _swapChain->ResizeBuffers(2, static_cast<UINT>(size.cx),
                                       static_cast<UINT>(size.cy),
                                       DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    }
    if (FAILED(hr)) {
        ReleaseDeviceResources();
        return;
    }

    // A fresh snapshot resets the mouse visuals; hover stays suppressed
    // until the mouse truly moves (the original's keyboard behavior).
    _hoverRow = _snapshot.forcedHoverRow;
    _pressedRow = _snapshot.forcedPressedRow;
    _hoverButton = -1;
    _pressedButton = -1;
    _hoverSuppressed = true;

    if (!RenderFrame()) {
        return;
    }

    SetWindowPos(_window, HWND_TOPMOST,
                 panelRect.left -
                     static_cast<int>(_layout.panelOrigin.x + 0.5f),
                 panelRect.top -
                     static_cast<int>(_layout.panelOrigin.y + 0.5f),
                 size.cx, size.cy, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

bool WinishPanel::RenderFrame() {
    if (_swapChain == nullptr || _d2dContext == nullptr ||
        _snapshot.rows.empty()) {
        return false;
    }
    ComPtr<IDXGISurface> surface;
    _swapChain->GetBuffer(0, IID_PPV_ARGS(&surface));
    D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap1> target;
    if (FAILED(_d2dContext->CreateBitmapFromDxgiSurface(
            surface.Get(), &properties, &target))) {
        ReleaseDeviceResources();
        return false;
    }
    _d2dContext->SetTarget(target.Get());

    ThemeColors theme = ResolveTheme(_snapshot.themeMode);
    _d2dContext->BeginDraw();
    Draw(_layout, theme);
    HRESULT hr = _d2dContext->EndDraw();
    _d2dContext->SetTarget(nullptr);
    if (SUCCEEDED(hr)) {
        hr = _swapChain->Present(0, 0);
    }
    if (FAILED(hr)) {
        // Device lost (driver reset, session change): rebuild next Show.
        ReleaseDeviceResources();
        return false;
    }
    return true;
}

void WinishPanel::Hide() {
    if (_window != nullptr) {
        ShowWindow(_window, SW_HIDE);
    }
}

void WinishPanel::DrawShadow(const Layout &layout,
                             const ThemeColors &theme) {
    float scale = layout.scale;
    // Rasterize the panel silhouette, blur it, and lay it down first.
    ComPtr<ID2D1BitmapRenderTarget> maskTarget;
    if (FAILED(_d2dContext->CreateCompatibleRenderTarget(
            D2D1::SizeF(layout.panelWidth, layout.panelHeight),
            &maskTarget))) {
        return;
    }
    ComPtr<ID2D1SolidColorBrush> maskBrush;
    maskTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black),
                                      &maskBrush);
    maskTarget->BeginDraw();
    maskTarget->Clear(D2D1::ColorF(0, 0.0f));
    D2D1_ROUNDED_RECT silhouette = {
        D2D1::RectF(0, 0, layout.panelWidth, layout.panelHeight),
        M::c_CornerRadius * scale, M::c_CornerRadius * scale};
    maskTarget->FillRoundedRectangle(silhouette, maskBrush.Get());
    maskTarget->EndDraw();

    ComPtr<ID2D1Bitmap> mask;
    maskTarget->GetBitmap(&mask);
    ComPtr<ID2D1Effect> shadow;
    if (FAILED(_d2dContext->CreateEffect(CLSID_D2D1Shadow, &shadow))) {
        return;
    }
    shadow->SetInput(0, mask.Get());
    shadow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION,
                     M::c_ShadowBlurStandardDeviation * scale);
    D2D1_VECTOR_4F color = {theme.shadow.r, theme.shadow.g, theme.shadow.b,
                            theme.shadow.a};
    shadow->SetValue(D2D1_SHADOW_PROP_COLOR, color);
    _d2dContext->DrawImage(
        shadow.Get(),
        D2D1::Point2F(layout.panelOrigin.x,
                      layout.panelOrigin.y + M::c_ShadowOffsetY * scale));
}

void WinishPanel::Draw(const Layout &layout, const ThemeColors &theme) {
    float scale = layout.scale;
    _d2dContext->Clear(D2D1::ColorF(0, 0.0f));

    DrawShadow(layout, theme);

    ComPtr<ID2D1SolidColorBrush> brush;
    _d2dContext->CreateSolidColorBrush(theme.panelFill, &brush);

    // Panel base: the fill sits inside the 1px frame (radius 7 + 1px
    // frame = outer radius 8), so the semi-transparent frame composites
    // over whatever is behind the window, exactly like the original.
    float originX = layout.panelOrigin.x;
    float originY = layout.panelOrigin.y;
    float border = M::c_BorderThickness * scale;
    D2D1_ROUNDED_RECT panel = {
        D2D1::RectF(originX + border, originY + border,
                    originX + layout.panelWidth - border,
                    originY + layout.panelHeight - border),
        (M::c_CornerRadius - M::c_BorderThickness) * scale,
        (M::c_CornerRadius - M::c_BorderThickness) * scale};
    _d2dContext->FillRoundedRectangle(panel, brush.Get());
    float columnLeft = originX + (M::c_BorderThickness + M::c_ListPadding) *
                                     scale;
    float listTop = originY + (M::c_BorderThickness + M::c_ListPadding) *
                                  scale;
    // The list area spans the height slots, not just the populated rows:
    // the dots grid stays centered even on a short last page.
    float listBottom =
        listTop + static_cast<float>(std::max(
                      _snapshot.rowSlots,
                      static_cast<int>(_snapshot.rows.size()))) *
                      layout.rowHeight;

    // Rows.
    for (size_t i = 0; i < _snapshot.rows.size(); i++) {
        const Row &row = _snapshot.rows[i];
        float rowTop = listTop + static_cast<float>(i) * layout.rowHeight;
        bool selected = static_cast<int>(i) == _snapshot.highlight;
        bool hovered = static_cast<int>(i) == _hoverRow;
        bool pressed = static_cast<int>(i) == _pressedRow;

        // Six states, three counterintuitive rules verified against the
        // original: hover and selected share one fill; both at once turn
        // LIGHTER (tertiary); pressing a selected row restores the
        // secondary fill and shortens the indicator.
        const D2D1_COLOR_F *rowFill = nullptr;
        if (selected) {
            rowFill = (hovered && !pressed) ? &theme.subtleTertiary
                                            : &theme.subtleSecondary;
        } else if (pressed) {
            rowFill = &theme.subtleTertiary;
        } else if (hovered) {
            rowFill = &theme.subtleSecondary;
        }
        if (rowFill != nullptr) {
            brush->SetColor(*rowFill);
            D2D1_ROUNDED_RECT highlight = {
                D2D1::RectF(columnLeft + M::c_RowInset * scale,
                            rowTop + M::c_RowInset * scale,
                            columnLeft + layout.columnWidth -
                                M::c_RowInset * scale,
                            rowTop + layout.rowHeight -
                                M::c_RowInset * scale),
                M::c_HighlightCornerRadius * scale,
                M::c_HighlightCornerRadius * scale};
            _d2dContext->FillRoundedRectangle(highlight, brush.Get());
        }
        if (selected) {
            float indicatorHeight =
                (pressed ? M::c_IndicatorPressedHeight
                         : M::c_IndicatorHeight) *
                scale;
            brush->SetColor(theme.accent);
            float indicatorTop =
                rowTop + (layout.rowHeight - indicatorHeight) / 2.0f;
            D2D1_ROUNDED_RECT indicator = {
                D2D1::RectF(columnLeft + M::c_IndicatorX * scale,
                            indicatorTop,
                            columnLeft + (M::c_IndicatorX +
                                          M::c_IndicatorWidth) *
                                             scale,
                            indicatorTop + indicatorHeight),
                M::c_IndicatorWidth * scale / 2.0f,
                M::c_IndicatorWidth * scale / 2.0f};
            _d2dContext->FillRoundedRectangle(indicator, brush.Get());
        }
        // A pressed unselected row dims its text to secondary.
        const D2D1_COLOR_F &rowTextColor =
            (!selected && pressed) ? theme.textSecondary
                                   : theme.textPrimary;

        auto makeLayout = [&](const std::wstring &text,
                              IDWriteTextFormat *format, float maxWidth,
                              ComPtr<IDWriteTextLayout> &textLayout) {
            if (text.empty() ||
                FAILED(_dwriteFactory->CreateTextLayout(
                    text.c_str(), static_cast<UINT32>(text.size()), format,
                    maxWidth, layout.rowHeight, &textLayout))) {
                return false;
            }
            DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER,
                                        0, 0};
            ComPtr<IDWriteInlineObject> ellipsis;
            _dwriteFactory->CreateEllipsisTrimmingSign(textLayout.Get(),
                                                       &ellipsis);
            textLayout->SetTrimming(&trimming, ellipsis.Get());
            textLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            return true;
        };
        auto baselineOf = [](IDWriteTextLayout *textLayout) {
            DWRITE_LINE_METRICS line = {};
            UINT32 count = 1;
            textLayout->GetLineMetrics(&line, 1, &count);
            return line;
        };

        // One shared text baseline per row, derived from the candidate
        // text (the original lays the digit, candidate, and radical on a
        // single line; per-part vertical centering drifts the digits).
        float annotationWidth =
            row.annotation.empty()
                ? 0.0f
                : MeasureWidth(_dwriteFactory.Get(),
                               _annotationFormat.Get(), row.annotation);
        float textMaxWidth =
            layout.columnWidth -
            (M::c_TextStartX + M::c_TailPadding + M::c_DotsGutter) * scale;
        if (annotationWidth > 0.0f) {
            textMaxWidth -= annotationWidth + M::c_AnnotationGap * scale;
        }
        ComPtr<IDWriteTextLayout> textLayout;
        if (!makeLayout(row.text, _candidateFormat.Get(), textMaxWidth,
                        textLayout)) {
            continue;
        }
        DWRITE_LINE_METRICS textLine = baselineOf(textLayout.Get());
        float rowBaseline = rowTop +
                            (layout.rowHeight - textLine.height) / 2.0f +
                            textLine.baseline;

        auto drawAtBaseline = [&](IDWriteTextLayout *part, float x,
                                  bool centerOnX,
                                  const D2D1_COLOR_F &color) {
            DWRITE_LINE_METRICS line = {};
            UINT32 count = 1;
            part->GetLineMetrics(&line, 1, &count);
            DWRITE_TEXT_METRICS metrics = {};
            part->GetMetrics(&metrics);
            float top = rowBaseline - line.baseline;
            float left = centerOnX ? x - metrics.width / 2.0f : x;
            brush->SetColor(color);
            _d2dContext->DrawTextLayout(D2D1::Point2F(left, top), part,
                                        brush.Get());
        };

        ComPtr<IDWriteTextLayout> labelLayout;
        if (makeLayout(row.label, _indexFormat.Get(),
                       M::c_TextStartX * scale, labelLayout)) {
            drawAtBaseline(labelLayout.Get(),
                           columnLeft + M::c_IndexCenterX * scale, true,
                           theme.textSecondary);
        }

        drawAtBaseline(textLayout.Get(),
                       columnLeft + M::c_TextStartX * scale, false,
                       rowTextColor);

        // The annotation column is right-aligned (ragged left, verified
        // against the original) and shares the row baseline.
        if (annotationWidth > 0.0f) {
            float rightEdge = columnLeft + layout.columnWidth -
                              (M::c_TailPadding + M::c_DotsGutter) * scale;
            ComPtr<IDWriteTextLayout> annotationLayout;
            if (makeLayout(row.annotation, _annotationFormat.Get(),
                           annotationWidth + 4.0f, annotationLayout)) {
                drawAtBaseline(annotationLayout.Get(),
                               rightEdge - annotationWidth, false,
                               theme.textSecondary);
            }
        }
    }

    // Page dots: a fixed grid centered in the list area; the active dot
    // grows concentrically.
    if (_snapshot.pageCount > 1) {
        int dotCount = std::min(_snapshot.pageCount, M::c_DotWindowLimit);
        int activeDot =
            std::clamp(_snapshot.activePage, 0, dotCount - 1);
        float pitch = M::c_DotPitch * scale;
        float gridCenterY = (listTop + listBottom) / 2.0f;
        float firstCenterY =
            gridCenterY - pitch * static_cast<float>(dotCount - 1) / 2.0f;
        float centerX = columnLeft + layout.columnWidth -
                        M::c_DotCenterFromColumnRight * scale;
        brush->SetColor(theme.textTertiary);
        for (int dot = 0; dot < dotCount; dot++) {
            float radius = (dot == activeDot ? M::c_DotActiveDiameter
                                             : M::c_DotInactiveDiameter) *
                           scale / 2.0f;
            D2D1_ELLIPSE ellipse = {
                D2D1::Point2F(centerX, firstCenterY +
                                           pitch * static_cast<float>(dot)),
                radius, radius};
            _d2dContext->FillEllipse(ellipse, brush.Get());
        }
    }

    // Footer: divider and the three buttons (static rest state).
    float footerTop = originY + layout.panelHeight -
                      (M::c_BorderThickness + M::c_FooterHeight) * scale;
    brush->SetColor(theme.divider);
    _d2dContext->FillRectangle(
        D2D1::RectF(originX + border, footerTop - border,
                    originX + layout.panelWidth - border, footerTop),
        brush.Get());

    bool pagingEnabled = _snapshot.pageCount > 1;
    float footerCenterY = footerTop + M::c_FooterHeight * scale / 2.0f;
    // Buttons flip the subtle order relative to rows: hover is the darker
    // secondary, pressed the lighter tertiary with a dimmed icon.
    auto drawButton = [&](int index, wchar_t glyph,
                          IDWriteTextFormat *format, float centerX,
                          bool enabled) {
        bool buttonPressed = enabled && index == _pressedButton;
        bool buttonHovered = enabled && index == _hoverButton;
        if (buttonPressed || buttonHovered) {
            brush->SetColor(buttonPressed ? theme.subtleTertiary
                                          : theme.subtleSecondary);
            float half = M::c_ButtonSize * scale / 2.0f;
            D2D1_ROUNDED_RECT box = {
                D2D1::RectF(centerX - half, footerCenterY - half,
                            centerX + half, footerCenterY + half),
                M::c_ButtonCornerRadius * scale,
                M::c_ButtonCornerRadius * scale};
            _d2dContext->FillRoundedRectangle(box, brush.Get());
        }
        std::wstring text(1, glyph);
        ComPtr<IDWriteTextLayout> textLayout;
        if (FAILED(_dwriteFactory->CreateTextLayout(
                text.c_str(), 1, format, 100.0f * scale, 100.0f * scale,
                &textLayout))) {
            return;
        }
        DWRITE_TEXT_METRICS metrics = {};
        textLayout->GetMetrics(&metrics);
        brush->SetColor(!enabled ? theme.textDisabled
                        : buttonPressed ? theme.textSecondary
                                        : theme.textPrimary);
        _d2dContext->DrawTextLayout(
            D2D1::Point2F(centerX - metrics.width / 2.0f,
                          footerCenterY - metrics.height / 2.0f),
            textLayout.Get(), brush.Get());
    };
    drawButton(0, M::c_IconPrevious, _iconArrowFormat.Get(),
               originX + M::c_ButtonPrevCenterX * scale, pagingEnabled);
    drawButton(1, M::c_IconNext, _iconArrowFormat.Get(),
               originX + M::c_ButtonNextCenterX * scale, pagingEnabled);
    drawButton(2, M::c_IconExpand, _iconExpandFormat.Get(),
               originX + layout.panelWidth -
                   M::c_ButtonExpandCenterFromRight * scale,
               pagingEnabled);

    // The frame goes last so nothing paints over it. Stroke centered on
    // the half-pixel keeps it exactly one physical pixel per logical unit.
    brush->SetColor(theme.border);
    D2D1_ROUNDED_RECT frame = {
        D2D1::RectF(originX + border / 2.0f, originY + border / 2.0f,
                    originX + layout.panelWidth - border / 2.0f,
                    originY + layout.panelHeight - border / 2.0f),
        M::c_CornerRadius * scale, M::c_CornerRadius * scale};
    _d2dContext->DrawRoundedRectangle(frame, brush.Get(), border);
}

bool WinishPanel::InFooter(float y) const {
    float footerTop =
        _layout.panelHeight -
        (M::c_BorderThickness + M::c_FooterHeight) * _layout.scale;
    return y >= footerTop && y <= _layout.panelHeight;
}

int WinishPanel::FooterButtonAt(float x, float y) const {
    if (!InFooter(y)) {
        return -1;
    }
    float scale = _layout.scale;
    float footerTop = _layout.panelHeight -
                      (M::c_BorderThickness + M::c_FooterHeight) * scale;
    float centerY = footerTop + M::c_FooterHeight * scale / 2.0f;
    float half = M::c_ButtonSize * scale / 2.0f;
    const float centers[] = {
        M::c_ButtonPrevCenterX * scale, M::c_ButtonNextCenterX * scale,
        _layout.panelWidth - M::c_ButtonExpandCenterFromRight * scale};
    for (int i = 0; i < 3; i++) {
        if (x >= centers[i] - half && x <= centers[i] + half &&
            y >= centerY - half && y <= centerY + half) {
            return i;
        }
    }
    return -1;
}

int WinishPanel::RowAt(float x, float y) const {
    if (InFooter(y) || _layout.rowHeight <= 0) {
        return -1;
    }
    float scale = _layout.scale;
    float listTop = (M::c_BorderThickness + M::c_ListPadding) * scale;
    int index = static_cast<int>((y - listTop) / _layout.rowHeight);
    if (y < listTop || index < 0 ||
        index >= static_cast<int>(_snapshot.rows.size())) {
        return -1;
    }
    // The hit region is the highlight box, not the full row: the 2px
    // inset around it is dead space in the original (the cell is a
    // ListViewItem; its bounds are the box).
    float columnLeft = (M::c_BorderThickness + M::c_ListPadding) * scale;
    float inset = M::c_RowInset * scale;
    float rowTop = listTop + static_cast<float>(index) * _layout.rowHeight;
    if (x < columnLeft + inset ||
        x > columnLeft + _layout.columnWidth - inset ||
        y < rowTop + inset || y > rowTop + _layout.rowHeight - inset) {
        return -1;
    }
    return index;
}

void WinishPanel::UpdateHoverState(POINT client) {
    POINT screen = client;
    ClientToScreen(_window, &screen);
    if (_hoverSuppressed) {
        // Only a real cursor move lifts the suppression; window motion
        // and repaints replay WM_MOUSEMOVE at the same screen point.
        if (screen.x == _lastMouseScreen.x &&
            screen.y == _lastMouseScreen.y) {
            return;
        }
        if (_lastMouseScreen.x == LONG_MIN) {
            _lastMouseScreen = screen;
            return;
        }
        _hoverSuppressed = false;
    }
    _lastMouseScreen = screen;

    float x = static_cast<float>(client.x) - _layout.panelOrigin.x;
    float y = static_cast<float>(client.y) - _layout.panelOrigin.y;
    int hoverRow = RowAt(x, y);
    int hoverButton = FooterButtonAt(x, y);
    if (hoverRow != _hoverRow || hoverButton != _hoverButton) {
        _hoverRow = hoverRow;
        _hoverButton = hoverButton;
        RenderFrame();
    }
}

void WinishPanel::ClearMouseState() {
    bool dirty = _hoverRow >= 0 || _hoverButton >= 0 || _pressedRow >= 0 ||
                 _pressedButton >= 0;
    _hoverRow = -1;
    _hoverButton = -1;
    _pressedRow = -1;
    _pressedButton = -1;
    if (dirty) {
        RenderFrame();
    }
}

void WinishPanel::HandleClick(POINT client) {
    if (!_onClick) {
        return;
    }
    float x = static_cast<float>(client.x) - _layout.panelOrigin.x;
    float y = static_cast<float>(client.y) - _layout.panelOrigin.y;
    if (x < 0 || y < 0 || x > _layout.panelWidth ||
        y > _layout.panelHeight) {
        return;
    }

    if (InFooter(y)) {
        bool pagingEnabled = _snapshot.pageCount > 1;
        switch (FooterButtonAt(x, y)) {
        case 0:
            if (pagingEnabled) {
                _onClick(PanelClick::PagePrevious, -1,
                         _snapshot.generation);
            }
            break;
        case 1:
            if (pagingEnabled) {
                _onClick(PanelClick::PageNext, -1, _snapshot.generation);
            }
            break;
        case 2:
            if (pagingEnabled) {
                _onClick(PanelClick::ToggleExpand, -1,
                         _snapshot.generation);
            }
            break;
        default:
            break;
        }
        return;
    }

    int index = RowAt(x, y);
    if (index >= 0) {
        _onClick(PanelClick::Candidate, index, _snapshot.generation);
    }
}

LRESULT CALLBACK WinishPanel::WindowProc(HWND window, UINT message,
                                         WPARAM wparam, LPARAM lparam) {
    auto *self = reinterpret_cast<WinishPanel *>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_PAINT:
        // DirectComposition presents the content; nothing to paint.
        ValidateRect(window, nullptr);
        return 0;
    // Never steal focus from the composition target.
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    // Every non-interactive part of the panel doubles as a drag handle
    // (the macOS panel is draggable too); rows and buttons stay client.
    case WM_NCHITTEST: {
        if (self != nullptr) {
            POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            ScreenToClient(window, &point);
            float x = static_cast<float>(point.x) -
                      self->_layout.panelOrigin.x;
            float y = static_cast<float>(point.y) -
                      self->_layout.panelOrigin.y;
            if (x >= 0 && x <= self->_layout.panelWidth && y >= 0 &&
                y <= self->_layout.panelHeight && self->RowAt(x, y) < 0 &&
                self->FooterButtonAt(x, y) < 0) {
                return HTCAPTION;
            }
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }
    case WM_MOUSEMOVE:
        if (self != nullptr) {
            if (!self->_trackingMouse) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window,
                                         0};
                TrackMouseEvent(&track);
                self->_trackingMouse = true;
            }
            self->UpdateHoverState(
                {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        }
        return 0;
    case WM_MOUSELEAVE:
        if (self != nullptr) {
            self->_trackingMouse = false;
            self->ClearMouseState();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        if (self != nullptr) {
            SetCapture(window);
            float x = static_cast<float>(GET_X_LPARAM(lparam)) -
                      self->_layout.panelOrigin.x;
            float y = static_cast<float>(GET_Y_LPARAM(lparam)) -
                      self->_layout.panelOrigin.y;
            self->_pressedRow = self->RowAt(x, y);
            self->_pressedButton = self->FooterButtonAt(x, y);
            if (self->_pressedRow >= 0 || self->_pressedButton >= 0) {
                self->RenderFrame();
            }
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (self != nullptr) {
            if (GetCapture() == window) {
                ReleaseCapture();
            }
            bool hadPress =
                self->_pressedRow >= 0 || self->_pressedButton >= 0;
            self->_pressedRow = -1;
            self->_pressedButton = -1;
            if (hadPress) {
                self->RenderFrame();
            }
            self->HandleClick(
                {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        }
        return 0;
    // Theme and accent changes broadcast to top-level windows; re-render
    // with freshly resolved colors.
    case WM_SETTINGCHANGE:
        if (self != nullptr && lparam != 0 &&
            wcscmp(reinterpret_cast<const wchar_t *>(lparam),
                   L"ImmersiveColorSet") == 0) {
            self->RenderFrame();
        }
        return 0;
    case WM_DWMCOLORIZATIONCOLORCHANGED:
        if (self != nullptr) {
            self->RenderFrame();
        }
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

} // namespace MacishType::Windows
