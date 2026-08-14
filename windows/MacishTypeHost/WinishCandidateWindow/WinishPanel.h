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
#include <string>
#include <vector>

#include "WinishTheme.h"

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

// UI-thread half: a TOPMOST, never-activated, non-redirected popup
// composed through DirectComposition and rendered with D2D/DirectWrite.
// Owns the mouse visuals; the loop thread sees only events, gated by the
// snapshot's generation.
class WinishPanel {
public:
    struct Row {
        std::wstring label; // index digit; empty on preview columns
        std::wstring text;
        std::wstring annotation; // radical column; empty when absent
    };
    struct Snapshot {
        std::vector<Row> rows;
        int highlight = -1; // page-relative
        RECT anchor = {};   // caret rectangle in physical screen pixels
        uint64_t generation = 0;
        int fontSize = 14;
        int pageCount = 1;
        int activePage = 0;
        ThemeMode themeMode = ThemeMode::Auto;
        // Height slots; zero falls back to rows.size(). A short last page
        // keeps the fullest page's height.
        int rowSlots = 0;
    };
    using EventSink = std::function<void(PanelEvent kind, int pageIndex,
                                         uint64_t generation)>;

    explicit WinishPanel(EventSink onEvent);
    ~WinishPanel();
    WinishPanel(const WinishPanel &) = delete;
    WinishPanel &operator=(const WinishPanel &) = delete;

    // Lays out, renders, positions, and shows the panel for the snapshot.
    void Show(Snapshot snapshot);
    void Hide();
    // Poses hover/pressed visuals for the preview harness; real mouse
    // movement takes over afterwards.
    void SetMouseOverride(int hoverRow, int pressedRow);

private:
    struct Layout {
        float scale = 1.0f; // DPI scale of the anchor monitor
        float rowHeight = 0.0f;
        float columnWidth = 0.0f;
        float panelWidth = 0.0f;
        float panelHeight = 0.0f;
        // Panel-local chrome, derived once so painting and hit-testing
        // share the same numbers.
        float columnLeft = 0.0f;
        float listTop = 0.0f;
        float listBottom = 0.0f;
        float footerTop = 0.0f;
        float footerCenterY = 0.0f;
        float buttonCenterX[3] = {};
        int rowSlots = 0;
        D2D1_POINT_2F panelOrigin = {}; // within the window (shadow margin)
        SIZE windowSize = {};
    };
    void EnsureWindow();
    bool EnsureDeviceResources();
    void ReleaseDeviceResources();
    bool EnsureTextFormats(int fontSize, UINT dpi);
    void ResetTextFormats();
    bool EnsureSwapChain(SIZE size);
    Layout ComputeLayout(UINT dpi, const RECT &workArea);
    RECT PositionPanel(const Layout &layout, const RECT &workArea) const;
    // Renders and presents the current snapshot.
    bool RenderFrame();
    void Draw(const Layout &layout, const ThemeColors &theme);
    void DrawShadow(const Layout &layout, const ThemeColors &theme);
    void DrawRow(const Layout &layout, const ThemeColors &theme,
                 ID2D1SolidColorBrush *brush, int index);
    void DrawPageDots(const Layout &layout, const ThemeColors &theme,
                      ID2D1SolidColorBrush *brush);
    void DrawFooter(const Layout &layout, const ThemeColors &theme,
                    ID2D1SolidColorBrush *brush);
    bool MakeTrimmedLayout(const std::wstring &text,
                           IDWriteTextFormat *format, float maxWidth,
                           float height,
                           Microsoft::WRL::ComPtr<IDWriteTextLayout> &out);

    D2D1_POINT_2F PanelLocal(POINT client) const;
    D2D1_RECT_F RowBox(int index) const; // panel-local highlight box
    int RowAt(D2D1_POINT_2F point) const;
    bool InFooter(float y) const;
    // Which footer button a panel-local point hits, or -1 (order matches
    // Layout::buttonCenterX).
    int FooterButtonAt(D2D1_POINT_2F point) const;
    void SetMouseVisuals(int hoverRow, int hoverButton, int pressedRow,
                         int pressedButton);
    void UpdateHoverState(POINT client);
    // Fires the event for the pressed element (row-relative or footer).
    void EmitEvent(int row, int button);
    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);

    EventSink _onEvent;
    HWND _window = nullptr;
    Snapshot _snapshot;
    Layout _layout;

    // Mouse visuals live on the UI thread only and never reach the loop.
    // Keyboard-driven snapshots suppress hover until the mouse truly
    // moves (screen coordinates, so a repositioned window cannot fake a
    // move).
    int _hoverRow = -1;
    int _pressedRow = -1;
    int _hoverButton = -1;
    int _pressedButton = -1;
    bool _hoverSuppressed = false;
    POINT _lastMouseScreen = {LONG_MIN, LONG_MIN};
    // A press that travels past the system drag threshold releases
    // without firing its element.
    POINT _pressScreen = {};
    bool _pressMoved = false;
    int _wheelAccum = 0; // sub-detent wheel remainder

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
