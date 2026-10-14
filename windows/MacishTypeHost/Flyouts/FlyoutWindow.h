#pragma once

#include <windows.h>

#include <unknwn.h>

#include <d2d1_1.h>
#include <dwrite.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Composition.h>

#include "../D2DDevices.h"
#include "../ThemeMode.h"
#include "../UICompositor.h"
#include "../UIEffects.h"
#include "../WindowComposition.h"
#include "FlyoutTheme.h"

namespace MacishType::Windows {

namespace FlyoutMetrics {
// Logical, scaled by DPI at draw time.
inline constexpr float c_CornerRadius = 8.0f;
// Room around the panel for the self-drawn shadow.
inline constexpr float c_ShadowMargin = 24.0f;
inline constexpr float c_ShadowBlur = 6.0f;
inline constexpr float c_ShadowOffsetY = 6.0f;
inline constexpr float c_ShadowOpacity = 0.22f;
// How far the panel keeps in from the work area's edges: the bottom and
// the right for the switcher's corner, the bottom and both sides for the
// menu.
inline constexpr float c_CornerInset = 13.0f;
} // namespace FlyoutMetrics

// UI-thread base of every flyout: a never-activated, non-redirected popup
// composed through WinRT -- the material under a swap chain the D2D pass
// paints into -- along with the theme, the signals that rebuild the
// material, the self-drawn shadow (a NOREDIRECTIONBITMAP popup gets none from
// DWM) and the border. Where the panel sits inside the window, how it moves
// and what it shows are the subclass's.
class FlyoutWindow {
public:
    virtual ~FlyoutWindow();
    FlyoutWindow(const FlyoutWindow &) = delete;
    FlyoutWindow &operator=(const FlyoutWindow &) = delete;

protected:
    FlyoutWindow() = default;

    // Makes the window before the first show, and again once only a new one
    // can bring the material back; false means no flyout at all. Called
    // before every show.
    bool EnsureWindow();
    HWND Window() const { return _window; }
    float Scale() const { return _scale; }
    const FlyoutTheme &Theme() const { return _theme.colors; }
    const D2D1_COLOR_F &Accent() const { return _theme.accent; }
    bool Acrylic() const { return _acrylic; }
    ID2D1DeviceContext *Context() const { return UIDevices().context.Get(); }
    IDWriteFactory *DWrite() const { return UIDevices().dwrite.Get(); }
    SIZE WindowSize() const { return _windowSize; }

    // Re-reads the theme and swaps the material in or out. Called before
    // every show as well as on every change signal, since either the theme or
    // the user's transparency setting can have moved in between.
    void RefreshMaterial(ThemeMode mode);
    // Adopts a DPI; a change reaches the subclass through OnScaleChanged, so
    // whatever baked the old scale is rebuilt.
    void SetDpi(UINT dpi);
    // Lays the panel out against the work area and DPI of the monitor that
    // holds `anchor`, and moves the window where Layout puts it: before every
    // show, and again whenever the desktop changes under an open flyout.
    void Reposition(POINT anchor);
    // Puts the window at the top of the topmost band, showing it if asked.
    void Raise(bool show);
    // Device pixels: where the panel rests in its window, and the margin and
    // inset the window was sized with.
    struct Frame {
        D2D1_POINT_2F panelOrigin;
        LONG margin;
        LONG inset;
    };
    // Sizes the window around a panel of this logical size -- the shadow
    // margin to the left, to the right and above, and the corner inset below
    // down to the taskbar, so the panel can slide out from behind it, clipped
    // by the window edge.
    Frame FrameAround(float panelWidth, float panelHeight);
    // Paints the whole frame and presents it. A failure drops the swap chain,
    // and the thread's device when that is what went; the next call makes
    // them again under the same composition tree.
    bool Render();
    // The panel's fill inside `clip`: the tint over the material, or the flat
    // token when there is none.
    void PaintFill(const D2D1_ROUNDED_RECT &panel, const D2D1_RECT_F &clip,
                   UINT32 flat, float tintLevel, float tintOpacity);

    // The palette RefreshMaterial resolves, read afresh on every call.
    virtual ResolvedFlyoutTheme ThemeFor(ThemeMode mode) const = 0;
    // Lays the panel out for the work area at the current scale, framing it
    // with FrameAround; returns where the window's top-left goes on screen.
    virtual POINT Layout(const RECT &work) = 0;
    // The panel's rectangle in window coordinates, device pixels.
    virtual D2D1_RECT_F PanelRect() const = 0;
    // The fills, then the content over them, both inside the frame Render set
    // up; the shadow goes under the fills and the border between the two.
    virtual void DrawFill(const D2D1_ROUNDED_RECT &panel) = 0;
    virtual void DrawContent() = 0;
    virtual void OnScaleChanged() {}
    // A window was made for the flyout, the first one or a replacement:
    // whatever the subclass hangs off the handle is made again here. False
    // gives the flyout up.
    virtual bool OnWindowCreated() { return true; }
    // The theme or the material changed under a showing window; the material
    // has already been rebuilt, and a Render follows the hook.
    virtual void OnThemeChanged() {}
    // The desktop changed under a showing window: a monitor, a resolution, a
    // work area. A Render follows the hook.
    virtual void OnDisplayChanged() {}
    // Messages the base does not take; the default is DefWindowProc.
    virtual LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);

    // Message ids from here up are the subclass's.
    static constexpr UINT c_FirstSubclassMessage = WM_APP + 16;

private:
    struct Composition {
        WindowComposition window;
        winrt::Windows::UI::Composition::SpriteVisual backdrop{nullptr};
        winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry
            clip{nullptr};
    };

    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);
    bool Create();
    bool NeedsNewWindow() const;
    // Whether a window composed now gets a working host backdrop.
    bool BackdropReady() const;
    void ReleaseWindow();
    void ReleaseDevices();
    bool CreateComposition(HWND window, Composition &composition);
    void DrawShadow(const D2D1_ROUNDED_RECT &panel);
    void DrawBorder(const D2D1_ROUNDED_RECT &panel);

    // Posted by the effects watch from the system's change callbacks, which
    // run off the UI thread.
    static constexpr UINT c_ThemeMessage = WM_APP + 1;

    HWND _window = nullptr;
    UINT _dpi = 96;
    float _scale = 1.0f;
    SIZE _windowSize = {};
    ThemeMode _themeMode = ThemeMode::Auto;
    ResolvedFlyoutTheme _theme = {};
    bool _acrylic = false;
    bool _bornWithBackdrop = false;
    bool _creationFailed = false;
    // Moving the window can bring a DPI change straight back into Reposition.
    bool _repositioning = false;

    Composition _composition;
    EffectsWatch _effects;
};

} // namespace MacishType::Windows
