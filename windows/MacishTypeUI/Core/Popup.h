#pragma once

#include <windows.h>

#include <unknwn.h>

#include <winrt/Windows.UI.Composition.h>

#include <chrono>

#include "../Platform/Material.h"
#include "../Platform/UIEffects.h"
#include "Surface.h"

namespace MacishType::Windows {

class Widget;
class Window;

// A window that pops up over another without taking activation: owned by
// it, not topmost, and composed over the host backdrop, with its panel in
// the middle of room left around it for a shadow the pointer goes through.
// A window made while the backdrop was not ready is made again before it
// next shows. Opened, it is its owner's popup: it takes the keys first and
// closes on a press anywhere else, until it closes.
class Popup {
public:
    virtual ~Popup();
    Popup(const Popup &) = delete;
    Popup &operator=(const Popup &) = delete;

    HWND Hwnd() const { return _hwnd; }
    // Whether it is its owner's popup.
    bool IsOpen() const;
    // Hides it. Kinds that hold more let it go first.
    virtual void Close();
    // A key while it is its owner's popup; true when taken.
    virtual bool OnKey(UINT, bool /*alt*/) { return false; }
    // The wheel with the pointer over it.
    virtual void OnWheel(int /*delta*/) {}
    // The widget it opened from, if any; it draws that widget's focus.
    Widget *Anchor() const;

protected:
    // `margin` is the room around the panel and `radius` its corners', in
    // epx.
    Popup(const wchar_t *className, float margin, float radius);

    // Makes the window over `owner` unless it has one there that is fit to
    // show; false when it has none.
    bool Prepare(Window &owner);
    // The widget it opens from, by id; 0 for none.
    void SetAnchor(int widgetId) { _anchorId = widgetId; }
    // The window was made.
    virtual void OnCreated() {}
    Window *Owner() const { return _owner; }
    // The owner's, which the popup is sized, laid out and drawn at, even on a
    // monitor of another.
    UINT Dpi() const;
    float Scale() const;
    // The panel in the window, in epx.
    D2D1_RECT_F Panel() const;
    // The panel's corner radius, in epx.
    float Radius() const { return _radius; }
    // The window's size in epx.
    D2D1_SIZE_F Extent() const;
    // The work area of the owner's monitor, in pixels.
    RECT WorkArea() const;
    // Sizes the panel and puts the window around it, the panel's top-left
    // on the screen pixel; `flags` are SetWindowPos's.
    void Place(float panelLeft, float panelTop, D2D1_SIZE_F panel, UINT flags);
    // Lays the backing under the panel.
    void PlaceBacking();
    void Render();
    // Places the panel at the screen pixel, moved onto the work area (only
    // across with `acrossOnly`), its top-left if it is the larger, then lays
    // its backing and draws it.
    void PlaceOnWorkArea(float panelLeft, float panelTop, D2D1_SIZE_F panel,
                         bool acrossOnly = false);
    // Shows it as its owner's popup, closing the one open before.
    void Open();
    winrt::Windows::UI::Composition::ContainerVisual Root() const;
    void FadeIn(std::chrono::milliseconds duration);
    // Moves the window's layers from `distance` pixels below where they rest
    // back to it.
    void SlideIn(float distance, std::chrono::milliseconds duration);
    // Stops what FadeIn and SlideIn started, where they rest.
    void StopReveal();

    // The pointer on the panel's parts, rows or buttons by index, -1 for
    // none: the part under it shows hovered, and a press holds its part,
    // with no other part reacting, until the button comes up.
    virtual int PartAt(D2D1_POINT_2F) const { return -1; }
    virtual bool CanPress(int) const { return true; }
    virtual void OnPartPressed(int) {}
    // The press came up on the part it went down on.
    virtual void OnPartClicked(int) {}
    // A press ended, by the button, a lost capture or the popup closing.
    virtual void OnPressEnded() {}
    int HoveredPart() const { return _hoveredPart; }
    // The part held down, while the pointer is over it.
    int PressedPart() const {
        return _pressedPart == _hoveredPart ? _pressedPart : -1;
    }
    // The keyboard put the hover where it is, and it shows the focus ring
    // there until the pointer moves over the popup.
    bool KeyboardHover() const { return _keyboardHover; }
    void SetHover(int part, bool keyboard) {
        _hoveredPart = part;
        _keyboardHover = keyboard;
    }

    virtual void Draw(Canvas &canvas) = 0;
    virtual MaterialBacking Backing() const = 0;
    // The window's messages; the default takes no activation, lets the
    // pointer through the room around the panel's outline, 1 outside it,
    // and tracks it over the parts.
    virtual LRESULT OnMessage(UINT message, WPARAM wParam, LPARAM lParam);

private:
    static LRESULT CALLBACK Proc(HWND hwnd, UINT message, WPARAM wParam,
                                 LPARAM lParam);
    void ApplyBacking();
    // A client point of the popup's in epx.
    D2D1_POINT_2F ToEpx(POINT point) const;
    D2D1_POINT_2F ToEpx(LPARAM lParam) const;
    void OnPointer(UINT message, LPARAM lParam);
    // Ends a press and drops the hover, without drawing.
    void ResetPointer();

    const wchar_t *_className;
    float _margin;
    float _radius;
    Window *_owner = nullptr;
    int _anchorId = 0;
    HWND _hwnd = nullptr;
    Surface _surface;
    winrt::Windows::UI::Composition::SpriteVisual _material{nullptr};
    winrt::Windows::UI::Composition::CompositionRoundedRectangleGeometry _shape{
        nullptr};
    EffectsWatch _effects;
    D2D1_SIZE_F _panel{};
    int _hoveredPart = -1;
    int _pressedPart = -1;
    bool _keyboardHover = false;
};

} // namespace MacishType::Windows
