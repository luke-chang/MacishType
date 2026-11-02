#pragma once

#include <windows.h>

#include <unknwn.h>

#include <UIAutomation.h>
#include <dwmapi.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <optional>
#include <vector>

#include "Surface.h"
#include "Widget.h"

namespace MacishType::Windows {

// The popup a window has open, if any: it closes on what closes popups and
// takes keys first.
class PopupHost {
public:
    virtual ~PopupHost() = default;
    virtual bool IsOpen() const = 0;
    virtual void Close() = 0;
    virtual bool Key(UINT key) = 0;
    // The widget the open popup hangs off; the popup draws its focus.
    virtual Widget *Anchor() const = 0;
    virtual HWND Hwnd() const = 0;
    // The owner moved; what follows it follows.
    virtual void OwnerMoved() = 0;
};

// What shows a widget's tooltip over the window.
class TooltipHost {
public:
    virtual ~TooltipHost() = default;
    virtual void Show(Widget *target) = 0;
    virtual void Hide() = 0;
};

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

    // Creates the window, hidden.
    bool Create(const wchar_t *className, const wchar_t *title, HICON icon,
                HICON smallIcon);
    // Sizes the window in epx at its DPI.
    void SetSize(SIZE size);
    // Shows the window with a frame drawn.
    void Show(int command);
    HWND Hwnd() const { return _hwnd; }
    UINT Dpi() const { return _dpi; }
    float Scale() const { return static_cast<float>(_dpi) / 96.0f; }
    float ClientWidth() const;
    float ClientHeight() const;
    bool Active() const { return _active; }

    Widget *Root() const { return _root.get(); }
    void SetRoot(std::unique_ptr<Widget> root);

    Widget *HoveredWidget() const { return _hovered; }
    Widget *PressedWidget() const { return _pressed; }
    Widget *FocusedWidget() const { return _focused; }
    // Whether the focus shows its ring: it last moved by keyboard.
    bool FocusVisible() const { return _focusVisible; }
    void SetFocusWidget(Widget *widget, bool keyboard);
    // The child window of the widget took the keyboard focus.
    void ChildFocused(Widget *widget);
    void MoveFocus(int direction);
    // Asks the widget's ancestors to scroll it into view.
    void ScrollIntoView(Widget *widget);
    // Drops the hover off what lies under the widget.
    void Unhover(const Widget *scope);
    // The focused widget when it lies under `scope` and its ring is the
    // window's to draw: the focus moved by keyboard, and neither its own
    // child window nor an open popup shows it.
    Widget *FocusRingTarget(const Widget *scope) const;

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

    PopupHost *popups = nullptr;
    TooltipHost *tooltips = nullptr;
    bool PopupOpen() const { return popups != nullptr && popups->IsOpen(); }
    void ClosePopup();
    void CancelTooltip();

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
    virtual bool DarkFrame() const { return false; }
    virtual DWM_SYSTEMBACKDROP_TYPE Backdrop() const {
        return DWMSBT_MAINWINDOW;
    }
    // Whether the window draws its caption buttons itself, as under high
    // contrast; it then hit-tests them over its title bar's right end.
    virtual bool DrawsCaptionButtons() const { return false; }
    virtual void OnDpiChanged() {}
    // The system colors or the app mode changed.
    virtual void OnThemeChanged() {}
    virtual void OnFramePainted() {}
    virtual void OnDestroyed() {}

    // In epx.
    float titleBarHeight = 29;
    float captionButtonWidth = 46;
    SIZE minimumSize{640, 420};

private:
    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wParam,
                                 LPARAM lParam);
    LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam);
    void ApplyFrame();
    void RenderNow();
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
    bool DismissPopupFor(const MSG &message);
    bool DismissOverlayFor(const MSG &message);
    // The widget whose child window this is.
    Widget *ChildOwner(HWND child) const;
    int ResizeBorder() const;

    HWND _hwnd = nullptr;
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
    IRawElementProviderSimple *_automationRoot = nullptr;
};

// Moves the focus to the item before or after the current one for the up
// and down arrows; true when the key is one of them.
template <typename T>
bool FocusNeighbor(const std::vector<T *> &items, const Widget *current,
                   UINT key) {
    if (key != VK_UP && key != VK_DOWN) {
        return false;
    }
    auto at = std::find(items.begin(), items.end(), current);
    Window *window = current->OwnerWindow();
    if (at == items.end() || window == nullptr) {
        return false;
    }
    if (key == VK_UP && at != items.begin()) {
        window->SetFocusWidget(*(at - 1), true);
    } else if (key == VK_DOWN && at + 1 != items.end()) {
        window->SetFocusWidget(*(at + 1), true);
    }
    return true;
}

} // namespace MacishType::Windows
