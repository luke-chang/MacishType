#pragma once

#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "../../Common/PipeProtocol.h"

#include "WinishTheme.h"
#include "WinishTooltip.h"

namespace MacishType::Windows {

// What the view reports upstream: element clicks and wheel detents.
enum class PanelEvent {
    Candidate,
    PagePrevious,
    PageNext,
    ToggleExpand,
    WheelUp,
    WheelDown,
};

// A cell address: column plus row within that column; {-1, -1} is none.
struct PanelCell {
    int column = -1;
    int row = -1;

    bool IsValid() const { return column >= 0 && row >= 0; }
    bool operator==(const PanelCell &) const = default;
};

// UI-thread half: a never-activated, non-redirected popup composed
// through DirectComposition and rendered with D2D/DirectWrite. It floats
// TOPMOST on its own, or rides an owner window's z-order when given one.
// Owns the mouse visuals; the loop thread sees only events, gated by the
// snapshot's generation.
class WinishPanel {
public:
    struct Row {
        std::wstring label; // index digit; empty on preview columns
        std::wstring text;
        std::wstring annotation; // radical; drawn in collapsed mode only
    };
    struct Column {
        std::vector<Row> rows;
    };
    struct Snapshot {
        bool expanded = false;
        // Shown alone in the list's place when set: one row's text with
        // the row's metrics and no other chrome. Only the anchor, theme,
        // generation, and font size are read alongside it.
        std::wstring message;
        std::wstring prompt;         // panel-level band; empty draws none
        std::vector<Column> columns; // collapsed mode holds one
        int activeColumn = 0;        // labels and indicator live here
        int highlight = -1;          // row within the active column
        int selectedAbsolute = -1;   // selection identity across snapshots
        RECT anchor = {};   // caret rectangle in physical screen pixels
        std::optional<CompositionExtent> composition;
        uint64_t generation = 0;
        int fontSize = 14;
        // Whether the index column keeps its slot. Not the same question
        // as whether a row carries a label: preview columns are unlabeled
        // but still hold the slot to stay aligned with the active column.
        bool indexColumn = true;
        // Dots mirror the display unit: collapsed = pages, expanded =
        // views.
        int dotCount = 1;
        int activeDot = 0;
        bool pagingEnabled = false; // first two footer buttons
        bool expandShown = false;   // third button exists at all
        bool expandEnabled = false; // third button interactive
        ThemeMode themeMode = ThemeMode::Auto;
        // Height slots; zero falls back to the tallest column. A short
        // last page keeps the fullest page's height.
        int rowSlots = 0;
        // Height cap in slots (the page size): the window reserves this
        // many rows, so candidate-count changes never move or resize it.
        int rowSlotsMax = 0;
    };
    // A candidate click reports a view slot: column * rowSlots + row (the
    // stride is the snapshot's rowSlots); collapsed mode's slot equals the
    // row.
    using EventSink = std::function<void(PanelEvent kind, int viewSlot,
                                         uint64_t generation)>;

    explicit WinishPanel(EventSink onEvent, HWND ownerWindow = nullptr);
    ~WinishPanel();
    WinishPanel(const WinishPanel &) = delete;
    WinishPanel &operator=(const WinishPanel &) = delete;

    // Lays out, renders, positions, and shows the panel for the snapshot.
    void Show(Snapshot snapshot);
    // Same candidates at a new anchor; falls back to Show where the drawn
    // frame cannot be kept.
    void Reposition(RECT anchor, std::optional<CompositionExtent> composition);
    void Hide();

private:
    struct Layout {
        float scale = 1.0f; // DPI scale of the panel's monitor
        float rowHeight = 0.0f;
        std::vector<float> columnLeft; // panel-local, one per column
        std::vector<float> columnWidth;
        // Column-local, scaled; both follow the index slot.
        float textStartX = 0.0f;
        float columnMinWidth = 0.0f;
        float panelWidth = 0.0f;
        float panelHeight = 0.0f;
        // Panel-local chrome, derived once so painting and hit-testing
        // share the same numbers.
        float promptHeight = 0.0f; // zero when there is no prompt
        float listTop = 0.0f;
        float listBottom = 0.0f;
        float footerTop = 0.0f;
        float footerCenterY = 0.0f;
        float buttonCenterX[3] = {};
        int rowSlots = 0;
        // Panel top-left within the window; RenderAligned shifts it down
        // the reserve for bottom-anchored placements.
        D2D1_POINT_2F panelOrigin = {};
        SIZE windowSize = {};
    };

