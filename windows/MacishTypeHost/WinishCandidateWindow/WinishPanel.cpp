#include "WinishPanel.h"

#include <windowsx.h>

#include <d2d1effects.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "WinishBand.h"
#include "WinishComposition.h"
#include "WinishMetrics.h"
#include "WinishStrings.h"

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

// High custom timer ids: the system reuses low ids on popup windows.
constexpr UINT_PTR c_TimerTooltip = 0xA3;
constexpr UINT_PTR c_TimerDotScroll = 0xA4;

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

DWRITE_LINE_METRICS FirstLineOf(IDWriteTextLayout *layout) {
    DWRITE_LINE_METRICS line = {};
    UINT32 count = 1;
    layout->GetLineMetrics(&line, 1, &count);
    return line;
}

} // namespace

WinishPanel::WinishPanel(EventSink onEvent, HWND ownerWindow)
    : _onEvent(std::move(onEvent)), _ownerWindow(ownerWindow) {}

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
    static ATOM classAtom = 0;
    if (classAtom == 0) {
        WNDCLASSW windowClass = {};
        windowClass.lpfnWndProc = &WinishPanel::WindowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = c_WindowClass;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        classAtom = RegisterClassW(&windowClass);
    }
    // An owner window keeps the panel above it and raises them together;
    // ownerless, the panel floats above everything on its own.
    DWORD exStyle =
        WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP;
    if (_ownerWindow == nullptr) {
        exStyle |= WS_EX_TOPMOST;
    }
    // An owned panel follows its owner's band; only the free-floating one
    // has to climb past the shell.
    DWORD band = _ownerWindow == nullptr ? c_CandidateBand
                                         : WindowBand(_ownerWindow);
    _window = CreateBandedWindow(exStyle, classAtom, WS_POPUP, 0, 0, 10, 10,
                                 _ownerWindow, band);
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

void WinishPanel::ResetTextFormats() {
    _candidateFormat.Reset();
    _indexFormat.Reset();
    _annotationFormat.Reset();
    _iconArrowFormat.Reset();
    _iconExpandFormat.Reset();
    _formatFontSize = 0;
    _formatDpi = 0;
}

void WinishPanel::ReleaseDeviceResources() {
    ResetTextFormats();
    // The tooltips' swap chains hang off the same devices: a half-release
    // would leave dangling references and a stale composition target.
    _selectionTip.flyout.ReleaseDeviceResources();
    _hoverTip.flyout.ReleaseDeviceResources();
    _dcompVisual.Reset();
    _dcompTarget.Reset();
    _dcompDevice.Reset();
    _d2dContext.Reset();
    _d2dDevice.Reset();
    _d2dFactory.Reset();
    _swapChain.Reset();
    _swapChainSize = {};
    _d3dDevice.Reset();
    _dwriteFactory.Reset();
}

