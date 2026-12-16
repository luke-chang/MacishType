#pragma once

#include <windows.h>

#include <unknwn.h>

#include <d2d1_1.h>
#include <dwrite.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Composition.h>

#include "../../MacishTypeUI/Platform/D2DDevices.h"
#include "../../MacishTypeUI/Platform/UICompositor.h"
#include "../../MacishTypeUI/Platform/UIEffects.h"
#include "../../MacishTypeUI/Platform/WindowComposition.h"
#include "../ThemeMode.h"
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
// How far the panel keeps in from the work area's edge on the taskbar's
// side and from either end along the taskbar; a panel cut down to fit the
// work area keeps it from the far side too.
inline constexpr float c_CornerInset = 13.0f;
} // namespace FlyoutMetrics

// The screen edge the taskbar is on, which a flyout slides in from.
enum class DockEdge { Left, Top, Right, Bottom };

inline bool IsHorizontal(DockEdge edge) {
    return edge == DockEdge::Top || edge == DockEdge::Bottom;
}

// Where a flyout goes on its monitor, in screen pixels: the edge it slides in
// from, the work area with the taskbar's side drawn in to wherever the
// taskbar is right now (auto-hidden, it keeps only a sliver on screen, which
// the work area does not count), and the point along that edge the tray
// centers on.
struct FlyoutDock {
    DockEdge edge = DockEdge::Bottom;
    RECT bounds = {};
    // Only its coordinate along the taskbar counts.
    POINT tray = {};
};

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

    // Re-reads the theme and swaps the material in or out. Called before
    // every show as well as on every change signal, since either the theme or
    // the user's transparency setting can have moved in between.
    void RefreshMaterial(ThemeMode mode);
    // Adopts a DPI; a change reaches the subclass through OnScaleChanged, so
    // whatever baked the old scale is rebuilt.
    void SetDpi(UINT dpi);
    // Lays the panel out against the dock and DPI of the monitor that holds
    // `anchor`, and moves the window where Layout puts it: before every show.
    // While the flyout stays up, the base lays it out again against the same
    // anchor whenever the desktop changes under it.
    void Reposition(POINT anchor);
    // Puts the window at the top of the topmost band, showing it if asked.
    void Raise(bool show);
    // Frames a panel of this logical size against the dock -- the shadow
    // margin on three sides and, on the taskbar's, only the corner inset out
    // to the taskbar, so the panel can slide out from behind it, clipped by
    // the window edge -- centered on `center` along the dock's edge and held
    // the inset clear of both ends. Returns where the window's top-left goes
    // on screen.
    POINT PlacePanel(const FlyoutDock &dock, float panelWidth,
                     float panelHeight, POINT center);
    // The largest logical panel PlacePanel can keep the inset clear of every
    // edge of the dock's work area.
    D2D1_SIZE_F MaxPanelSize(const FlyoutDock &dock) const;
    // The panel's rectangle in window coordinates, device pixels, `offset`
    // along the way out toward the taskbar from where it rests.
    D2D1_RECT_F SlidRect(float offset) const;
    // How far along the way out the panel is wholly past the window edge.
    float SlideDistance() const { return _frame.slideDistance; }
    // Paints the whole frame and presents it. A failure drops the swap chain,
    // and the thread's device when that is what went; the next call makes
    // them again under the same composition tree.
    bool Render();
    // Repaints now and keeps ticking for whatever animates.
    void Invalidate();
    void StartTicking();
    // Gives up the capture a press took, if it is still held.
    void ReleaseMouse();
    // The panel with its rounded corners.
    D2D1_ROUNDED_RECT PanelShape() const;
    // The panel's fill inside `clip`: the tint over the material, or the flat
    // token when there is none.
    void PaintFill(const D2D1_ROUNDED_RECT &panel, const D2D1_RECT_F &clip,
                   UINT32 flat, float tintLevel, float tintOpacity);

    // Cuts what is drawn until the pop by the panel's rounded shape: for
    // content that scrolls through the corners.
    void PushPanelClip();
    void PopPanelClip() { Context()->PopLayer(); }

    // The palette RefreshMaterial resolves, read afresh on every call.
    virtual ResolvedFlyoutTheme ThemeFor(ThemeMode mode) const = 0;
    // Lays the panel out for the dock at the current scale, through
    // PlacePanel; returns where the window's top-left goes on screen.
    virtual POINT Layout(const FlyoutDock &dock) = 0;
    // The panel's rectangle in window coordinates, device pixels.
    virtual D2D1_RECT_F PanelRect() const = 0;
    // The fills, then the content over them, both inside the frame Render set
    // up; the shadow goes under the fills and the border between the two.
    virtual void DrawFill(const D2D1_ROUNDED_RECT &panel) = 0;
    virtual void DrawContent() = 0;
    // Brings the subclass's animations up to now, on every tick; true while
    // one still runs or is yet to come. `repaint`, false to begin with, says
    // whether anything moved.
    virtual bool Advance(bool *repaint) = 0;
    // The mouse, in window coordinates. A press that landed on something
    // captures it.
    virtual void OnMouseMove(POINT point) = 0;
    virtual void OnMouseLeave() = 0;
    virtual void OnButtonDown(POINT point) = 0;
    virtual void OnButtonUp(POINT point) = 0;
    // The capture is gone, taken away or given up. OnButtonUp gives it up
    // only after it has dealt with the press, so one still standing here will
    // get no release.
    virtual void OnCaptureLost() = 0;
    virtual void OnWheel(int delta) = 0;
    virtual void OnScaleChanged() {}
    // A window was made for the flyout, the first one or a replacement:
    // whatever the subclass hangs off the handle is made again here. False
    // gives the flyout up.
    virtual bool OnWindowCreated() { return true; }
    // The theme or the material changed under a showing window; the material
    // has already been rebuilt, and a Render follows the hook.
    virtual void OnThemeChanged() {}
    // The desktop changed under a showing window: a monitor, a resolution, a
    // work area. The panel has been laid out again; a Raise and a Render
    // follow the hook.
    virtual void OnDisplayChanged() {}
    // Messages the base does not take; the default is DefWindowProc.
    virtual LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);

    // Message ids from here up are the subclass's, and so are timer ids.
    static constexpr UINT c_FirstSubclassMessage = WM_APP + 16;
    static constexpr UINT_PTR c_FirstSubclassTimer = 16;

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
    void ReleaseWindow();
    void ReleaseDevices();
    bool CreateComposition(HWND window, Composition &composition);
    // Reposition's work; `fresh` takes a new dock rather than the one the
    // open flyout was laid out against.
    void PlaceWindow(POINT anchor, bool fresh);
    // A desktop change under a showing window.
    void OnDesktopChanged();
    void Tick();
    void StopTicking();
    // FlyoutMetrics::c_CornerInset in whole device pixels.
    LONG CornerInset() const;
    void DrawShadow(const D2D1_ROUNDED_RECT &panel);
    void DrawBorder(const D2D1_ROUNDED_RECT &panel);

    // Posted by the effects watch from the system's change callbacks, which
    // run off the UI thread.
    static constexpr UINT c_ThemeMessage = WM_APP + 1;
    static constexpr UINT_PTR c_AnimationTimer = 1;

    // Device pixels: where the panel rests in its window and how large it
    // is, and the way out -- a unit step toward the taskbar, and how far
    // along it the panel is wholly past the window edge.
    struct Frame {
        D2D1_POINT_2F panelOrigin = {};
        D2D1_SIZE_F panelSize = {};
        D2D1_POINT_2F slideAxis = {0.0f, 1.0f};
        float slideDistance = 0.0f;
    };

    HWND _window = nullptr;
    UINT _dpi = 96;
    float _scale = 1.0f;
    SIZE _windowSize = {};
    Frame _frame;
    // What the open flyout was laid out against: the anchor it was shown
    // for, its dock, and the work area the dock was taken from.
    POINT _anchor = {};
    FlyoutDock _dock;
    RECT _dockWork = {};
    ThemeMode _themeMode = ThemeMode::Auto;
    ResolvedFlyoutTheme _theme = {};
    bool _acrylic = false;
    bool _creationFailed = false;
    // Moving the window can bring a DPI change straight back into Reposition.
    bool _repositioning = false;
    bool _ticking = false;
    bool _mouseTracked = false;

    Composition _composition;
    EffectsWatch _effects;
};

} // namespace MacishType::Windows