    void EnsureWindow();
    bool EnsureDeviceResources();
    void ReleaseDeviceResources();
    bool EnsureTextFormats(int fontSize, UINT dpi);
    void ResetTextFormats();
    bool EnsureSwapChain(SIZE size);
    Layout ComputeLayout(UINT dpi, const RECT &workArea);
    struct Placement {
        // Unrounded visible-panel edges in physical screen pixels: the
        // window rect derives from the anchored edge in one rounding.
        // Rounding a panel edge and the panel origin separately would
        // leak the fractional panel height into the window origin and
        // jitter it across candidate counts.
        float left = 0.0f;
        // Exactly one vertical edge is authoritative — bottom when the
        // placement pins it (flipped above the anchor, or clamped to
        // the work area's bottom).
        float top = 0.0f;
        float bottom = 0.0f;
        bool bottomAnchored = false;
    };
    Placement PositionPanel(const Layout &layout,
                            const RECT &workArea) const;
    // The window's screen origin for a placement: each coordinate is a
    // single rounding of the anchored edge (see Placement).
    POINT WindowOriginFor(const Placement &placement) const;
    // Rebuilds the rendering state at a monitor's DPI and work area and
    // lays the snapshot out; alignment and rendering stay with the caller.
    bool Relayout(UINT dpi, const RECT &workArea);
    // Aligns the panel inside the fixed-height window, presents, and
    // reclips. A present and a window move reach DWM on separate
    // schedules, so the window rect must not depend on the panel's
    // height; the alignment absorbs it instead.
    bool RenderAligned();
    // Clips the window to the panel plus its shadow margins, so the
    // unused reserve neither shows nor swallows clicks (a window region
    // clips and hit-tests across processes).
    void ApplyRegion();
    // Renders and presents the current snapshot.
    bool RenderFrame();
    void Draw(const Layout &layout, const ThemeColors &theme);
    void DrawShadow(const Layout &layout, const ThemeColors &theme);
    void DrawMessage(const Layout &layout, const ThemeColors &theme,
                     ID2D1SolidColorBrush *brush);
    void DrawPrompt(const Layout &layout, const ThemeColors &theme,
                    ID2D1SolidColorBrush *brush);
    void DrawCell(const Layout &layout, const ThemeColors &theme,
                  ID2D1SolidColorBrush *brush, int column, int row);
    void DrawPageDots(const Layout &layout, const ThemeColors &theme,
                      ID2D1SolidColorBrush *brush);
    void DrawFooter(const Layout &layout, const ThemeColors &theme,
                    ID2D1SolidColorBrush *brush);
    bool MakeTrimmedLayout(const std::wstring &text,
                           IDWriteTextFormat *format, float maxWidth,
                           float height,
                           Microsoft::WRL::ComPtr<IDWriteTextLayout> &out);

    D2D1_POINT_2F PanelLocal(POINT client) const;
    // The visible panel's screen rectangle (the window minus reserve and
    // shadow margins): the authority for monitor queries — the full
    // window rect's majority can sit on a monitor the panel is not on.
    RECT VisiblePanelRect() const;
    D2D1_RECT_F CellBox(int column, int row) const; // highlight box
    PanelCell CellAt(D2D1_POINT_2F point) const;
    bool InFooter(float y) const;
    // Which footer button a panel-local point hits, or -1 (order matches
    // Layout::buttonCenterX). A hidden expand button never hits.
    int FooterButtonAt(D2D1_POINT_2F point) const;
    bool ButtonEnabled(int button) const;
    void SetMouseVisuals(PanelCell hover, int hoverButton, PanelCell pressed,
                         int pressedButton);
    void UpdateHoverState(POINT client);
    // Fires the event for the pressed element (cell or footer button).
    void EmitEvent(PanelCell cell, int button);
    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);

    EventSink _onEvent;
    HWND _ownerWindow = nullptr;
    HWND _window = nullptr;
    Snapshot _snapshot;
    Layout _layout;
    // The work area _layout was computed against; the DPI half of that
    // question is _formatDpi, which device loss also clears.
    RECT _layoutWorkArea = {};

