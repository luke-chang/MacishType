#pragma once

#include <windows.h>

#include <unknwn.h>

#include <UIAutomation.h>
#include <dwmapi.h>

#include <chrono>
#include <memory>
#include <optional>
#include <string>

#include "Surface.h"
#include "Widget.h"

namespace MacishType::Windows {

class Popup;

// A top-level window showing a widget tree through the compositor: its own
// frame over the whole client area, pointer and keyboard dispatch, focus and
// Tab, animation and rendering. An app derives from it for its look and its
// own messages. The window posts itself WM_APP + 1 and runs timers 0x7F00
// and 0x7F01; an app's own messages and timers keep clear of them.
class Window {
public:
    Window();
    virtual ~Window();
    Window(const Window &) = delete;
    Window &operator=(const Window &) = delete;

    // Creates the window, hidden, with the executable's icon resource
    // `iconId`.
    bool Create(const wchar_t *className, const wchar_t *title, int iconId);
    // Sizes the window in epx at its DPI.
    void SetSize(SIZE size);
    // Shows the window with a frame drawn.
    void Show(int command);
    HWND Hwnd() const { return _hwnd; }
    const std::wstring &Title() const { return _title; }
    UINT Dpi() const { return _dpi; }
    float Scale() const { return static_cast<float>(_dpi) / 96.0f; }
    // The content area's size in epx: the client area, less what of it a
    // maximized window hangs off the monitor's top. The window's epx
    // coordinates start at its top left.
    float ClientWidth() const;
    float ClientHeight() const;
    // Where the content area starts in the client area, in pixels.
    int ContentTop() const;
    bool Active() const { return _active; }

    Widget *Root() const { return _root.get(); }
    void SetRoot(std::unique_ptr<Widget> root);

    Widget *HoveredWidget() const { return _hovered; }
    Widget *PressedWidget() const { return _pressed; }
    Widget *FocusedWidget() const { return _focused; }
    // Whether the focus shows its ring: it last moved by keyboard.
    bool FocusVisible() const { return _focusVisible; }
    // Not to a widget disabled or hidden.
    void SetFocusWidget(Widget *widget, bool keyboard);
    // The child window of the widget took the keyboard focus.
    void ChildFocused(Widget *widget);
    void MoveFocus(int direction);
    // Asks the widget's ancestors to scroll it into view.
    void ScrollIntoView(Widget *widget);
    // Drops the hover off what lies under the widget.
    void Unhover(const Widget *scope);
    // The widget under a client point in epx.
    Widget *WidgetAt(D2D1_POINT_2F point) const;
    // A client point in the widget's own space.
    D2D1_POINT_2F ToLocal(const Widget *widget, D2D1_POINT_2F point) const;
    // A rect in the widget's space, in the client area's.
    D2D1_RECT_F ToWindow(const Widget *widget, D2D1_RECT_F rect) const;
    RECT ToScreenPixels(const Widget *widget, D2D1_RECT_F rect) const;
    // A client pixel position in epx.
    D2D1_POINT_2F ToEpx(POINT point) const;
    D2D1_POINT_2F ToEpx(LPARAM lParam) const;

    void Invalidate();
    void Relayout();
    void StartAnimation();

    // Whether a popup is open over the window: one at a time, which takes
    // the keys first and closes on a press anywhere else.
    bool PopupOpen() const { return _popup != nullptr; }
    void ClosePopup();
    void CancelTooltip();

    // The title bar's content, the title between `titleLeft` and `titleRight`
    // in epx, which the root draws at its place among the content.
    virtual void DrawTitleBar(Canvas &, float, float) const {}
    // The caption button hovered or held while the window draws them, as a
    // hit-test code.
    LRESULT CaptionHot() const { return _captionHot; }
    LRESULT CaptionHeld() const { return _captionHeld; }

    // The message loop's look at a message before dispatch, by every
    // window in turn; true when one takes it.
    static bool PreTranslateAll(const MSG &message);

    // The window's UI Automation root.
    IRawElementProviderSimple *AutomationRoot();