bool WinishPanel::EnsureTextFormats(int fontSize, UINT dpi) {
    if (_candidateFormat != nullptr && _formatFontSize == fontSize &&
        _formatDpi == dpi) {
        return true;
    }
    ResetTextFormats();
    float scale = M::ScaleFor(dpi);
    auto make = [&](const wchar_t *family, float size,
                    ComPtr<IDWriteTextFormat> &format) {
        return SUCCEEDED(_dwriteFactory->CreateTextFormat(
            family, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            size * scale, c_Locale, &format));
    };
    M::FontTier tier = M::TierFor(fontSize);
    if (!make(L"Segoe UI", static_cast<float>(fontSize),
              _candidateFormat) ||
        !make(L"Segoe UI", tier.indexFontSize, _indexFormat) ||
        !make(L"Segoe UI", M::c_AnnotationFontSize, _annotationFormat) ||
        !make(L"Segoe Fluent Icons", M::c_IconArrowSize,
              _iconArrowFormat) ||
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
    layout.scale = M::ScaleFor(dpi);
    float scale = layout.scale;

    M::FontTier tier = M::TierFor(_snapshot.fontSize);
    layout.rowHeight = tier.rowHeight * scale;
    float chromeEdge = (M::c_BorderThickness + M::c_ListPadding) * scale;
    float chromeWidth = 2.0f * chromeEdge;
    // Content never pushes the frame past the work area's padding.
    float widthCap = static_cast<float>(workArea.right - workArea.left) -
                     2.0f * M::c_WorkAreaPadding * scale - chromeWidth;
    layout.panelOrigin = {M::c_ShadowMarginLeft * scale,
                          M::c_ShadowMarginTop * scale};
    auto windowSizeFor = [&](float maxPanelHeight) {
        return SIZE{static_cast<LONG>(layout.panelWidth +
                                      (M::c_ShadowMarginLeft +
                                       M::c_ShadowMarginRight) *
                                          scale +
                                      0.5f),
                    static_cast<LONG>(maxPanelHeight +
                                      (M::c_ShadowMarginTop +
                                       M::c_ShadowMarginBottom) *
                                          scale +
                                      0.5f)};
    };

    if (!_snapshot.message.empty()) {
        // One row in one column with neither index slot nor indicator
        // lane, so the tail padding pads both sides; no prompt, dots, or
        // footer. The window reserves nothing beyond the panel: nothing
        // can change its height while a message shows.
        layout.textStartX = M::c_TailPadding * scale;
        float textWidth = MeasureWidth(_dwriteFactory.Get(),
                                       _candidateFormat.Get(),
                                       _snapshot.message);
        float columnWidth =
            std::min(2.0f * layout.textStartX + textWidth, widthCap);
        layout.columnLeft.push_back(chromeEdge);
        layout.columnWidth.push_back(columnWidth);
        layout.rowSlots = 1;
        layout.panelWidth = chromeWidth + columnWidth;
        layout.panelHeight = 2.0f * chromeEdge + layout.rowHeight;
        layout.listTop = chromeEdge;
        layout.listBottom = layout.listTop + layout.rowHeight;
        layout.footerTop = layout.panelHeight;
        layout.footerCenterY = layout.panelHeight;
        layout.windowSize = windowSizeFor(layout.panelHeight);
        return layout;
    }

    int tallestColumn = 0;
    for (const Column &column : _snapshot.columns) {
        tallestColumn = std::max(tallestColumn,
                                 static_cast<int>(column.rows.size()));
    }
    layout.rowSlots = std::max(_snapshot.rowSlots, tallestColumn);
    layout.promptHeight =
        _snapshot.prompt.empty() ? 0.0f : M::c_PromptHeight * scale;

    // Width follows the rows on screen: the original resizes per page and
    // sizes every expanded column by its own content.
    // Dropping the index slot takes its width off the column minimum too,
    // so an unlabeled panel is not padded out to the labeled width.
    float textStartX = _snapshot.indexColumn ? M::c_TextStartX
                                             : M::c_TextStartXUnlabeled;
    layout.textStartX = textStartX * scale;
    layout.columnMinWidth =
        ((_snapshot.expanded ? M::c_ColumnMinWidthExpanded
                             : M::c_ColumnMinWidthCollapsed) -
         (M::c_TextStartX - textStartX)) * scale;
    float columnsWidth = 0.0f;
    for (const Column &column : _snapshot.columns) {
        float textWidth = 0.0f;
        float annotationWidth = 0.0f;
        for (const Row &row : column.rows) {
            textWidth = std::max(
                textWidth, MeasureWidth(_dwriteFactory.Get(),
                                        _candidateFormat.Get(), row.text));
            if (!_snapshot.expanded) {
                annotationWidth = std::max(
                    annotationWidth,
                    MeasureWidth(_dwriteFactory.Get(),
                                 _annotationFormat.Get(), row.annotation));
            }
        }
        float contentWidth = textWidth;
        if (annotationWidth > 0.0f) {
            contentWidth += M::c_AnnotationGap * scale + annotationWidth;
        }
        float columnWidth =
            _snapshot.expanded
                ? std::max(layout.columnMinWidth,
                           layout.textStartX + M::c_TailPadding * scale +
                               contentWidth)
                : std::max(layout.columnMinWidth,
                           layout.textStartX +
                               (M::c_TailPadding + M::c_DotsGutter) * scale +
                               contentWidth);
        layout.columnWidth.push_back(columnWidth);
        columnsWidth += columnWidth;
    }

    // One width decision: the columns' natural width, stretched to fit
    // the prompt, capped at the work area. Overflow comes out of the
    // widest columns and their layouts trim with an ellipsis; surplus
    // spreads across all columns so the list still fills the frame.
    float target = columnsWidth;
    if (layout.promptHeight > 0.0f) {
        target = std::max(target,
                          2.0f * M::c_PromptTextInset * scale +
                              MeasureWidth(_dwriteFactory.Get(),
                                           _annotationFormat.Get(),
                                           _snapshot.prompt) -
                              chromeWidth);
    }
    target = std::min(target, widthCap);
    while (columnsWidth > target) {
        size_t widest = 0;
        for (size_t i = 1; i < layout.columnWidth.size(); i++) {
            if (layout.columnWidth[i] > layout.columnWidth[widest]) {
                widest = i;
            }
        }
        float take = std::min(columnsWidth - target,
                              layout.columnWidth[widest] -
                                  layout.columnMinWidth);
        if (take <= 0.0f) {
            // Every column is at its minimum already; stop shrinking.
            break;
        }
        layout.columnWidth[widest] -= take;
        columnsWidth -= take;
    }
    if (columnsWidth < target) {
        float share = (target - columnsWidth) /
                      static_cast<float>(layout.columnWidth.size());
        for (float &width : layout.columnWidth) {
            width += share;
        }
        columnsWidth = target;
    }
    float columnEdge = chromeEdge;
    for (float width : layout.columnWidth) {
        layout.columnLeft.push_back(columnEdge);
        columnEdge += width;
    }

    layout.panelWidth = chromeWidth + columnsWidth;
    float chromeHeight = 2.0f * (M::c_BorderThickness + M::c_ListPadding) +
                         M::c_BorderThickness + M::c_FooterHeight;
    layout.panelHeight =
        chromeHeight * scale + layout.promptHeight +
        static_cast<float>(layout.rowSlots) * layout.rowHeight;

    layout.listTop = chromeEdge + layout.promptHeight;
    layout.listBottom = layout.listTop +
                        static_cast<float>(layout.rowSlots) *
                            layout.rowHeight;
    layout.footerTop = layout.panelHeight -
                       (M::c_BorderThickness + M::c_FooterHeight) * scale;
    layout.footerCenterY =
        layout.footerTop + M::c_FooterHeight * scale / 2.0f;
    layout.buttonCenterX[0] = M::c_ButtonPrevCenterX * scale;
    layout.buttonCenterX[1] = M::c_ButtonNextCenterX * scale;
    layout.buttonCenterX[2] =
        layout.panelWidth - M::c_ButtonExpandCenterFromRight * scale;

    // The window reserves the full-page height (prompt included) so
    // candidate-count and prompt changes never resize it; RenderAligned
    // places the panel inside and ApplyRegion clips the reserve away.
    float maxPanelHeight =
        (chromeHeight + M::c_PromptHeight) * scale +
        static_cast<float>(std::max(_snapshot.rowSlotsMax,
                                    layout.rowSlots)) *
            layout.rowHeight;
    layout.windowSize = windowSizeFor(maxPanelHeight);
    return layout;
}

// Hug the caret (zero gap), flip above when below does not fit, fall back
// beside the composition when neither fits (left first), and keep the
// visible frame c_WorkAreaPadding from every work-area edge. All physical
// pixels. A pinned bottom edge is computed directly from the anchor or
// work area, never via the panel height, so it cannot drift as
// candidates change.
WinishPanel::Placement
WinishPanel::PositionPanel(const Layout &layout,
                           const RECT &workArea) const {
    float scale = layout.scale;
    float pad = M::c_WorkAreaPadding * scale;
    float width = layout.panelWidth;
    float height = layout.panelHeight;
    const RECT &anchor = _snapshot.anchor;

    Placement placement;
    placement.left = static_cast<float>(anchor.left);
    placement.top =
        static_cast<float>(anchor.bottom) + M::c_CaretGapY * scale;

    if (placement.top + height >
        static_cast<float>(workArea.bottom) - pad) {
        float flippedBottom =
            static_cast<float>(anchor.top) - M::c_CaretGapY * scale;
        if (flippedBottom - height >=
            static_cast<float>(workArea.top) + pad) {
            placement.bottomAnchored = true;
            placement.bottom = flippedBottom;
        } else {
            // Beside the composing text, not beside the anchor: the
            // anchor marks a point inside that text, so its own edges
            // would drop the panel over the rest of it.
            LONG textLeft = _snapshot.composition ? _snapshot.composition->left
                                                  : anchor.left;
            LONG textRight = _snapshot.composition
                                 ? _snapshot.composition->right
                                 : anchor.right;
            float sideLeft = static_cast<float>(textLeft) -
                             M::c_CaretGapX * scale - width;
            if (sideLeft >= static_cast<float>(workArea.left) + pad) {
                placement.left = sideLeft;
            } else {
                placement.left = static_cast<float>(textRight) +
                                 M::c_CaretGapX * scale;
            }
            float topLimit = static_cast<float>(workArea.top) + pad;
            float bottomLimit =
                static_cast<float>(workArea.bottom) - pad - height;
            if (bottomLimit >= topLimit &&
                static_cast<float>(anchor.top) > bottomLimit) {
                placement.bottomAnchored = true;
                placement.bottom =
                    static_cast<float>(workArea.bottom) - pad;
            } else {
                placement.top =
                    std::clamp(static_cast<float>(anchor.top), topLimit,
                               std::max(topLimit, bottomLimit));
            }
        }
    }

    placement.left =
        std::clamp(placement.left, static_cast<float>(workArea.left) + pad,
                   std::max(static_cast<float>(workArea.left) + pad,
                            static_cast<float>(workArea.right) - pad -
                                width));
    return placement;
}

bool WinishPanel::EnsureSwapChain(SIZE size) {
    if (_swapChain != nullptr && size.cx == _swapChainSize.cx &&
        size.cy == _swapChainSize.cy) {
        return true;
    }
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
        return false;
    }
    _swapChainSize = size;
    return true;
}

bool WinishPanel::Relayout(UINT dpi, const RECT &workArea) {
    if (!EnsureDeviceResources() ||
        !EnsureTextFormats(_snapshot.fontSize, dpi)) {
        return false;
    }
    _layout = ComputeLayout(dpi, workArea);
    _layoutWorkArea = workArea;
    return true;
}

bool WinishPanel::RenderAligned() {
    _layout.panelOrigin.y =
        _bottomAnchored
            ? static_cast<float>(_layout.windowSize.cy) -
                  M::c_ShadowMarginBottom * _layout.scale -
                  _layout.panelHeight
            : M::c_ShadowMarginTop * _layout.scale;
    if (!EnsureSwapChain(_layout.windowSize) || !RenderFrame()) {
        return false;
    }
    ApplyRegion();
    return true;
}

POINT WinishPanel::WindowOriginFor(const Placement &placement) const {
    float scale = _layout.scale;
    LONG left = static_cast<LONG>(placement.left -
                                  M::c_ShadowMarginLeft * scale + 0.5f);
    LONG top =
        placement.bottomAnchored
            ? static_cast<LONG>(placement.bottom +
                                M::c_ShadowMarginBottom * scale + 0.5f) -
                  _layout.windowSize.cy
            : static_cast<LONG>(placement.top -
                                M::c_ShadowMarginTop * scale + 0.5f);
    return {left, top};
}

void WinishPanel::ApplyRegion() {
    float scale = _layout.scale;
    RECT region = {0,
                   static_cast<LONG>(_layout.panelOrigin.y -
                                     M::c_ShadowMarginTop * scale + 0.5f),
                   _layout.windowSize.cx,
                   static_cast<LONG>(_layout.panelOrigin.y +
                                     _layout.panelHeight +
                                     M::c_ShadowMarginBottom * scale +
                                     0.5f)};
    if (EqualRect(&region, &_lastRegion)) {
        return;
    }
    HRGN handle =
        CreateRectRgn(region.left, region.top, region.right, region.bottom);
    if (handle == nullptr) {
        return;
    }
    // Ownership passes to the window only on success.
    if (SetWindowRgn(_window, handle, TRUE) == 0) {
        DeleteObject(handle);
        return;
    }
    _lastRegion = region;
}

