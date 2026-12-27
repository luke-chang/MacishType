#pragma once

#include <windows.h>

#include <d2d1_1.h>
#include <dwrite_2.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../../Common/PipeProtocol.h"
#include "../FontSupplement.h"

#include "../../MacishTypeUI/Platform/D2DDevices.h"
#include "../../MacishTypeUI/Platform/UIEffects.h"
#include "../../MacishTypeUI/Platform/WindowComposition.h"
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
// through WinRT and rendered with D2D/DirectWrite. It floats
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
        // generation, font size, and page size are read alongside it.
        std::wstring message;
        std::wstring prompt;         // panel-level band; empty draws none
        std::vector<Column> columns; // collapsed mode holds one
        int activeColumn = 0;        // labels and indicator live here
        int highlight = -1;          // row within the active column
        int selectedAbsolute = -1;   // selection identity across snapshots
        RECT anchor = {};   // caret rectangle in physical screen pixels
        std::optional<CompositionExtent> composition;
        uint64_t generation = 0;
        // The size asked for; a page too tall for the work area draws at
        // the largest size that fits.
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
        // A different object means the installed fonts changed.
        std::shared_ptr<const FontSupplement> fontSupplement;
        // Height slots; zero falls back to the tallest column. A short
        // last page keeps the fullest page's height.
        int rowSlots = 0;
        // Height cap in slots (the page size): the window reserves this
        // many rows, so candidate-count changes never move or resize it.
        // A message draws at the font size a page of this many rows fits.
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
    bool EnsureTextFormats(int fontSize, UINT dpi);
    void ResetTextFormats();
    void EnsureFontFallback();
    Layout ComputeLayout(UINT dpi, const RECT &workArea, int fontSize);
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
    // Renders and presents the current snapshot, or hides the panel when that
    // fails: with nothing drawn it would go on taking clicks.
    bool RenderFrame();
    // RenderFrame for a panel with a frame up; nothing otherwise.
    void RepaintFrame();
    void Draw(const Layout &layout, const ThemeColors &theme, bool shadows);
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

    D2D1_POINT_2F PanelLocal(POINT client) const;
    // The visible panel's screen rectangle (the window minus reserve and
    // shadow margins): the authority for monitor queries — the full
    // window rect's majority can sit on a monitor the panel is not on.
    RECT VisiblePanelRect() const;
    D2D1_RECT_F CellBox(int column, int row) const; // highlight box
    PanelCell CellAt(D2D1_POINT_2F point) const;
    // Whether a panel-local point is on the visible panel (padding included,
    // shadow margins not).
    bool InPanel(D2D1_POINT_2F point) const;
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
    // question is _formatDpi.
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

    // Tooltip flyouts: a hover-triggered one, and two selection-triggered
    // ones that alternate so a keyboard move crossfades the old selection's
    // tooltip out while the new one fades in. A single timer drives the
    // hover delay, the fade phases and the radical tooltip's auto-pop; the
    // compositor animates the opacity itself.
    enum class TooltipPhase { Idle, FadeIn, Shown, FadeOut };
    struct TooltipState {
        WinishTooltip flyout;
        TooltipPhase phase = TooltipPhase::Idle;
        ULONGLONG phaseStart = 0;
        ULONGLONG shownAt = 0; // fade-in start; phaseStart tracks the phase
        bool autoPop = false;
        PanelCell cell; // what the visible tooltip belongs to
        int button = -1;
    };
    std::array<TooltipState *, 3> Tooltips();
    // Where the compositor's fade of `tip` stands.
    static float TooltipOpacity(const TooltipState &tip, ULONGLONG now);
    // Enters a fade phase toward `target` from the current opacity.
    void StartFade(TooltipState &tip, TooltipPhase phase, float target);
    // A footer button's tooltip is taller, with larger text, than a cell's.
    struct TooltipStyle {
        IDWriteTextFormat *format;
        float height; // logical
    };
    TooltipStyle TooltipStyleFor(int button) const;
    // The visible flyout's width for `text`, no wider than the work area.
    float TooltipWidth(const TooltipStyle &style,
                       const std::wstring &text) const;
    void ShowTooltip(TooltipState &tip, PanelCell cell, int button,
                     std::wstring text, float width, POINT topLeft);
    void FadeOutTooltip(TooltipState &tip);
    void RepositionSelectionTooltip();
    void HideTooltipNow(TooltipState &tip);
    // Drops every tooltip instantly and settles the shared timer.
    void DropTooltips();
    // Repaints every visible tooltip with freshly resolved colors.
    void RepaintTooltips();
    void AdvanceTooltip(TooltipState &tip, ULONGLONG now);
    void TooltipTick(ULONGLONG now);
    void ArmTooltipTimer();
    void ReviewTooltipTimer();
    // `point` is panel-local.
    void RetargetHoverTooltip(PanelCell cell, int button, D2D1_POINT_2F point);
    bool WithinCellPadding(PanelCell cell, D2D1_POINT_2F point) const;
    std::wstring HoverTooltipText(PanelCell cell, int button) const;
    POINT SelectionTooltipTopLeft(int column, int row, float width) const;
    POINT HoverTooltipTopLeft(float width, float height) const;

    TooltipState _selectionTips[2];
    int _selectionCurrent = 0;
    TooltipState &SelectionTip() { return _selectionTips[_selectionCurrent]; }
    TooltipState _hoverTip;
    // A hover target waiting for its tooltip; showAt is the earliest tick
    // it may appear.
    struct ArmedTarget {
        PanelCell cell;
        int button = -1;
        ULONGLONG showAt = 0;
    };
    std::optional<ArmedTarget> _armed;
    ULONGLONG _lastMoveAt = 0; // last real pointer move
    PanelCell _poppedCell; // auto-popped target stays quiet until it
    int _poppedButton = -1; // changes
    bool _tooltipTimer = false;

    ID2D1DeviceContext *Context() const { return UIDevices().context.Get(); }
    IDWriteFactory *DWrite() const { return UIDevices().dwrite.Get(); }
    WindowComposition _composition;
    EffectsWatch _effects;

    // Null when the snapshot brings no supplement: the formats then use the
    // system's own fallback.
    Microsoft::WRL::ComPtr<IDWriteFontFallback> _fontFallback;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _candidateFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _indexFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _annotationFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _captionFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _buttonTooltipFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _iconArrowFormat;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _iconExpandFormat;
    int _formatFontSize = 0;
    UINT _formatDpi = 0;
};

} // namespace MacishType::Windows