    // Forgets a widget being destroyed wherever a window holds it.
    static void Forget(const Widget *widget);

protected:
    // Messages the window leaves to the app; true when handled.
    virtual bool OnMessage(UINT, WPARAM, LPARAM, LRESULT &) { return false; }
    virtual void DrawBackground(Canvas &) {}
    // The focus ring around `rect`, in the window's space, with the focused
    // widget's corner radius.
    virtual void DrawFocusRing(Canvas &, D2D1_RECT_F, float) const {}
    virtual bool DarkFrame() const { return false; }
    virtual DWM_SYSTEMBACKDROP_TYPE Backdrop() const { return DWMSBT_AUTO; }
    // Whether the window draws its caption buttons itself, as under high
    // contrast; it then hit-tests them over its title bar's right end.
    virtual bool DrawsCaptionButtons() const { return false; }
    virtual void OnDpiChanged() {}
    // The user came back to the window from another; not its first
    // activation, as it shows.
    virtual void OnReturn() {}
    // The system colors or the app mode changed.
    virtual void OnThemeChanged() {}
    virtual void OnDestroyed() {}
    // Shows the tooltip of the widget the pointer rests on, or hides it.
    virtual void ShowTooltip(Widget *) {}
    virtual void HideTooltip() {}

    // In epx.
    float titleBarHeight = 29;
    float captionButtonWidth = 46;
    SIZE minimumSize{640, 420};

private:
    friend class Popup;

    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wParam,
                                 LPARAM lParam);
    LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam);
    void ApplyFrame();
    // Has the widgets put their child windows and popups where they show.
    void PlaceChildWindows();
    void RenderNow();
    // The stop Tab goes to from the focus, or from where the focus was if
    // its widget can no longer take it; none when there are none.
    Widget *NextStop(int direction) const;
    // Keeps the focus where it can be: a focused widget disabled or hidden
    // hands it to the next stop, as WinUI's does, which is when it returns
    // true; a keyboard focus lost with a widget's own window goes back to
    // the window.
    bool KeepFocusAvailable();
    // The up and down arrows move among the focus's arrow group, stopping
    // at its ends; true when it took the key.
    bool MoveInArrowGroup(UINT key);
    // The focused widget's ring, when the focus moved by keyboard and neither
    // its own child window nor an open popup shows it, clipped to what its
    // ancestors show of it.
    void DrawFocus(Canvas &canvas) const;
    void Tick();
    LRESULT HitTestFrame(LPARAM lParam);
    LRESULT CaptionButtonAt(D2D1_POINT_2F point) const;
    void SetCaptionHot(LRESULT code);
    bool OnCaptionMessage(UINT message, WPARAM wParam);
    void OnPointerMove(LPARAM lParam);
    void OnButtonDown(LPARAM lParam);
    void OnButtonUp(LPARAM lParam);
    void OnWheel(WPARAM wParam, LPARAM lParam);
    void OnSettingChange(UINT message, WPARAM wParam, LPARAM lParam);
    bool PreTranslate(const MSG &message);
    bool HandleKey(const MSG &message);
    bool WheelPopupFor(const MSG &message);
    bool DismissPopupFor(const MSG &message);
    bool DismissOverlayFor(const MSG &message);
    // The widget whose child window this is.
    Widget *ChildOwner(HWND child) const;
    int ResizeBorder() const;

    HWND _hwnd = nullptr;
    std::wstring _title;
    UINT _dpi = 96;
    bool _active = true;
    std::unique_ptr<Widget> _root;
    Surface _surface;
    bool _layoutDirty = true;
    bool _renderQueued = false;
    bool _animating = false;
    std::chrono::steady_clock::time_point _lastTick;

    Widget *_hovered = nullptr;
    Widget *_pressed = nullptr;
    Widget *_focused = nullptr;
    bool _focusVisible = false;
    // The widget a release left unhovered, and where; moves that stay there,
    // as the one Windows sends after a release, leave it off.
    const Widget *_unhovered = nullptr;
    std::optional<LPARAM> _unhoveredAt;
    // The widget whose tooltip is pending or shown.
    int _tooltipTarget = 0;
    LRESULT _captionHot = 0;
    LRESULT _captionHeld = 0;
    Popup *_popup = nullptr;
    IRawElementProviderSimple *_automationRoot = nullptr;
};

} // namespace MacishType::Windows
