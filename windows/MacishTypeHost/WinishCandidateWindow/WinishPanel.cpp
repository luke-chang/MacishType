#include "WinishPanel.h"

#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "../../Common/HostLocale.h"
#include "../../MacishTypeUI/Platform/D2DHelpers.h"
#include "../../MacishTypeUI/Platform/DWriteHelpers.h"
#include "../../MacishTypeUI/Platform/MonitorDpi.h"
#include "../../MacishTypeUI/Platform/ResourceStrings.h"
#include "../../MacishTypeUI/Platform/SystemTheme.h"
#include "../../MacishTypeUI/Platform/UICompositor.h"
#include "WinishBand.h"
#include "WinishMetrics.h"
#include "WinishStrings.h"


namespace MacishType::Windows {

namespace M = WinishMetrics;
using Microsoft::WRL::ComPtr;

namespace {

constexpr wchar_t c_WindowClass[] = L"MacishTypeCandidateWindow";

// High custom timer ids: the system reuses low ids on popup windows.
constexpr UINT_PTR c_TimerTooltip = 0xA3;
constexpr UINT_PTR c_TimerDotScroll = 0xA4;
// Posted by the effects watch from the system's change callbacks.
constexpr UINT c_EffectsMessage = WM_APP + 1;

void TrackLeave(HWND window) {
    TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, window, 0};
    TrackMouseEvent(&track);
}

DWRITE_LINE_METRICS FirstLineOf(IDWriteTextLayout *layout) {
    DWRITE_LINE_METRICS line = {};
    UINT32 count = 1;
    layout->GetLineMetrics(&line, 1, &count);
    return line;
}

// Text widths come back out of sums the layout built from measured widths,
// and DirectWrite trims anything a rounding error short; this much slack is
// far below a pixel.
constexpr float c_TrimSlack = 0.01f;

// Frame and list padding at both ends, the footer divider, and the footer.
constexpr float c_ChromeHeight =
    2.0f * (M::c_BorderThickness + M::c_ListPadding) + M::c_BorderThickness +
    M::c_FooterHeight;

// Height slots of the page on screen: the snapshot's, or the tallest column
// when that is taller.
int RowSlotsOf(const WinishPanel::Snapshot &snapshot) {
    int tallestColumn = 0;
    for (const WinishPanel::Column &column : snapshot.columns) {
        tallestColumn = std::max(tallestColumn,
                                 static_cast<int>(column.rows.size()));
    }
    return std::max(snapshot.rowSlots, tallestColumn);
}

// The window's height reserve: a full page under a prompt band whatever the
// snapshot shows, so candidate-count and prompt changes never resize it.
float ReservedPanelHeight(const WinishPanel::Snapshot &snapshot,
                          int fontSize, float scale) {
    int rowSlots = std::max(snapshot.rowSlotsMax, RowSlotsOf(snapshot));
    return (c_ChromeHeight + M::c_PromptHeight) * scale +
           static_cast<float>(rowSlots) * (M::RowHeightFor(fontSize) * scale);
}

// The snapshot's font size, or the largest smaller one whose reserve fits
// the work area. The reserve follows the page size, not the candidates
// shown, so the size holds while the screen and page size do.
int FittingFontSize(const WinishPanel::Snapshot &snapshot, UINT dpi,
                    const RECT &workArea) {
    // Empty when the monitor query failed: nothing to fit against.
    if (IsRectEmpty(&workArea)) {
        return snapshot.fontSize;
    }
    float scale = M::ScaleFor(dpi);
    float available = static_cast<float>(workArea.bottom - workArea.top) -
                      2.0f * M::c_WorkAreaPadding * scale;
    int fontSize = snapshot.fontSize;
    while (fontSize > M::c_MinimumFontSize &&
           ReservedPanelHeight(snapshot, fontSize, scale) > available) {
        fontSize--;
    }
    return fontSize;
}

} // namespace

WinishPanel::WinishPanel(EventSink onEvent, HWND ownerWindow)
    : _onEvent(std::move(onEvent)), _ownerWindow(ownerWindow) {}

WinishPanel::~WinishPanel() {
    _effects.Release();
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
    // Asked first: without one nothing shows, so no devices are made for it.
    if (UICompositor() == nullptr) {
        return false;
    }
    if (!UIDevices().Create() || !_composition.Create(_window, true)) {
        return false;
    }
    _effects.Watch(_window, c_EffectsMessage);
    return true;
}