    // Mouse visuals live on the UI thread only and never reach the loop.
    // Keyboard-driven snapshots suppress hover until the mouse truly
    // moves (screen coordinates, so a repositioned window cannot fake a
    // move).
    PanelCell _hoverCell;
    PanelCell _pressedCell;
    int _hoverButton = -1;
    int _pressedButton = -1;
    bool _hoverSuppressed = false;
    POINT _lastMouseScreen = {LONG_MIN, LONG_MIN};
    // A press that travels past the system drag threshold releases
    // without firing its element.
    POINT _pressScreen = {};
    bool _pressMoved = false;
    int _wheelAccum = 0; // sub-detent wheel remainder
    // Re-entrancy latch for the WM_DPICHANGED handler.
    bool _inDpiRelayout = false;
    // Vertical alignment of the last placement, reused when a DPI change
    // relayouts without repositioning.
    bool _bottomAnchored = false;
    RECT _lastRegion = {}; // window-local; empty until first applied

    // Page-dot sliding window (UI-thread animation state). The window
    // start scrolls between adjacent targets; everything else snaps.
    int _dotWindowTarget = 0;
    float _dotWindowCurrent = 0.0f;
    float _dotScrollFrom = 0.0f;
    ULONGLONG _dotScrollStartTick = 0;
    bool _dotScrolling = false;

    // Two tooltip flyouts — the original shows a selection-triggered and
    // a hover-triggered one at once. A single timer drives the hover
    // delay, both fades, and the radical tooltip's auto-pop.
    enum class TooltipPhase { Idle, FadeIn, Shown, FadeOut };
    struct TooltipState {
        WinishTooltip flyout;
        TooltipPhase phase = TooltipPhase::Idle;
        float opacity = 0.0f;
        ULONGLONG phaseStart = 0;
        ULONGLONG shownAt = 0; // fade-in start; phaseStart tracks the phase
        bool autoPop = false;
    };
    WinishTooltip::Devices TooltipDevices();
    void ShowTooltip(TooltipState &tip, std::wstring text, POINT topLeft,
                     bool autoPop);
    void FadeOutTooltip(TooltipState &tip);
    void RepositionSelectionTooltip();
    void HideTooltipNow(TooltipState &tip);
    // Renders a tooltip at its current opacity; a failed present is
    // device loss, so the tooltip hides rather than freeze on a stale
    // frame (only Show() rebuilds its swap chain).
    bool RenderTooltip(TooltipState &tip);
    // Drops both tooltips instantly and settles the shared timer.
    void DropTooltips();
    // Repaints tooltips resting in Shown with freshly resolved colors;
    // fading ones repaint themselves on the next 16ms tick.
    void RepaintTooltips();
    void AdvanceTooltip(TooltipState &tip, ULONGLONG now);
    void TooltipTick(ULONGLONG now);
    void ReviewTooltipTimer();
    void RetargetHoverTooltip(PanelCell cell, int button);
    std::wstring HoverTooltipText(PanelCell cell, int button) const;
    POINT SelectionTooltipTopLeft(int column, int row, float width) const;
    POINT HoverCellTooltipTopLeft(float width) const;
    POINT ButtonTooltipTopLeft(int button, float width) const;

    TooltipState _selectionTip;
    PanelCell _selectionTipCell; // which cell the visible one belongs to
    TooltipState _hoverTip;
    PanelCell _hoverTipCell; // target of the visible hover tooltip
    int _hoverTipButton = -1;
    PanelCell _armedCell; // pending 800ms hover target
    int _armedButton = -1;
    ULONGLONG _armedAt = 0;
    bool _hoverArmed = false;
    PanelCell _poppedCell; // auto-popped target stays quiet until it
    int _poppedButton = -1; // changes
    bool _tooltipTimer = false;

    Microsoft::WRL::ComPtr<ID3D11Device> _d3dDevice;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> _swapChain;
    SIZE _swapChainSize = {};
    Microsoft::WRL::ComPtr<ID2D1Factory1> _d2dFactory;
    Microsoft::WRL::ComPtr<ID2D1Device> _d2dDevice;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> _d2dContext;
    Microsoft::WRL::ComPtr<IDCompositionDevice> _dcompDevice;
    Microsoft::WRL::ComPtr<IDCompositionTarget> _dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> _dcompVisual;
    Microsoft::WRL::ComPtr<IDWriteFactory> _dwriteFactory;

    Microsoft::WRL::ComPtr<IDWriteTextFormat> _candidateFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _indexFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _annotationFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _iconArrowFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _iconExpandFormat;
    int _formatFontSize = 0;
    UINT _formatDpi = 0;
};

} // namespace MacishType::Windows