void WinishPanel::Show(Snapshot snapshot) {
    EnsureWindow();
    if (_window == nullptr) {
        return;
    }
    uint64_t previousGeneration = _snapshot.generation;
    bool previousExpanded = _snapshot.expanded;
    int previousSelection = _snapshot.selectedAbsolute;
    _snapshot = std::move(snapshot);
    bool anyRows = false;
    for (const Column &column : _snapshot.columns) {
        if (!column.rows.empty()) {
            anyRows = true;
            break;
        }
    }
    if (!anyRows && _snapshot.message.empty()) {
        Hide();
        return;
    }
    // The dot window scrolls only between adjacent targets within one
    // candidate set and layout mode; everything else snaps in place.
    int visibleDots = std::min(_snapshot.dotCount, M::c_DotWindowLimit);
    int windowTarget = std::clamp(_snapshot.activeDot - 2, 0,
                                  std::max(_snapshot.dotCount - visibleDots,
                                           0));
    bool scroll = previousGeneration == _snapshot.generation &&
                  previousExpanded == _snapshot.expanded &&
                  std::abs(windowTarget - _dotWindowTarget) == 1;
    if (scroll) {
        _dotScrollFrom = _dotScrolling
                             ? _dotWindowCurrent
                             : static_cast<float>(_dotWindowTarget);
        _dotWindowTarget = windowTarget;
        _dotScrollStartTick = GetTickCount64();
        _dotScrolling = true;
        SetTimer(_window, c_TimerDotScroll, 16, nullptr);
    } else if (windowTarget != _dotWindowTarget || _dotScrolling) {
        _dotWindowTarget = windowTarget;
        _dotWindowCurrent = static_cast<float>(windowTarget);
        if (_dotScrolling) {
            KillTimer(_window, c_TimerDotScroll);
            _dotScrolling = false;
        }
    }

    // A fresh snapshot resets the mouse visuals; hover stays suppressed
    // until the mouse truly moves.
    _hoverCell = {};
    _pressedCell = {};
    _hoverButton = -1;
    _pressedButton = -1;
    _hoverSuppressed = true;

    HMONITOR monitor =
        MonitorFromRect(&_snapshot.anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    if (!Relayout(DpiForMonitor(monitor), info.rcWork)) {
        // The failure released every swap chain: a tooltip left visible
        // would sit frozen over a blank panel.
        DropTooltips();
        return;
    }
    Placement placement = PositionPanel(_layout, info.rcWork);
    _bottomAnchored = placement.bottomAnchored;
    if (!RenderAligned()) {
        DropTooltips();
        return;
    }

    // The present lands before any window motion, and the window moves
    // only when its rect truly changed (an unchanged rect still
    // reasserts the z-order).
    POINT windowOrigin = WindowOriginFor(placement);
    RECT current = {};
    GetWindowRect(_window, &current);
    bool unchanged = current.left == windowOrigin.x &&
                     current.top == windowOrigin.y &&
                     current.right - current.left == _layout.windowSize.cx &&
                     current.bottom - current.top == _layout.windowSize.cy;
    SetWindowPos(_window, _ownerWindow != nullptr ? HWND_TOP : HWND_TOPMOST,
                 windowOrigin.x, windowOrigin.y, _layout.windowSize.cx,
                 _layout.windowSize.cy,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW |
                     (unchanged ? SWP_NOMOVE | SWP_NOSIZE : 0));

    // Tooltips: a new candidate set (or a layout toggle) drops both
    // instantly; within one set a fresh snapshot cancels the pending
    // hover. The radical tooltip pops at once when the selection changes
    // and when the expanded view opens over an annotated selection
    // (expanded mode only — the collapsed list already shows radicals in
    // its annotation column).
    bool generationChanged = _snapshot.generation != previousGeneration;
    if (generationChanged) {
        HideTooltipNow(_selectionTip);
        HideTooltipNow(_hoverTip);
        _hoverArmed = false;
        _poppedCell = {};
        _poppedButton = -1;
    } else {
        _hoverArmed = false;
        FadeOutTooltip(_hoverTip);
    }
    bool popSelection =
        _snapshot.expanded && _snapshot.selectedAbsolute >= 0 &&
        _snapshot.highlight >= 0 &&
        (generationChanged
             ? !previousExpanded
             : _snapshot.selectedAbsolute != previousSelection);
    bool selectionPopped = false;
    if (popSelection) {
        const Row &selected =
            _snapshot.columns[_snapshot.activeColumn].rows[_snapshot.highlight];
        if (!selected.annotation.empty()) {
            float width = WinishTooltip::VisibleWidth(
                TooltipDevices(), selected.annotation, _layout.scale);
            ShowTooltip(_selectionTip, selected.annotation,
                        SelectionTooltipTopLeft(_snapshot.activeColumn,
                                                _snapshot.highlight, width),
                        true);
            _selectionTipCell = {_snapshot.activeColumn, _snapshot.highlight};
            selectionPopped = true;
        }
    }
    if (!generationChanged && !selectionPopped) {
        if (_snapshot.selectedAbsolute != previousSelection) {
            FadeOutTooltip(_selectionTip);
        } else {
            // Unchanged selection means a pure re-anchor: the panel may
            // have moved under a tooltip that should stay.
            RepositionSelectionTooltip();
        }
    }
    ReviewTooltipTimer();
}

void WinishPanel::Reposition(RECT anchor,
                             std::optional<CompositionExtent> composition) {
    _snapshot.anchor = anchor;
    _snapshot.composition = composition;
    // Mouse visuals are painted into the frame against cell positions the
    // move invalidates, so a live one has to be redrawn.
    if (_window == nullptr || _swapChain == nullptr ||
        _hoverCell.IsValid() || _pressedCell.IsValid() || _hoverButton >= 0 ||
        _pressedButton >= 0) {
        Show(_snapshot);
        return;
    }
    HMONITOR monitor = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    if (DpiForMonitor(monitor) != _formatDpi ||
        !EqualRect(&info.rcWork, &_layoutWorkArea)) {
        Show(_snapshot);
        return;
    }
    Placement placement = PositionPanel(_layout, info.rcWork);
    if (placement.bottomAnchored != _bottomAnchored) {
        // Flipping across the caret shifts the reserve the panel is drawn
        // inside, so the frame no longer aligns.
        Show(_snapshot);
        return;
    }
    // Same flags as Show, including the reassert on an unchanged rect.
    POINT origin = WindowOriginFor(placement);
    RECT current = {};
    GetWindowRect(_window, &current);
    bool moved = current.left != origin.x || current.top != origin.y;
    SetWindowPos(_window, _ownerWindow != nullptr ? HWND_TOP : HWND_TOPMOST,
                 origin.x, origin.y, 0, 0,
                 SWP_NOACTIVATE | SWP_NOSIZE | SWP_SHOWWINDOW |
                     (moved ? 0 : SWP_NOMOVE));
    RepositionSelectionTooltip();
}

void WinishPanel::Hide() {
    if (_window != nullptr) {
        // SW_HIDE does not stop timers.
        if (_dotScrolling) {
            KillTimer(_window, c_TimerDotScroll);
            _dotScrolling = false;
            _dotWindowCurrent = static_cast<float>(_dotWindowTarget);
        }
        DropTooltips();
        ShowWindow(_window, SW_HIDE);
        // A window carries the last frame presented into its swap chain
        // across a hide, so the next reveal would show the previous
        // session's panel until the new frame arrives. With no swap chain
        // there is nothing to composite: the panel appears with its own
        // frame or not at all.
        DropSwapChain(_dcompDevice.Get(), _dcompVisual.Get(), _swapChain,
                      _swapChainSize);
    }
}

bool WinishPanel::RenderFrame() {
    if (_swapChain == nullptr || _d2dContext == nullptr ||
        (_snapshot.columns.empty() && _snapshot.message.empty())) {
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

void WinishPanel::DrawShadow(const Layout &layout,
                             const ThemeColors &theme) {
    float scale = layout.scale;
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

bool WinishPanel::MakeTrimmedLayout(
    const std::wstring &text, IDWriteTextFormat *format, float maxWidth,
    float height, ComPtr<IDWriteTextLayout> &out) {
    if (text.empty() ||
        FAILED(_dwriteFactory->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), format,
            maxWidth, height, &out))) {
        return false;
    }
    DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0,
                                0};
    ComPtr<IDWriteInlineObject> ellipsis;
    _dwriteFactory->CreateEllipsisTrimmingSign(out.Get(), &ellipsis);
    out->SetTrimming(&trimming, ellipsis.Get());
    out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    return true;
}

// A candidate row's text style and vertical centering, in the single
// column the layout gave the message.
void WinishPanel::DrawMessage(const Layout &layout, const ThemeColors &theme,
                              ID2D1SolidColorBrush *brush) {
    float maxWidth = layout.columnWidth[0] - 2.0f * layout.textStartX;
    ComPtr<IDWriteTextLayout> textLayout;
    if (!MakeTrimmedLayout(_snapshot.message, _candidateFormat.Get(),
                           maxWidth, layout.rowHeight, textLayout)) {
        return;
    }
    DWRITE_LINE_METRICS line = FirstLineOf(textLayout.Get());
    brush->SetColor(theme.textPrimary);
    _d2dContext->DrawTextLayout(
        D2D1::Point2F(layout.panelOrigin.x + layout.columnLeft[0] +
                          layout.textStartX,
                      layout.panelOrigin.y + layout.listTop +
                          (layout.rowHeight - line.height) / 2.0f),
        textLayout.Get(), brush);
}

void WinishPanel::DrawPrompt(const Layout &layout, const ThemeColors &theme,
                             ID2D1SolidColorBrush *brush) {
    float inset = M::c_PromptTextInset * layout.scale;
    ComPtr<IDWriteTextLayout> promptLayout;
    if (!MakeTrimmedLayout(_snapshot.prompt, _annotationFormat.Get(),
                           layout.panelWidth - 2.0f * inset,
                           layout.promptHeight, promptLayout)) {
        return;
    }
    float border = M::c_BorderThickness * layout.scale;
    DWRITE_LINE_METRICS line = FirstLineOf(promptLayout.Get());
    brush->SetColor(theme.textSecondary);
    _d2dContext->DrawTextLayout(
        D2D1::Point2F(layout.panelOrigin.x + inset,
                      layout.panelOrigin.y + border +
                          (layout.promptHeight - line.height) / 2.0f),
        promptLayout.Get(), brush);
}

void WinishPanel::DrawCell(const Layout &layout, const ThemeColors &theme,
                           ID2D1SolidColorBrush *brush, int column,
                           int row) {
    const Row &cell = _snapshot.columns[column].rows[row];
    float scale = layout.scale;
    float originX = layout.panelOrigin.x;
    float originY = layout.panelOrigin.y;
    float columnLeft = layout.columnLeft[column];
    float columnWidth = layout.columnWidth[column];
    float rowTop = layout.listTop +
                   static_cast<float>(row) * layout.rowHeight;
    bool selected = column == _snapshot.activeColumn &&
                    row == _snapshot.highlight;
    bool hovered = _hoverCell == PanelCell{column, row};
    bool pressed = _pressedCell == PanelCell{column, row};

    // Hover and selected share a fill; both at once goes lighter, and
    // pressing a selected cell falls back to secondary.
    const D2D1_COLOR_F *cellFill = nullptr;
    if (selected) {
        cellFill = (hovered && !pressed) ? &theme.subtleTertiary
                                         : &theme.subtleSecondary;
    } else if (pressed) {
        cellFill = &theme.subtleTertiary;
    } else if (hovered) {
        cellFill = &theme.subtleSecondary;
    }
    if (cellFill != nullptr) {
        D2D1_RECT_F box = CellBox(column, row);
        brush->SetColor(*cellFill);
        D2D1_ROUNDED_RECT highlight = {
            D2D1::RectF(originX + box.left, originY + box.top,
                        originX + box.right, originY + box.bottom),
            M::c_HighlightCornerRadius * scale,
            M::c_HighlightCornerRadius * scale};
        _d2dContext->FillRoundedRectangle(highlight, brush);
    }
    if (selected) {
        float indicatorHeight =
            (pressed ? M::c_IndicatorPressedHeight : M::c_IndicatorHeight) *
            scale;
        float indicatorTop =
            originY + rowTop + (layout.rowHeight - indicatorHeight) / 2.0f;
        float indicatorLeft =
            originX + columnLeft + M::c_IndicatorX * scale;
        brush->SetColor(theme.accent);
        D2D1_ROUNDED_RECT indicator = {
            D2D1::RectF(indicatorLeft, indicatorTop,
                        indicatorLeft + M::c_IndicatorWidth * scale,
                        indicatorTop + indicatorHeight),
            M::c_IndicatorWidth * scale / 2.0f,
            M::c_IndicatorWidth * scale / 2.0f};
        _d2dContext->FillRoundedRectangle(indicator, brush);
    }

    // The expanded grid drops the radical column; the radical rides the
    // tooltip instead.
    float tailReserve = _snapshot.expanded
                            ? M::c_TailPadding * scale
                            : (M::c_TailPadding + M::c_DotsGutter) * scale;
    ComPtr<IDWriteTextLayout> annotationLayout;
    float annotationLeft = 0.0f; // column-local
    float textMaxWidth = columnWidth - layout.textStartX - tailReserve;
    if (!_snapshot.expanded && !cell.annotation.empty() &&
        MakeTrimmedLayout(cell.annotation, _annotationFormat.Get(), 1e6f,
                          layout.rowHeight, annotationLayout)) {
        DWRITE_TEXT_METRICS metrics = {};
        annotationLayout->GetMetrics(&metrics);
        // The radical hugs the page-dot lane, so the tail padding falls
        // between candidate and radical instead of after the radical.
        annotationLeft =
            columnWidth - M::c_DotsGutter * scale - metrics.width;
        textMaxWidth =
            annotationLeft - M::c_AnnotationGap * scale - layout.textStartX;
    }
    ComPtr<IDWriteTextLayout> textLayout;
    if (!MakeTrimmedLayout(cell.text, _candidateFormat.Get(), textMaxWidth,
                           layout.rowHeight, textLayout)) {
        return;
    }

    // One shared text baseline per row: per-part vertical centering would
    // drift the digits.
    DWRITE_LINE_METRICS textLine = FirstLineOf(textLayout.Get());
    float rowBaseline = originY + rowTop +
                        (layout.rowHeight - textLine.height) / 2.0f +
                        textLine.baseline;
    auto drawAtBaseline = [&](IDWriteTextLayout *part, float left,
                              const D2D1_COLOR_F &color) {
        brush->SetColor(color);
        _d2dContext->DrawTextLayout(
            D2D1::Point2F(left,
                          rowBaseline - FirstLineOf(part).baseline),
            part, brush);
    };

    ComPtr<IDWriteTextLayout> labelLayout;
    if (_snapshot.indexColumn &&
        MakeTrimmedLayout(cell.label, _indexFormat.Get(),
                          M::c_TextStartX * scale, layout.rowHeight,
                          labelLayout)) {
        DWRITE_TEXT_METRICS metrics = {};
        labelLayout->GetMetrics(&metrics);
        drawAtBaseline(labelLayout.Get(),
                       originX + columnLeft +
                           M::c_IndexCenterX * scale -
                           metrics.width / 2.0f,
                       theme.textSecondary);
    }

    // A pressed unselected cell dims its text.
    drawAtBaseline(textLayout.Get(),
                   originX + columnLeft + layout.textStartX,
                   (!selected && pressed) ? theme.textSecondary
                                          : theme.textPrimary);

    if (annotationLayout != nullptr) {
        drawAtBaseline(annotationLayout.Get(),
                       originX + columnLeft + annotationLeft,
                       theme.textSecondary);
    }
}

void WinishPanel::DrawPageDots(const Layout &layout,
                               const ThemeColors &theme,
                               ID2D1SolidColorBrush *brush) {
    if (_snapshot.dotCount <= 1) {
        return;
    }
    float scale = layout.scale;
    int visible = std::min(_snapshot.dotCount, M::c_DotWindowLimit);
    float pitch = M::c_DotPitch * scale;
    // The grid stays put while the highlight moves; mid-scroll the whole
    // run shifts by the fractional window position, the leaving dot
    // shrinks to zero, and the entering dot grows from zero — so one
    // frame shows six dots and the run re-centers on the way.
    float window = _dotScrolling ? _dotWindowCurrent
                                 : static_cast<float>(_dotWindowTarget);
    int first = static_cast<int>(std::floor(window));
    float axisCenter;
    float crossCenter;
    if (_snapshot.expanded) {
        axisCenter = layout.panelOrigin.x + layout.panelWidth / 2.0f;
        crossCenter = layout.panelOrigin.y + layout.footerCenterY;
    } else {
        axisCenter = layout.panelOrigin.y +
                     (layout.listTop + layout.listBottom) / 2.0f;
        crossCenter = layout.panelOrigin.x + layout.columnLeft[0] +
                      layout.columnWidth[0] -
                      M::c_DotCenterFromColumnRight * scale;
    }
    float firstCenter =
        axisCenter - pitch * static_cast<float>(visible - 1) / 2.0f;
    brush->SetColor(theme.textTertiary);
    for (int dot = first; dot <= first + visible; dot++) {
        if (dot < 0 || dot >= _snapshot.dotCount) {
            continue;
        }
        float slot = static_cast<float>(dot) - window;
        // 1 inside the window; fades linearly over the leading and
        // trailing edges (0 at fully outside).
        float edge = std::min(
            {1.0f, slot + 1.0f, static_cast<float>(visible) - slot});
        if (edge <= 0.0f) {
            continue;
        }
        float diameter = (dot == _snapshot.activeDot
                              ? M::c_DotActiveDiameter
                              : M::c_DotInactiveDiameter) *
                         scale * edge;
        float along = firstCenter + slot * pitch;
        D2D1_POINT_2F center = _snapshot.expanded
                                   ? D2D1_POINT_2F{along, crossCenter}
                                   : D2D1_POINT_2F{crossCenter, along};
        _d2dContext->FillEllipse({center, diameter / 2.0f, diameter / 2.0f},
                                 brush);
    }
}

bool WinishPanel::ButtonEnabled(int button) const {
    if (button == 2) {
        return _snapshot.expandShown && _snapshot.expandEnabled;
    }
    return _snapshot.pagingEnabled;
}

void WinishPanel::DrawFooter(const Layout &layout, const ThemeColors &theme,
                             ID2D1SolidColorBrush *brush) {
    float scale = layout.scale;
    float originX = layout.panelOrigin.x;
    float originY = layout.panelOrigin.y;
    float border = M::c_BorderThickness * scale;

    brush->SetColor(theme.divider);
    _d2dContext->FillRectangle(
        D2D1::RectF(originX + border, originY + layout.footerTop - border,
                    originX + layout.panelWidth - border,
                    originY + layout.footerTop),
        brush);

    // Buttons flip the subtle order relative to rows: hover is the darker
    // secondary, pressed the lighter tertiary with a dimmed icon.
    float centerY = originY + layout.footerCenterY;
    const wchar_t glyphs[] = {
        _snapshot.expanded ? M::c_IconColumnPrevious : M::c_IconPrevious,
        _snapshot.expanded ? M::c_IconColumnNext : M::c_IconNext,
        _snapshot.expanded ? M::c_IconCollapse : M::c_IconExpand};
    IDWriteTextFormat *const formats[] = {_iconArrowFormat.Get(),
                                          _iconArrowFormat.Get(),
                                          _iconExpandFormat.Get()};
    for (int button = 0; button < 3; button++) {
        if (button == 2 && !_snapshot.expandShown) {
            continue;
        }
        float centerX = originX + layout.buttonCenterX[button];
        bool enabled = ButtonEnabled(button);
        bool buttonPressed = enabled && button == _pressedButton;
        bool buttonHovered = enabled && button == _hoverButton;
        if (buttonPressed || buttonHovered) {
            brush->SetColor(buttonPressed ? theme.subtleTertiary
                                          : theme.subtleSecondary);
            float half = M::c_ButtonSize * scale / 2.0f;
            D2D1_ROUNDED_RECT box = {
                D2D1::RectF(centerX - half, centerY - half, centerX + half,
                            centerY + half),
                M::c_ButtonCornerRadius * scale,
                M::c_ButtonCornerRadius * scale};
            _d2dContext->FillRoundedRectangle(box, brush);
        }
        std::wstring glyph(1, glyphs[button]);
        ComPtr<IDWriteTextLayout> glyphLayout;
        if (!MakeTrimmedLayout(glyph, formats[button], 100.0f * scale,
                               100.0f * scale, glyphLayout)) {
            continue;
        }
        DWRITE_TEXT_METRICS metrics = {};
        glyphLayout->GetMetrics(&metrics);
        brush->SetColor(!enabled ? theme.textDisabled
                        : buttonPressed ? theme.textSecondary
                                        : theme.textPrimary);
        _d2dContext->DrawTextLayout(
            D2D1::Point2F(centerX - metrics.width / 2.0f,
                          centerY - metrics.height / 2.0f),
            glyphLayout.Get(), brush);
    }
}

void WinishPanel::Draw(const Layout &layout, const ThemeColors &theme) {
    float scale = layout.scale;
    _d2dContext->Clear(D2D1::ColorF(0, 0.0f));

    DrawShadow(layout, theme);

    ComPtr<ID2D1SolidColorBrush> brush;
    _d2dContext->CreateSolidColorBrush(theme.panelFill, &brush);

    // Panel base: the fill sits inside the 1px frame (radius 7 + 1px
    // frame = outer radius 8), so the semi-transparent frame composites
    // over whatever is behind the window.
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

    if (!_snapshot.message.empty()) {
        DrawMessage(layout, theme, brush.Get());
    } else {
        DrawPrompt(layout, theme, brush.Get());
        for (int column = 0;
             column < static_cast<int>(_snapshot.columns.size());
             column++) {
            const Column &cells = _snapshot.columns[column];
            for (int row = 0; row < static_cast<int>(cells.rows.size());
                 row++) {
                DrawCell(layout, theme, brush.Get(), column, row);
            }
        }
        DrawPageDots(layout, theme, brush.Get());
        DrawFooter(layout, theme, brush.Get());
    }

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

D2D1_POINT_2F WinishPanel::PanelLocal(POINT client) const {
    return {static_cast<float>(client.x) - _layout.panelOrigin.x,
            static_cast<float>(client.y) - _layout.panelOrigin.y};
}

RECT WinishPanel::VisiblePanelRect() const {
    RECT windowRect = {};
    GetWindowRect(_window, &windowRect);
    RECT panel;
    panel.left = windowRect.left +
                 static_cast<LONG>(_layout.panelOrigin.x + 0.5f);
    panel.top = windowRect.top +
                static_cast<LONG>(_layout.panelOrigin.y + 0.5f);
    panel.right = panel.left + static_cast<LONG>(_layout.panelWidth + 0.5f);
    panel.bottom =
        panel.top + static_cast<LONG>(_layout.panelHeight + 0.5f);
    return panel;
}

D2D1_RECT_F WinishPanel::CellBox(int column, int row) const {
    float inset = M::c_RowInset * _layout.scale;
    float columnLeft = _layout.columnLeft[column];
    float rowTop = _layout.listTop +
                   static_cast<float>(row) * _layout.rowHeight;
    return {columnLeft + inset, rowTop + inset,
            columnLeft + _layout.columnWidth[column] - inset,
            rowTop + _layout.rowHeight - inset};
}

// A message panel has no footer: its footerTop sits on the bottom edge.
bool WinishPanel::InFooter(float y) const {
    return _layout.footerTop < _layout.panelHeight &&
           y >= _layout.footerTop && y <= _layout.panelHeight;
}

int WinishPanel::FooterButtonAt(D2D1_POINT_2F point) const {
    if (!InFooter(point.y)) {
        return -1;
    }
    float half = M::c_ButtonSize * _layout.scale / 2.0f;
    for (int button = 0; button < 3; button++) {
        if (button == 2 && !_snapshot.expandShown) {
            continue;
        }
        if (std::abs(point.x - _layout.buttonCenterX[button]) <= half &&
            std::abs(point.y - _layout.footerCenterY) <= half) {
            return button;
        }
    }
    return -1;
}

// The hit region is the highlight box, not the full cell: the inset
// around it is dead space, and a short column's empty slots have none.
PanelCell WinishPanel::CellAt(D2D1_POINT_2F point) const {
    if (InFooter(point.y) || _layout.rowHeight <= 0 ||
        point.y < _layout.listTop) {
        return {};
    }
    int row = static_cast<int>((point.y - _layout.listTop) /
                               _layout.rowHeight);
    if (row < 0 || row >= _layout.rowSlots) {
        return {};
    }
    for (int column = 0;
         column < static_cast<int>(_snapshot.columns.size()); column++) {
        if (row >= static_cast<int>(_snapshot.columns[column].rows.size())) {
            continue;
        }
        D2D1_RECT_F box = CellBox(column, row);
        if (point.x >= box.left && point.x <= box.right &&
            point.y >= box.top && point.y <= box.bottom) {
            return {column, row};
        }
    }
    return {};
}

void WinishPanel::SetMouseVisuals(PanelCell hover, int hoverButton,
                                  PanelCell pressed, int pressedButton) {
    if (hover == _hoverCell && hoverButton == _hoverButton &&
        pressed == _pressedCell && pressedButton == _pressedButton) {
        return;
    }
    _hoverCell = hover;
    _hoverButton = hoverButton;
    _pressedCell = pressed;
    _pressedButton = pressedButton;
    RenderFrame();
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

    D2D1_POINT_2F point = PanelLocal(client);
    PanelCell cell = CellAt(point);
    int button = FooterButtonAt(point);
    SetMouseVisuals(cell, button, _pressedCell, _pressedButton);
    RetargetHoverTooltip(cell, button);
}

WinishTooltip::Devices WinishPanel::TooltipDevices() {
    return {_d3dDevice.Get(), _d2dContext.Get(), _dcompDevice.Get(),
            _dwriteFactory.Get(), _annotationFormat.Get()};
}

void WinishPanel::ShowTooltip(TooltipState &tip, std::wstring text,
                              POINT topLeft, bool autoPop) {
    if (text.empty() || _d2dContext == nullptr) {
        return;
    }
    ThemeColors theme = ResolveTheme(_snapshot.themeMode);
    if (!tip.flyout.Show(TooltipDevices(), _window, std::move(text),
                         _layout.scale, theme, topLeft, tip.opacity)) {
        return;
    }
    tip.autoPop = autoPop;
    tip.shownAt = GetTickCount64();
    tip.phase = TooltipPhase::FadeIn;
    // Resume from the current opacity: a retarget mid-fade continues the
    // curve instead of restarting it.
    tip.phaseStart = GetTickCount64() -
                     static_cast<ULONGLONG>(tip.opacity *
                                            M::c_TooltipFadeMs);
    if (!_tooltipTimer && _window != nullptr) {
        SetTimer(_window, c_TimerTooltip, 16, nullptr);
        _tooltipTimer = true;
    }
}

void WinishPanel::RepositionSelectionTooltip() {
    // A fading tooltip still shows the old cell's text, so re-aiming it
    // at the current highlight would misplace it.
    if (_selectionTip.phase != TooltipPhase::FadeIn &&
        _selectionTip.phase != TooltipPhase::Shown) {
        return;
    }
    if (_selectionTipCell !=
        PanelCell{_snapshot.activeColumn, _snapshot.highlight}) {
        return;
    }
    _selectionTip.flyout.MoveTo(
        SelectionTooltipTopLeft(_snapshot.activeColumn, _snapshot.highlight,
                                _selectionTip.flyout.ShownWidth()));
}

void WinishPanel::FadeOutTooltip(TooltipState &tip) {
    if (tip.phase == TooltipPhase::Idle ||
        tip.phase == TooltipPhase::FadeOut) {
        return;
    }
    tip.phase = TooltipPhase::FadeOut;
    tip.phaseStart = GetTickCount64() -
                     static_cast<ULONGLONG>((1.0f - tip.opacity) *
                                            M::c_TooltipFadeMs);
    if (!_tooltipTimer && _window != nullptr) {
        SetTimer(_window, c_TimerTooltip, 16, nullptr);
        _tooltipTimer = true;
    }
}

void WinishPanel::HideTooltipNow(TooltipState &tip) {
    tip.phase = TooltipPhase::Idle;
    tip.opacity = 0.0f;
    tip.flyout.Hide(TooltipDevices());
    if (&tip == &_hoverTip) {
        _hoverTipCell = {};
        _hoverTipButton = -1;
    }
}

bool WinishPanel::RenderTooltip(TooltipState &tip) {
    if (tip.flyout.Render(TooltipDevices(), ResolveTheme(_snapshot.themeMode),
                          tip.opacity)) {
        return true;
    }
    HideTooltipNow(tip);
    return false;
}

void WinishPanel::DropTooltips() {
    HideTooltipNow(_selectionTip);
    HideTooltipNow(_hoverTip);
    _hoverArmed = false;
    ReviewTooltipTimer();
}

void WinishPanel::RepaintTooltips() {
    if (_d2dContext == nullptr) {
        return;
    }
    if (_selectionTip.phase == TooltipPhase::Shown) {
        RenderTooltip(_selectionTip);
    }
    if (_hoverTip.phase == TooltipPhase::Shown) {
        RenderTooltip(_hoverTip);
    }
}

void WinishPanel::AdvanceTooltip(TooltipState &tip, ULONGLONG now) {
    if (tip.phase == TooltipPhase::FadeIn) {
        float t = static_cast<float>(now - tip.phaseStart) /
                  M::c_TooltipFadeMs;
        tip.opacity = std::min(1.0f, t);
        if (!RenderTooltip(tip)) {
            return;
        }
        if (t >= 1.0f) {
            tip.phase = TooltipPhase::Shown;
            tip.phaseStart = now;
        }
    } else if (tip.phase == TooltipPhase::Shown) {
        if (tip.autoPop &&
            now - tip.shownAt >=
                static_cast<ULONGLONG>(M::c_TooltipAutoPopMs)) {
            if (&tip == &_hoverTip) {
                // The popped target stays quiet until the pointer leaves.
                _poppedCell = _hoverTipCell;
                _poppedButton = _hoverTipButton;
            }
            FadeOutTooltip(tip);
        }
    } else if (tip.phase == TooltipPhase::FadeOut) {
        float t = static_cast<float>(now - tip.phaseStart) /
                  M::c_TooltipFadeMs;
        tip.opacity = std::max(0.0f, 1.0f - t);
        if (RenderTooltip(tip) && t >= 1.0f) {
            HideTooltipNow(tip);
        }
    }
}

void WinishPanel::TooltipTick(ULONGLONG now) {
    if (_hoverArmed &&
        now - _armedAt >=
            static_cast<ULONGLONG>(M::c_TooltipHoverDelayMs)) {
        _hoverArmed = false;
        bool popped = (_armedCell.IsValid() && _armedCell == _poppedCell) ||
                      (_armedButton >= 0 && _armedButton == _poppedButton);
        if (!popped) {
            std::wstring text = HoverTooltipText(_armedCell, _armedButton);
            float width = WinishTooltip::VisibleWidth(TooltipDevices(),
                                                      text, _layout.scale);
            POINT topLeft = _armedCell.IsValid()
                                ? HoverCellTooltipTopLeft(width)
                                : ButtonTooltipTopLeft(_armedButton, width);
            _hoverTipCell = _armedCell;
            _hoverTipButton = _armedButton;
            ShowTooltip(_hoverTip, std::move(text), topLeft,
                        _armedCell.IsValid());
        }
    }
    AdvanceTooltip(_selectionTip, now);
    AdvanceTooltip(_hoverTip, now);
    ReviewTooltipTimer();
}

void WinishPanel::ReviewTooltipTimer() {
    auto busy = [](const TooltipState &tip) {
        return tip.phase == TooltipPhase::FadeIn ||
               tip.phase == TooltipPhase::FadeOut ||
               (tip.phase == TooltipPhase::Shown && tip.autoPop);
    };
    if (_tooltipTimer && !_hoverArmed && !busy(_selectionTip) &&
        !busy(_hoverTip) && _window != nullptr) {
        KillTimer(_window, c_TimerTooltip);
        _tooltipTimer = false;
    }
}

void WinishPanel::RetargetHoverTooltip(PanelCell cell, int button) {
    PanelCell tipCell = {};
    int tipButton = -1;
    if (cell.IsValid() && _snapshot.expanded &&
        !_snapshot.columns[cell.column].rows[cell.row].annotation.empty()) {
        tipCell = cell;
    } else if (button >= 0 && ButtonEnabled(button)) {
        tipButton = button;
    }
    bool haveTarget = tipCell.IsValid() || tipButton >= 0;
    // The auto-pop memory clears once the pointer leaves the target.
    if (!(tipCell == _poppedCell && tipButton == _poppedButton)) {
        _poppedCell = {};
        _poppedButton = -1;
    }
    bool shown = _hoverTip.phase == TooltipPhase::FadeIn ||
                 _hoverTip.phase == TooltipPhase::Shown;
    bool onShownTarget =
        shown && tipCell == _hoverTipCell && tipButton == _hoverTipButton;
    if (shown && !onShownTarget) {
        FadeOutTooltip(_hoverTip);
    }
    if (!haveTarget || onShownTarget) {
        _hoverArmed = false;
        ReviewTooltipTimer();
        return;
    }
    _armedCell = tipCell;
    _armedButton = tipButton;
    // Every real cursor move restarts the countdown (no reshow shortcut).
    _armedAt = GetTickCount64();
    _hoverArmed = true;
    if (!_tooltipTimer && _window != nullptr) {
        SetTimer(_window, c_TimerTooltip, 16, nullptr);
        _tooltipTimer = true;
    }
}

std::wstring WinishPanel::HoverTooltipText(PanelCell cell,
                                           int button) const {
    if (cell.IsValid()) {
        return _snapshot.columns[cell.column].rows[cell.row].annotation;
    }
    switch (button) {
    case 0:
        return LoadPanelString(IDS_TOOLTIP_PREVIOUS_PAGE);
    case 1:
        return LoadPanelString(IDS_TOOLTIP_NEXT_PAGE);
    case 2:
        return LoadPanelString(_snapshot.expanded
                                   ? IDS_TOOLTIP_CLOSE_EXPANDED
                                   : IDS_TOOLTIP_OPEN_EXPANDED);
    default:
        return {};
    }
}

// The selection tooltip centers on the highlighted cell with its bottom
// edge touching the highlight box; it may overflow the panel but stays in
// the work area.
POINT WinishPanel::SelectionTooltipTopLeft(int column, int row,
                                           float width) const {
    RECT visible = VisiblePanelRect();
    float scale = _layout.scale;
    float panelX = static_cast<float>(visible.left);
    float panelY = static_cast<float>(visible.top);
    float x = panelX + _layout.columnLeft[column] +
              (_layout.columnWidth[column] - width) / 2.0f;
    float cellTop = panelY + _layout.listTop +
                    static_cast<float>(row) * _layout.rowHeight;
    float height = M::c_TooltipHeight * scale;
    HMONITOR monitor = MonitorFromRect(&visible, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    float y = cellTop + M::c_RowInset * scale - height;
    if (y < static_cast<float>(info.rcWork.top)) {
        y = cellTop + _layout.rowHeight;
    }
    x = std::clamp(x, static_cast<float>(info.rcWork.left),
                   std::max(static_cast<float>(info.rcWork.left),
                            static_cast<float>(info.rcWork.right) - width));
    return {static_cast<LONG>(x + 0.5f), static_cast<LONG>(y + 0.5f)};
}

// The hover tooltip follows the pointer, tooltip-style: it opens below the
// cursor position captured at fire time (the countdown guarantees the
// cursor is at rest on the target).
POINT WinishPanel::HoverCellTooltipTopLeft(float width) const {
    POINT cursor = {};
    GetCursorPos(&cursor);
    float scale = _layout.scale;
    float height = M::c_TooltipHeight * scale;
    float gap = M::c_TooltipCursorGapY * scale;
    HMONITOR monitor = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    float x = static_cast<float>(cursor.x);
    float y = static_cast<float>(cursor.y) + gap;
    if (y + height > static_cast<float>(info.rcWork.bottom)) {
        y = static_cast<float>(cursor.y) - gap - height;
    }
    x = std::clamp(x, static_cast<float>(info.rcWork.left),
                   std::max(static_cast<float>(info.rcWork.left),
                            static_cast<float>(info.rcWork.right) - width));
    return {static_cast<LONG>(x + 0.5f), static_cast<LONG>(y + 0.5f)};
}

POINT WinishPanel::ButtonTooltipTopLeft(int button, float width) const {
    RECT visible = VisiblePanelRect();
    float scale = _layout.scale;
    float panelX = static_cast<float>(visible.left);
    float panelY = static_cast<float>(visible.top);
    float centerX = panelX + _layout.buttonCenterX[button];
    float buttonBottom = panelY + _layout.footerCenterY +
                         M::c_ButtonSize * scale / 2.0f;
    float height = M::c_TooltipHeight * scale;
    HMONITOR monitor = MonitorFromRect(&visible, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info = {sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    float x = centerX - width / 2.0f;
    float y = buttonBottom + M::c_TooltipButtonGapY * scale;
    if (y + height > static_cast<float>(info.rcWork.bottom)) {
        y = buttonBottom - M::c_ButtonSize * scale -
            M::c_TooltipButtonGapY * scale - height;
    }
    x = std::clamp(x, static_cast<float>(info.rcWork.left),
                   std::max(static_cast<float>(info.rcWork.left),
                            static_cast<float>(info.rcWork.right) - width));
    return {static_cast<LONG>(x + 0.5f), static_cast<LONG>(y + 0.5f)};
}

void WinishPanel::EmitEvent(PanelCell cell, int button) {
    if (!_onEvent) {
        return;
    }
    if (button >= 0) {
        static constexpr PanelEvent kinds[] = {PanelEvent::PagePrevious,
                                               PanelEvent::PageNext,
                                               PanelEvent::ToggleExpand};
        if (ButtonEnabled(button)) {
            _onEvent(kinds[button], -1, _snapshot.generation);
        }
        return;
    }
    if (cell.IsValid()) {
        int stride = std::max(_snapshot.rowSlots, 1);
        _onEvent(PanelEvent::Candidate, cell.column * stride + cell.row,
                 _snapshot.generation);
    }
}

LRESULT CALLBACK WinishPanel::WindowProc(HWND window, UINT message,
                                         WPARAM wparam, LPARAM lparam) {
    switch (message) {
    case WM_PAINT:
        // DirectComposition presents the content; nothing to paint.
        ValidateRect(window, nullptr);
        return 0;
    // Never steal focus from the composition target.
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    default:
        break;
    }

    auto *self = reinterpret_cast<WinishPanel *>(
        GetWindowLongPtrW(window, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(window, message, wparam, lparam);
    }
    switch (message) {
    // Every non-interactive part of the panel doubles as a drag handle;
    // cells and buttons stay client.
    case WM_NCHITTEST: {
        POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        ScreenToClient(window, &point);
        D2D1_POINT_2F local = self->PanelLocal(point);
        if (local.x >= 0 && local.x <= self->_layout.panelWidth &&
            local.y >= 0 && local.y <= self->_layout.panelHeight &&
            !self->CellAt(local).IsValid() &&
            self->FooterButtonAt(local) < 0) {
            return HTCAPTION;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }
    case WM_MOUSEMOVE: {
        if (GetCapture() == window) {
            // Visuals freeze while a press is held; only the click-vs-drag
            // threshold is tracked.
            POINT screen = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            ClientToScreen(window, &screen);
            if (std::abs(screen.x - self->_pressScreen.x) >
                    GetSystemMetrics(SM_CXDRAG) ||
                std::abs(screen.y - self->_pressScreen.y) >
                    GetSystemMetrics(SM_CYDRAG)) {
                self->_pressMoved = true;
            }
            return 0;
        }
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
        TrackMouseEvent(&track);
        self->UpdateHoverState({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        return 0;
    }
    // A leave can fire spuriously right after a capture release while the
    // cursor is still on the panel: recompute from the cursor instead of
    // clearing blindly (a true leave computes to no hover anyway).
    case WM_MOUSELEAVE: {
        if (GetCapture() == window) {
            return 0;
        }
        POINT cursor;
        GetCursorPos(&cursor);
        ScreenToClient(window, &cursor);
        self->UpdateHoverState(cursor);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        SetCapture(window);
        POINT client = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        self->_pressScreen = client;
        ClientToScreen(window, &self->_pressScreen);
        self->_pressMoved = false;
        // A press dismisses the hover tooltip and stops its countdown.
        self->_hoverArmed = false;
        self->FadeOutTooltip(self->_hoverTip);
        D2D1_POINT_2F point = self->PanelLocal(client);
        self->SetMouseVisuals(self->_hoverCell, self->_hoverButton,
                              self->CellAt(point),
                              self->FooterButtonAt(point));
        return 0;
    }
    case WM_LBUTTONUP: {
        if (GetCapture() == window) {
            ReleaseCapture();
        }
        D2D1_POINT_2F point = self->PanelLocal(
            {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        PanelCell cell = self->CellAt(point);
        int button = self->FooterButtonAt(point);
        // A moved press is a drag, not a click; either way the release
        // hands the hover to whatever is under the cursor now.
        bool clicked = !self->_pressMoved && cell == self->_pressedCell &&
                       button == self->_pressedButton;
        self->SetMouseVisuals(cell, button, {}, -1);
        if (clicked) {
            self->EmitEvent(cell, button);
        }
        return 0;
    }
    // A detent may arrive in fractional steps on precision devices.
    case WM_MOUSEWHEEL:
        if (GetCapture() != window && self->_onEvent) {
            self->_wheelAccum += GET_WHEEL_DELTA_WPARAM(wparam);
            for (; self->_wheelAccum >= WHEEL_DELTA;
                 self->_wheelAccum -= WHEEL_DELTA) {
                self->_onEvent(PanelEvent::WheelUp, -1,
                               self->_snapshot.generation);
            }
            for (; self->_wheelAccum <= -WHEEL_DELTA;
                 self->_wheelAccum += WHEEL_DELTA) {
                self->_onEvent(PanelEvent::WheelDown, -1,
                               self->_snapshot.generation);
            }
        }
        return 0;
    case WM_TIMER:
        if (wparam == c_TimerTooltip) {
            if (self->_d2dContext != nullptr) {
                self->TooltipTick(GetTickCount64());
            }
            return 0;
        }
        if (wparam == c_TimerDotScroll && self->_dotScrolling) {
            // Progress runs on elapsed time, so dropped ticks on a slow
            // machine still land the animation on schedule.
            float elapsed = static_cast<float>(
                GetTickCount64() - self->_dotScrollStartTick);
            float t = std::min(1.0f, elapsed / M::c_DotScrollMs);
            float eased = 1.0f - (1.0f - t) * (1.0f - t);
            self->_dotWindowCurrent =
                self->_dotScrollFrom +
                (static_cast<float>(self->_dotWindowTarget) -
                 self->_dotScrollFrom) *
                    eased;
            if (t >= 1.0f) {
                self->_dotWindowCurrent =
                    static_cast<float>(self->_dotWindowTarget);
                KillTimer(window, c_TimerDotScroll);
                self->_dotScrolling = false;
            }
            self->RenderFrame();
        }
        return 0;
    // Only the hover tooltip goes stale in a drag: the pointer is held
    // on the panel, so its target no longer means anything. The
    // selection one follows the panel via WM_MOVE.
    case WM_ENTERSIZEMOVE:
        self->HideTooltipNow(self->_hoverTip);
        self->_hoverArmed = false;
        self->ReviewTooltipTimer();
        return 0;
    case WM_MOVE:
        self->RepositionSelectionTooltip();
        return 0;
    // A drag can land the panel on a monitor whose WM_DPICHANGED was
    // ignored; settle the scale where the panel actually ended up,
    // keeping the visible panel's anchored edge at its drop point
    // (keeping the window's top instead would shift a bottom-aligned
    // panel by the reserve slack).
    case WM_EXITSIZEMOVE: {
        RECT visible = self->VisiblePanelRect();
        HMONITOR monitor =
            MonitorFromRect(&visible, MONITOR_DEFAULTTONEAREST);
        UINT dpi = DpiForMonitor(monitor);
        MONITORINFO info = {sizeof(info)};
        if (dpi == self->_formatDpi || !GetMonitorInfoW(monitor, &info)) {
            return 0;
        }
        self->_inDpiRelayout = true;
        if (self->Relayout(dpi, info.rcWork) && self->RenderAligned()) {
            Placement dropPoint;
            dropPoint.left = static_cast<float>(visible.left);
            dropPoint.top = static_cast<float>(visible.top);
            dropPoint.bottom = static_cast<float>(visible.bottom);
            dropPoint.bottomAnchored = self->_bottomAnchored;
            POINT origin = self->WindowOriginFor(dropPoint);
            SetWindowPos(window, nullptr, origin.x, origin.y,
                         self->_layout.windowSize.cx,
                         self->_layout.windowSize.cy,
                         SWP_NOACTIVATE | SWP_NOZORDER);
        }
        self->_inDpiRelayout = false;
        return 0;
    }
    // Per-monitor DPI: the panel keeps where it was dragged and rebuilds
    // at the new scale. The suggested rect supplies the origin only —
    // text metrics do not scale linearly, so the size has to be
    // recomputed. Diverging from the suggested size can flip the
    // majority-coverage monitor back and re-enter this handler from
    // inside SetWindowPos; the guard breaks the cycle.
    case WM_DPICHANGED: {
        if (self->_inDpiRelayout || !IsWindowVisible(window)) {
            return 0;
        }
        // The DPI assignment follows the whole window rect, not the
        // visible panel; obey the message only when it matches the
        // monitor under the visible panel — a drag onto that monitor, or
        // that monitor's own scale changing.
        RECT visible = self->VisiblePanelRect();
        if (DpiForMonitor(MonitorFromRect(&visible,
                                          MONITOR_DEFAULTTONEAREST)) !=
            LOWORD(wparam)) {
            return 0;
        }
        const RECT *suggested = reinterpret_cast<const RECT *>(lparam);
        HMONITOR monitor =
            MonitorFromRect(suggested, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info = {sizeof(info)};
        if (!GetMonitorInfoW(monitor, &info)) {
            return 0;
        }
        self->DropTooltips();
        self->_inDpiRelayout = true;
        if (self->Relayout(LOWORD(wparam), info.rcWork) &&
            self->RenderAligned()) {
            SetWindowPos(window, nullptr, suggested->left, suggested->top,
                         self->_layout.windowSize.cx,
                         self->_layout.windowSize.cy,
                         SWP_NOACTIVATE | SWP_NOZORDER);
        }
        self->_inDpiRelayout = false;
        return 0;
    }
    // Theme and accent changes broadcast to top-level windows; re-render
    // with freshly resolved colors.
    case WM_SETTINGCHANGE:
        if (lparam != 0 &&
            wcscmp(reinterpret_cast<const wchar_t *>(lparam),
                   L"ImmersiveColorSet") == 0) {
            self->RenderFrame();
            self->RepaintTooltips();
        }
        return 0;
    case WM_DWMCOLORIZATIONCOLORCHANGED:
        self->RenderFrame();
        self->RepaintTooltips();
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

} // namespace MacishType::Windows
