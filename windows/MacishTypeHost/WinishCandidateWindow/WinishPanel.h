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

// What a click landed on; the loop thread owns the interpretation.
enum class PanelClick {
    Candidate,
    PagePrevious,
    PageNext,
    ToggleExpand,
};

// UI-thread half: a TOPMOST, never-activated, non-redirected popup
// composed through DirectComposition and rendered with D2D/DirectWrite.
// Stateless beyond the latest snapshot — hit-tests report what was hit
// plus the snapshot's generation back to the loop thread.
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
        int fontSize = 14;  // logical tier: 14/18/20
        int pageCount = 1;  // drives the page dots and footer enablement
        int activePage = 0;
        ThemeMode themeMode = ThemeMode::Auto;
    };
    using ClickSink = std::function<void(PanelClick kind, int pageIndex,
                                         uint64_t generation)>;

    explicit WinishPanel(ClickSink onClick);
    ~WinishPanel();
    WinishPanel(const WinishPanel &) = delete;
    WinishPanel &operator=(const WinishPanel &) = delete;

    // Lays out, renders, positions, and shows the panel for the snapshot.
    void Show(Snapshot snapshot);
    void Hide();

private:
    struct Layout {
        float scale = 1.0f;      // DPI scale of the anchor monitor
        float rowHeight = 0.0f;  // physical
        float columnWidth = 0.0f;
        float panelWidth = 0.0f;
        float panelHeight = 0.0f;
        D2D1_POINT_2F panelOrigin = {}; // within the window (shadow margin)
        SIZE windowSize = {};
    };

    void EnsureWindow();
    bool EnsureDeviceResources();
    void ReleaseDeviceResources();
    bool EnsureTextFormats(int fontSize, UINT dpi);
    Layout ComputeLayout(UINT dpi, const RECT &workArea);
    RECT PositionPanel(const Layout &layout, const RECT &workArea) const;
    void Draw(const Layout &layout, const ThemeColors &theme);
    void DrawShadow(const Layout &layout, const ThemeColors &theme);
    // Which footer button a panel-local point hits, or -1 (0=prev,
    // 1=next, 2=expand). Points outside the footer are also -1.
    int FooterButtonAt(float x, float y) const;
    bool InFooter(float y) const;
    void HandleClick(POINT client);
    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);

    ClickSink _onClick;
    HWND _window = nullptr;
    Snapshot _snapshot;
    Layout _layout;

    Microsoft::WRL::ComPtr<ID3D11Device> _d3dDevice;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> _swapChain;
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