void WinishPanel::ResetTextFormats() {
    _candidateFormat.Reset();
    _indexFormat.Reset();
    _annotationFormat.Reset();
    _captionFormat.Reset();
    _buttonTooltipFormat.Reset();
    _iconArrowFormat.Reset();
    _iconExpandFormat.Reset();
    _formatFontSize = 0;
    _formatDpi = 0;
}

void WinishPanel::ReleaseDeviceResources() {
    // No new frame is coming until the next Show, and a fading tooltip does
    // not repaint, so the tooltips go with the frame. Any other surface on
    // the thread finds a released device at its next EnsureSwapChain.
    DropTooltips();
    _composition.Detach();
    UIDevices().ReleaseIfLost();
}

void WinishPanel::EnsureFontFallback() {
    const FontSupplement *supplement = _snapshot.fontSupplement.get();
    if (_fontFallback != nullptr || supplement == nullptr ||
        supplement->empty()) {
        return;
    }
    ComPtr<IDWriteFactory2> factory;
    ComPtr<IDWriteFontCollection> collection;
    ComPtr<IDWriteFontFallback> system;
    ComPtr<IDWriteFontFallbackBuilder> builder;
    // Checking for updates: the supplement may name a font just installed.
    if (FAILED(DWrite()->QueryInterface(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->GetSystemFontCollection(&collection, TRUE)) ||
        FAILED(factory->GetSystemFontFallback(&system)) ||
        FAILED(factory->CreateFontFallbackBuilder(&builder))) {
        return;
    }
    for (const FontSupplementFamily &entry : *supplement) {
        const wchar_t *family = entry.family.c_str();
        builder->AddMapping(entry.ranges.data(),
                            static_cast<UINT32>(entry.ranges.size()), &family,
                            1, collection.Get());
    }
    if (SUCCEEDED(builder->AddMappings(system.Get()))) {
        builder->CreateFontFallback(&_fontFallback);
    }
}

bool WinishPanel::EnsureTextFormats(int fontSize, UINT dpi) {
    if (_candidateFormat != nullptr && _formatFontSize == fontSize &&
        _formatDpi == dpi) {
        return true;
    }
    ResetTextFormats();
    EnsureFontFallback();
    float scale = M::ScaleFor(dpi);
    auto make = [&](const wchar_t *family, float size,
                    ComPtr<IDWriteTextFormat> &format) {
        if (!MakeTextFormat(DWrite(), family, DWRITE_FONT_WEIGHT_NORMAL,
                            size * scale, c_HostLocale, format)) {
            return false;
        }
        ComPtr<IDWriteTextFormat1> withFallback;
        if (_fontFallback != nullptr && SUCCEEDED(format.As(&withFallback))) {
            withFallback->SetFontFallback(_fontFallback.Get());
        }
        return true;
    };
    if (!make(c_CandidateBaseFamily, static_cast<float>(fontSize),
              _candidateFormat) ||
        !make(c_CandidateBaseFamily, M::IndexFontSizeFor(fontSize), _indexFormat) ||
        !make(c_CandidateBaseFamily, M::AnnotationFontSizeFor(fontSize),
              _annotationFormat) ||
        !make(c_CandidateBaseFamily, M::c_CaptionFontSize, _captionFormat) ||
        !make(c_CandidateBaseFamily, M::c_ButtonTooltipFontSize,
              _buttonTooltipFormat) ||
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

WinishPanel::Layout WinishPanel::ComputeLayout(UINT dpi, const RECT &workArea,
                                               int fontSize) {
    Layout layout;
    layout.scale = M::ScaleFor(dpi);
    float scale = layout.scale;

    layout.rowHeight = M::RowHeightFor(fontSize) * scale;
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
        float textWidth = MeasureTextWidth(DWrite(),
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

    layout.rowSlots = RowSlotsOf(_snapshot);
    layout.promptHeight =
        _snapshot.prompt.empty() ? 0.0f : M::c_PromptHeight * scale;

    // Width follows the rows on screen: the original resizes per page and
    // sizes every expanded column by its own content.
    // The column minimum starts at the text origin, so an unlabeled panel
    // is not padded out to the labeled width.
    float textStartX = _snapshot.indexColumn ? M::TextStartXFor(fontSize)
                                             : M::c_TextStartXUnlabeled;
    layout.textStartX = textStartX * scale;
    layout.columnMinWidth =
        M::ColumnMinWidthFor(fontSize, _snapshot.expanded, textStartX) *
        scale;
    float tailWidth = M::TailWidthFor(_snapshot.expanded) * scale;
    float columnsWidth = 0.0f;
    for (const Column &column : _snapshot.columns) {
        float textWidth = 0.0f;
        float annotationWidth = 0.0f;
        for (const Row &row : column.rows) {
            textWidth = std::max(
                textWidth, MeasureTextWidth(DWrite(),
                                        _candidateFormat.Get(), row.text));
            if (!_snapshot.expanded) {
                annotationWidth = std::max(
                    annotationWidth,
                    MeasureTextWidth(DWrite(),
                                 _annotationFormat.Get(), row.annotation));
            }
        }
        float contentWidth = textWidth;
        if (annotationWidth > 0.0f) {
            contentWidth += M::c_AnnotationGap * scale + annotationWidth;
        }
        float columnWidth =
            std::max(layout.columnMinWidth,
                     layout.textStartX + tailWidth + contentWidth);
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
                              MeasureTextWidth(DWrite(),
                                           _captionFormat.Get(),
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
    layout.panelHeight =
        c_ChromeHeight * scale + layout.promptHeight +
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

    // RenderAligned places the panel inside the reserve and ApplyRegion
    // clips the rest away.
    layout.windowSize =
        windowSizeFor(ReservedPanelHeight(_snapshot, fontSize, scale));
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

bool WinishPanel::Relayout(UINT dpi, const RECT &workArea) {
    int fontSize = FittingFontSize(_snapshot, dpi, workArea);
    if (!EnsureDeviceResources() || !EnsureTextFormats(fontSize, dpi)) {
        return false;
    }
    _layout = ComputeLayout(dpi, workArea, fontSize);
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
    if (!_composition.EnsureSwapChain(UIDevices().d3d.Get(),
                                      _layout.windowSize)) {
        ReleaseDeviceResources();
        return false;
    }
    if (!RenderFrame()) {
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
    if (snapshot.fontSupplement != _snapshot.fontSupplement) {
        _fontFallback.Reset();
        ResetTextFormats();
    }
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
        // No new frame is coming; a tooltip left up would belong to the old
        // one.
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

    // Tooltips: a new candidate set (or a layout toggle) drops them all
    // instantly; within one set a fresh snapshot cancels the pending
    // hover. The radical tooltip pops at once when the selection changes
    // and when the expanded view opens over an annotated selection
    // (expanded mode only — the collapsed list already shows radicals in
    // its annotation column).
    bool generationChanged = _snapshot.generation != previousGeneration;
    if (generationChanged) {
        DropTooltips();
        _poppedCell = {};
        _poppedButton = -1;
    } else {
        _armed.reset();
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
                _captionFormat.Get(), selected.annotation, _layout.scale);
            // The outgoing tooltip fades where it is while the new one
            // fades in on the other flyout.
            if (SelectionTip().phase != TooltipPhase::Idle) {
                FadeOutTooltip(SelectionTip());
                _selectionCurrent ^= 1;
            }
            ShowTooltip(SelectionTip(),
                        {_snapshot.activeColumn, _snapshot.highlight}, -1,
                        selected.annotation,
                        SelectionTooltipTopLeft(_snapshot.activeColumn,
                                                _snapshot.highlight, width));
            selectionPopped = true;
        }
    }
    if (!generationChanged && !selectionPopped) {
        if (_snapshot.selectedAbsolute != previousSelection) {
            FadeOutTooltip(SelectionTip());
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
    if (_window == nullptr || _composition.SwapChain() == nullptr ||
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
        _composition.Detach();
    }
}

bool WinishPanel::RenderFrame() {
    if (_composition.SwapChain() == nullptr ||
        (_snapshot.columns.empty() && _snapshot.message.empty())) {
        return false;
    }
    // Another surface may have lost the thread's device and made it again
    // since this swap chain was made; the chain follows before the pass.
    if (!EnsureDeviceResources() ||
        !_composition.EnsureSwapChain(UIDevices().d3d.Get(),
                                      _layout.windowSize) ||
        !_composition.BeginDraw(Context(), 96.0f)) {
        ReleaseDeviceResources();
        return false;
    }
    Draw(_layout, ResolveTheme(_snapshot.themeMode), _effects.Live());
    if (FAILED(_composition.EndDraw(Context()))) {
        ReleaseDeviceResources();
        return false;
    }
    return true;
}

void WinishPanel::DrawShadow(const Layout &layout,
                             const ThemeColors &theme) {
    float scale = layout.scale;
    float radius = M::c_CornerRadius * scale;
    DrawRoundedShadow(
        Context(),
        {D2D1::RectF(0, 0, layout.panelWidth, layout.panelHeight), radius,
         radius},
        D2D1::SizeF(layout.panelWidth, layout.panelHeight),
        M::c_ShadowBlurStandardDeviation * scale, theme.shadow,
        D2D1::Point2F(layout.panelOrigin.x,
                      layout.panelOrigin.y + M::c_ShadowOffsetY * scale));
}

bool WinishPanel::MakeTrimmedLayout(
    const std::wstring &text, IDWriteTextFormat *format, float maxWidth,
    float height, ComPtr<IDWriteTextLayout> &out) {
    if (text.empty() ||
        FAILED(DWrite()->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()), format,
            maxWidth + c_TrimSlack, height, &out))) {
        return false;
    }
    DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0,
                                0};
    ComPtr<IDWriteInlineObject> ellipsis;
    DWrite()->CreateEllipsisTrimmingSign(out.Get(), &ellipsis);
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
    Context()->DrawTextLayout(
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
    if (!MakeTrimmedLayout(_snapshot.prompt, _captionFormat.Get(),
                           layout.panelWidth - 2.0f * inset,
                           layout.promptHeight, promptLayout)) {
        return;
    }
    float border = M::c_BorderThickness * layout.scale;
    DWRITE_LINE_METRICS line = FirstLineOf(promptLayout.Get());
    brush->SetColor(theme.textSecondary);
    Context()->DrawTextLayout(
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
    const D2D1_COLOR_F &primary =
        cellFill != nullptr ? theme.textPrimaryOnFill : theme.textPrimary;
    const D2D1_COLOR_F &secondary =
        cellFill != nullptr ? theme.textSecondaryOnFill : theme.textSecondary;
    if (cellFill != nullptr) {
        D2D1_RECT_F box = CellBox(column, row);
        brush->SetColor(*cellFill);
        D2D1_ROUNDED_RECT highlight = {
            D2D1::RectF(originX + box.left, originY + box.top,
                        originX + box.right, originY + box.bottom),
            M::c_HighlightCornerRadius * scale,
            M::c_HighlightCornerRadius * scale};
        Context()->FillRoundedRectangle(highlight, brush);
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
        Context()->FillRoundedRectangle(indicator, brush);
    }

    // The expanded grid drops the radical column; the radical rides the
    // tooltip instead.
    float tailReserve = M::TailWidthFor(_snapshot.expanded) * scale;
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
        Context()->DrawTextLayout(
            D2D1::Point2F(left,
                          rowBaseline - FirstLineOf(part).baseline),
            part, brush);
    };

    float slotLeft = M::c_IndexSlotLeft * scale;
    ComPtr<IDWriteTextLayout> labelLayout;
    if (_snapshot.indexColumn &&
        MakeTrimmedLayout(cell.label, _indexFormat.Get(),
                          layout.textStartX - slotLeft, layout.rowHeight,
                          labelLayout)) {
        float slotCenter = (slotLeft + layout.textStartX) / 2.0f;
        DWRITE_TEXT_METRICS metrics = {};
        labelLayout->GetMetrics(&metrics);
        drawAtBaseline(labelLayout.Get(),
                       originX + columnLeft + slotCenter - metrics.width / 2.0f,
                       secondary);
    }

    // A pressed unselected cell dims its text.
    drawAtBaseline(textLayout.Get(),
                   originX + columnLeft + layout.textStartX,
                   (!selected && pressed) ? secondary : primary);

    if (annotationLayout != nullptr) {
        drawAtBaseline(annotationLayout.Get(),
                       originX + columnLeft + annotationLeft, secondary);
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
        if (theme.highContrast) {
            bool active = dot == _snapshot.activeDot;
            float halfAlong = pitch * edge / 2.0f;
            float halfAcross = M::c_DotCapsuleAcross * scale * edge / 2.0f;
            D2D1_RECT_F capsule =
                _snapshot.expanded ? RectAround(center, halfAlong, halfAcross)
                                   : RectAround(center, halfAcross, halfAlong);
            float radius = M::c_DotCapsuleCornerRadius * scale * edge;
            brush->SetColor(active ? theme.subtleSecondary : theme.panelFill);
            Context()->FillRoundedRectangle({capsule, radius, radius}, brush);
            if (active) {
                brush->SetColor(theme.panelFill);
                Context()->FillRectangle(
                    RectAround(center, diameter / 2.0f, diameter / 2.0f),
                    brush);
            }
            brush->SetColor(theme.textTertiary);
        }
        Context()->FillEllipse(
            {center, diameter / 2.0f, diameter / 2.0f}, brush);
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
    Context()->FillRectangle(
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
            D2D1_ROUNDED_RECT box = {RectAround({centerX, centerY}, half, half),
                                     M::c_ButtonCornerRadius * scale,
                                     M::c_ButtonCornerRadius * scale};
            Context()->FillRoundedRectangle(box, brush);
        }
        std::wstring glyph(1, glyphs[button]);
        ComPtr<IDWriteTextLayout> glyphLayout;
        if (!MakeTrimmedLayout(glyph, formats[button], 100.0f * scale,
                               100.0f * scale, glyphLayout)) {
            continue;
        }
        DWRITE_TEXT_METRICS metrics = {};
        glyphLayout->GetMetrics(&metrics);
        brush->SetColor(!enabled       ? theme.textDisabled
                        : buttonPressed ? theme.textSecondaryOnFill
                        : buttonHovered ? theme.textPrimaryOnFill
                                        : theme.textPrimary);
        Context()->DrawTextLayout(
            D2D1::Point2F(centerX - metrics.width / 2.0f,
                          centerY - metrics.height / 2.0f),
            glyphLayout.Get(), brush);
    }
}

void WinishPanel::Draw(const Layout &layout, const ThemeColors &theme,
                       bool shadows) {
    float scale = layout.scale;

    if (shadows) {
        DrawShadow(layout, theme);
    }

    ComPtr<ID2D1SolidColorBrush> brush;
    Context()->CreateSolidColorBrush(theme.panelFill, &brush);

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
    Context()->FillRoundedRectangle(panel, brush.Get());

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
    Context()->DrawRoundedRectangle(frame, brush.Get(), border);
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

bool WinishPanel::InPanel(D2D1_POINT_2F point) const {
    return point.x >= 0 && point.x <= _layout.panelWidth && point.y >= 0 &&
           point.y <= _layout.panelHeight;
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

// The cell's highlight box plus the gap that separates it from its
// neighbors and from the panel's edge.
bool WinishPanel::WithinCellPadding(PanelCell cell,
                                    D2D1_POINT_2F point) const {
    if (cell.column < 0 ||
        cell.column >= static_cast<int>(_snapshot.columns.size()) ||
        cell.row < 0 ||
        cell.row >=
            static_cast<int>(_snapshot.columns[cell.column].rows.size())) {
        return false;
    }
    float reach = 2.0f * M::c_RowInset * _layout.scale;
    D2D1_RECT_F box = CellBox(cell.column, cell.row);
    return point.x >= box.left - reach && point.x <= box.right + reach &&
           point.y >= box.top - reach && point.y <= box.bottom + reach;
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
    // The system replays WM_MOUSEMOVE at the same screen point when the
    // window under the pointer changes (a tooltip hiding), the panel moves
    // or it repaints; those are not moves.
    bool moved = screen.x != _lastMouseScreen.x ||
                 screen.y != _lastMouseScreen.y;
    if (_hoverSuppressed) {
        if (!moved) {
            return;
        }
        if (_lastMouseScreen.x == LONG_MIN) {
            _lastMouseScreen = screen;
            return;
        }
        _hoverSuppressed = false;
    }
    _lastMouseScreen = screen;
    if (moved) {
        _lastMoveAt = GetTickCount64();
    }

    D2D1_POINT_2F point = PanelLocal(client);
    PanelCell cell = CellAt(point);
    int button = FooterButtonAt(point);
    SetMouseVisuals(cell, button, _pressedCell, _pressedButton);
    RetargetHoverTooltip(cell, button, point);
}

std::array<WinishPanel::TooltipState *, 3> WinishPanel::Tooltips() {
    return {&_selectionTips[0], &_selectionTips[1], &_hoverTip};
}

float WinishPanel::TooltipOpacity(const TooltipState &tip, ULONGLONG now) {
    float t = static_cast<float>(now - tip.phaseStart) / M::c_TooltipFadeMs;
    switch (tip.phase) {
    case TooltipPhase::FadeIn:
        return std::min(1.0f, t);
    case TooltipPhase::FadeOut:
        return std::max(0.0f, 1.0f - t);
    case TooltipPhase::Shown:
        return 1.0f;
    default:
        return 0.0f;
    }
}

void WinishPanel::StartFade(TooltipState &tip, TooltipPhase phase,
                            float target) {
    ULONGLONG now = GetTickCount64();
    float opacity = TooltipOpacity(tip, now);
    tip.phase = phase;
    // Backdated by the part of the fade already behind, so the phase ends
    // together with the compositor's run.
    tip.phaseStart =
        now - static_cast<ULONGLONG>((1.0f - std::fabs(target - opacity)) *
                                     M::c_TooltipFadeMs);
    tip.flyout.Fade(opacity, target);
    ArmTooltipTimer();
}

WinishPanel::TooltipStyle WinishPanel::TooltipStyleFor(int button) const {
    if (button >= 0) {
        return {_buttonTooltipFormat.Get(), M::c_ButtonTooltipHeight};
    }
    return {_captionFormat.Get(), M::c_CellTooltipHeight};
}

void WinishPanel::ShowTooltip(TooltipState &tip, PanelCell cell, int button,
                              std::wstring text, POINT topLeft) {
    if (text.empty() || Context() == nullptr) {
        return;
    }
    ThemeColors theme = ResolveTheme(_snapshot.themeMode);
    TooltipStyle style = TooltipStyleFor(button);
    if (!tip.flyout.Show(style.format, _window, std::move(text), _layout.scale,
                         style.height, theme, _effects.Live(), topLeft)) {
        return;
    }
    tip.cell = cell;
    tip.button = button;
    // Annotations pop on their own; a button's label stays while the pointer
    // does.
    tip.autoPop = cell.IsValid();
    tip.shownAt = GetTickCount64();
    StartFade(tip, TooltipPhase::FadeIn, 1.0f);
}

void WinishPanel::RepositionSelectionTooltip() {
    // A fading tooltip still shows the old cell's text, so re-aiming it
    // at the current highlight would misplace it.
    TooltipState &tip = SelectionTip();
    if (tip.phase != TooltipPhase::FadeIn && tip.phase != TooltipPhase::Shown) {
        return;
    }
    if (tip.cell != PanelCell{_snapshot.activeColumn, _snapshot.highlight}) {
        return;
    }
    tip.flyout.MoveTo(SelectionTooltipTopLeft(_snapshot.activeColumn,
                                              _snapshot.highlight,
                                              tip.flyout.ShownWidth()));
}

void WinishPanel::FadeOutTooltip(TooltipState &tip) {
    if (tip.phase == TooltipPhase::Idle ||
        tip.phase == TooltipPhase::FadeOut) {
        return;
    }
    StartFade(tip, TooltipPhase::FadeOut, 0.0f);
}

void WinishPanel::HideTooltipNow(TooltipState &tip) {
    tip.phase = TooltipPhase::Idle;
    tip.cell = {};
    tip.button = -1;
    tip.flyout.Hide();
}

void WinishPanel::DropTooltips() {
    for (TooltipState *tip : Tooltips()) {
        HideTooltipNow(*tip);
    }
    _armed.reset();
    ReviewTooltipTimer();
}

void WinishPanel::RepaintTooltips() {
    if (Context() == nullptr) {
        return;
    }
    ThemeColors theme = ResolveTheme(_snapshot.themeMode);
    bool shadows = _effects.Live();
    for (TooltipState *tip : Tooltips()) {
        // A failed present is device loss: the tooltip hides rather than
        // freeze on a stale frame (only Show rebuilds its swap chain).
        if (tip->phase != TooltipPhase::Idle &&
            !tip->flyout.Render(theme, shadows)) {
            HideTooltipNow(*tip);
        }
    }
}

void WinishPanel::AdvanceTooltip(TooltipState &tip, ULONGLONG now) {
    bool fadeDone =
        now - tip.phaseStart >= static_cast<ULONGLONG>(M::c_TooltipFadeMs);
    if (tip.phase == TooltipPhase::FadeIn) {
        if (fadeDone) {
            tip.phase = TooltipPhase::Shown;
        }
    } else if (tip.phase == TooltipPhase::Shown) {
        if (tip.autoPop &&
            now - tip.shownAt >=
                static_cast<ULONGLONG>(M::c_TooltipAutoPopMs)) {
            if (&tip == &_hoverTip) {
                // The popped target stays quiet until the pointer leaves.
                _poppedCell = tip.cell;
                _poppedButton = tip.button;
            }
            FadeOutTooltip(tip);
        }
    } else if (tip.phase == TooltipPhase::FadeOut && fadeDone) {
        HideTooltipNow(tip);
    }
}

void WinishPanel::TooltipTick(ULONGLONG now) {
    if (_armed && now >= _armed->showAt &&
        now - _lastMoveAt >= static_cast<ULONGLONG>(M::c_TooltipStillMs)) {
        ArmedTarget armed = *_armed;
        _armed.reset();
        bool popped = (armed.cell.IsValid() && armed.cell == _poppedCell) ||
                      (armed.button >= 0 && armed.button == _poppedButton);
        if (!popped) {
            std::wstring text = HoverTooltipText(armed.cell, armed.button);
            TooltipStyle style = TooltipStyleFor(armed.button);
            float width =
                WinishTooltip::VisibleWidth(style.format, text, _layout.scale);
            POINT topLeft =
                HoverTooltipTopLeft(width, style.height * _layout.scale);
            ShowTooltip(_hoverTip, armed.cell, armed.button, std::move(text),
                        topLeft);
        }
    }
    for (TooltipState *tip : Tooltips()) {
        AdvanceTooltip(*tip, now);
    }
    ReviewTooltipTimer();
}

void WinishPanel::ArmTooltipTimer() {
    if (!_tooltipTimer && _window != nullptr) {
        SetTimer(_window, c_TimerTooltip, 16, nullptr);
        _tooltipTimer = true;
    }
}

void WinishPanel::ReviewTooltipTimer() {
    auto busy = [](const TooltipState *tip) {
        return tip->phase == TooltipPhase::FadeIn ||
               tip->phase == TooltipPhase::FadeOut ||
               (tip->phase == TooltipPhase::Shown && tip->autoPop);
    };
    std::array<TooltipState *, 3> tips = Tooltips();
    if (_tooltipTimer && !_armed &&
        std::none_of(tips.begin(), tips.end(), busy) && _window != nullptr) {
        KillTimer(_window, c_TimerTooltip);
        _tooltipTimer = false;
    }
}

void WinishPanel::RetargetHoverTooltip(PanelCell cell, int button,
                                       D2D1_POINT_2F point) {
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
    bool onShownTarget = shown && tipCell == _hoverTip.cell &&
                         tipButton == _hoverTip.button;
    // A cell's tooltip lingers over the cell's own padding, so a pointer on
    // its way to the next cell still finds one up; it goes when another item
    // (with a tooltip or not) is entered or the pointer moves anywhere else:
    // the footer, an empty slot, out of the panel. A button's tooltip goes
    // as soon as the pointer leaves the button.
    bool overItem = cell.IsValid() || button >= 0;
    bool lingers = !overItem && _hoverTip.cell.IsValid() &&
                   WithinCellPadding(_hoverTip.cell, point);
    if (shown && !onShownTarget && !lingers) {
        FadeOutTooltip(_hoverTip);
    }
    if (!haveTarget || onShownTarget) {
        _armed.reset();
        ReviewTooltipTimer();
        return;
    }
    // A move within the armed target does not restart the delay.
    if (_armed && _armed->cell == tipCell && _armed->button == tipButton) {
        return;
    }
    // A fading tooltip still counts as up.
    float delay = _hoverTip.phase != TooltipPhase::Idle
                      ? M::c_TooltipReshowDelayMs
                      : M::c_TooltipHoverDelayMs;
    _armed = ArmedTarget{tipCell, tipButton,
                         GetTickCount64() + static_cast<ULONGLONG>(delay)};
    ArmTooltipTimer();
}

std::wstring WinishPanel::HoverTooltipText(PanelCell cell,
                                           int button) const {
    if (cell.IsValid()) {
        return _snapshot.columns[cell.column].rows[cell.row].annotation;
    }
    switch (button) {
    case 0:
        return LoadResourceString(IDS_TOOLTIP_PREVIOUS_PAGE);
    case 1:
        return LoadResourceString(IDS_TOOLTIP_NEXT_PAGE);
    case 2:
        return LoadResourceString(_snapshot.expanded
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
    float height = M::c_CellTooltipHeight * scale;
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

// Hover tooltips, over a cell or a footer button alike, follow the pointer
// tooltip-style: the flyout's left edge sits at the cursor position captured
// at fire time (the countdown guarantees the cursor is at rest on the
// target) and its top a fixed gap below it.
POINT WinishPanel::HoverTooltipTopLeft(float width, float height) const {
    POINT cursor = {};
    GetCursorPos(&cursor);
    float gap = M::c_TooltipCursorGapY * _layout.scale;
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
        TrackLeave(window);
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
        POINT client = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        D2D1_POINT_2F point = self->PanelLocal(client);
        PanelCell cell = self->CellAt(point);
        int button = self->FooterButtonAt(point);
        // Every non-interactive part of the panel doubles as a drag handle:
        // a press there enters the system's move loop, the one a caption
        // press would start. The padding stays client, so hover keeps
        // hearing plain WM_MOUSEMOVE over it.
        if (self->InPanel(point) && !cell.IsValid() && button < 0) {
            POINT screen = client;
            ClientToScreen(window, &screen);
            SendMessageW(window, WM_SYSCOMMAND, SC_MOVE | HTCAPTION,
                         MAKELPARAM(screen.x, screen.y));
            return 0;
        }
        SetCapture(window);
        self->_pressScreen = client;
        ClientToScreen(window, &self->_pressScreen);
        self->_pressMoved = false;
        // A press dismisses the hover tooltip and stops its countdown.
        self->_armed.reset();
        self->FadeOutTooltip(self->_hoverTip);
        self->SetMouseVisuals(self->_hoverCell, self->_hoverButton, cell,
                              button);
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
            self->TooltipTick(GetTickCount64());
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
        self->_armed.reset();
        self->ReviewTooltipTimer();
        return 0;
    case WM_MOVE:
        self->RepositionSelectionTooltip();
        return 0;
    // A drag can land the panel on a monitor whose WM_DPICHANGED was
    // ignored, or whose work area fits a different size; settle the layout
    // where the panel actually ended up, keeping the visible panel's
    // anchored edge at its drop point (keeping the window's top instead
    // would shift a bottom-aligned panel by the reserve slack).
    case WM_EXITSIZEMOVE: {
        RECT visible = self->VisiblePanelRect();
        HMONITOR monitor =
            MonitorFromRect(&visible, MONITOR_DEFAULTTONEAREST);
        UINT dpi = DpiForMonitor(monitor);
        MONITORINFO info = {sizeof(info)};
        if (!GetMonitorInfoW(monitor, &info) ||
            (dpi == self->_formatDpi &&
             EqualRect(&info.rcWork, &self->_layoutWorkArea))) {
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
    // Theme, accent and effects changes -- the system's broadcasts to
    // top-level windows and what the effects watch posts; re-render with
    // freshly resolved colors.
    case WM_SETTINGCHANGE:
        NoteThemeNotification(message, wparam);
        if (lparam != 0 &&
            wcscmp(reinterpret_cast<const wchar_t *>(lparam),
                   L"ImmersiveColorSet") == 0) {
            self->RenderFrame();
            self->RepaintTooltips();
        }
        return 0;
    case WM_DWMCOLORIZATIONCOLORCHANGED:
    case WM_THEMECHANGED:
    case WM_SYSCOLORCHANGE:
    case c_EffectsMessage:
        NoteThemeNotification(message, wparam);
        self->RenderFrame();
        self->RepaintTooltips();
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

} // namespace MacishType::Windows
