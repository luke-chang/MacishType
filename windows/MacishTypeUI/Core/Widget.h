#pragma once

#include <windows.h>

#include <unknwn.h>

#include <UIAutomation.h>
#include <d2d1_1.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "../Platform/Canvas.h"

namespace MacishType::Windows {

class Window;

inline bool Contains(const D2D1_RECT_F &rect, D2D1_POINT_2F point) {
    return point.x >= rect.left && point.x < rect.right &&
           point.y >= rect.top && point.y < rect.bottom;
}

// A node of a window's content: laid out in epx, drawn on a Canvas, and
// answering pointer, keyboard and UI Automation. A window holds one root;
// every other widget hangs off a parent.
class Widget {
public:
    Widget();
    virtual ~Widget();
    Widget(const Widget &) = delete;
    Widget &operator=(const Widget &) = delete;

    template <typename T> T *Add(std::unique_ptr<T> child) {
        T *raw = child.get();
        child->parent = this;
        children.push_back(std::move(child));
        return raw;
    }

    // The window the widget's root is shown in, or none.
    Window *OwnerWindow() const;
    // Repaint, lay out again or animate that window, if any.
    void Invalidate() const;
    void Relayout() const;
    void StartAnimation() const;

    // Lays the widget out with its top-left at (left, top) and the given
    // width; returns the height it takes.
    virtual float Layout(float left, float top, float width);
    // The width a control wants when it sits on the right of a card.
    virtual float DesiredWidth() { return 0; }
    virtual float DesiredHeight() { return 32; }
    virtual void Draw(Canvas &canvas);
    void DrawChildren(Canvas &canvas);
    // The same but for the children scrolled out of view, for a stack that
    // may be long: they neither draw past their bounds nor are drawn shifted.
    void DrawChildrenInView(Canvas &canvas);
    // Draws the child under the offset and the clip this widget declares
    // for it.
    void DrawChild(Canvas &canvas, Widget *child);

    virtual bool HitTestable() const { return false; }
    virtual bool Focusable() const { return false; }
    virtual void Activate() {}
    // A key while the widget has the focus, and whether Alt is held; true
    // when taken.
    virtual bool OnKey(UINT, bool /*alt*/) { return false; }
    // A key the focused widget left, offered to its ancestors in turn.
    virtual bool OnDescendantKey(UINT) { return false; }
    virtual void OnPress(D2D1_POINT_2F) {}
    // The pointer moved over the widget.
    virtual void OnHover(D2D1_POINT_2F) {}
    virtual void OnDrag(D2D1_POINT_2F) {}
    virtual void OnRelease(bool inside) {
        if (inside) {
            Activate();
        }
    }
    virtual bool Draggable() const { return false; }
    // False drops the hover a release leaves, until the pointer moves.
    virtual bool KeepsHoverAfterRelease() const { return true; }
    // The child window that takes the keyboard focus for the widget, such
    // as a text box's edit.
    virtual HWND FocusWindow() const { return nullptr; }
    virtual void OnFocusLost() {}
    // The system cursor at a point in the widget's space; none leaves the
    // arrow.
    virtual LPCWSTR Cursor(D2D1_POINT_2F) const { return nullptr; }
    // A wheel turn, offered from the widget under the pointer up through its
    // ancestors until one takes it.
    virtual bool OnWheel(int) { return false; }
    // The tab group the widget is a stop of, or none. A group takes a single
    // Tab stop: its focused widget, or else the one preferred, or else its
    // first.
    virtual const Widget *TabGroup() const { return nullptr; }
    // The group the up and down arrows move within, among the focusable
    // widgets naming the same one, when the focused widget leaves them; by
    // default its tab group.
    virtual const Widget *ArrowGroup() const { return TabGroup(); }
    virtual bool PreferredTabStop() const { return false; }
    // Tab leaves the widget, a stop of a tab group.
    virtual void OnTabbedAway() {}
    // Scrolls a descendant into view, where the widget scrolls.
    virtual void BringIntoView(const Widget *) {}
    // A notification from the widget's child window.
    virtual void OnChildCommand(WORD) {}
    // A key pressed in the widget's child window; true when taken.
    virtual bool OnChildKey(UINT) { return false; }
    virtual void OnDpiChanged() {}
    virtual void OnThemeChanged() {}
    // Before each frame is drawn, after the layout and the animations, and
    // when the window moves: a widget showing a child window or a popup of
    // its own puts it where the widget now shows.
    virtual void OnPlaced() {}
    // Advances the widget's own animation; true while it still runs.
    virtual bool Animate(float) { return false; }

    // What a root offers its window.
    // Lays the root out over a client area of the size.
    virtual void Arrange(float width, float) { Layout(0, 0, width); }
    // What Tab cycles through; an overlay holding the focus narrows it.
    virtual Widget *FocusScope() { return this; }
    // Whether a press at a point, the primary button's or another's,
    // dismisses an overlay the root shows.
    virtual bool PressDismissesOverlay(D2D1_POINT_2F, bool) const {
        return false;
    }
    // Closes an overlay the root shows; true when one was open.
    virtual bool DismissOverlay() { return false; }

    // False hides the children from hit testing, focus and UI Automation
    // (a collapsed expander).
    virtual bool ChildrenVisible() const { return true; }
    // Whether hit testing, focus and UI Automation reach the child.
    virtual bool ShowsChild(const Widget *) const { return ChildrenVisible(); }
    // Where the child's own space sits in this widget's: its subtree is
    // laid out there and drawn shifted by this much.
    virtual D2D1_POINT_2F ChildOffset(const Widget *) const { return {}; }
    // What of the child shows, in this widget's space; none clips nothing.
    virtual std::optional<D2D1_RECT_F> ChildClip(const Widget *) const {
        return std::nullopt;
    }
    // The topmost widget under a point in this widget's space among its
    // descendants: by default the children last drawn first.
    virtual Widget *HitChildren(D2D1_POINT_2F point);
    // The topmost widget under a point in this widget's space within the
    // child, through the offset and the clip this widget declares for it.
    Widget *HitChild(Widget *child, D2D1_POINT_2F point);
    virtual bool HitSelf(D2D1_POINT_2F point) const {
        return Contains(bounds, point);
    }
    virtual float FocusRadius() const { return 4; }
    virtual D2D1_RECT_F FocusBounds() const { return bounds; }

    // UI Automation. A control type of 0 keeps the widget out of the tree;
    // its exposed descendants take its place.
    virtual CONTROLTYPEID ControlType() const { return 0; }
    virtual bool Supports(PATTERNID) const { return false; }
    virtual ToggleState GetToggleState() const { return ToggleState_Off; }
    virtual void Toggle() {}
    virtual ExpandCollapseState GetExpandState() const {
        return ExpandCollapseState_LeafNode;
    }
    virtual void SetExpanded(bool) {}
    virtual bool IsSelected() const { return false; }
    virtual std::wstring Value() const { return {}; }
    // Shown after the pointer rests on the widget.
    virtual std::wstring TooltipText() const { return {}; }

    bool Hovered() const;
    bool Pressed() const;
    bool Focused() const;
    // False on the widget or any ancestor.
    bool IsEnabled() const;
    // The language of the text the widget is given: its own, else its
    // nearest ancestor's, else empty for the UI's. Text a control brings
    // itself, such as a switch's On and Off, stays in the UI's.
    std::wstring_view Language() const;

    Widget *parent = nullptr;
    std::vector<std::unique_ptr<Widget>> children;
    D2D1_RECT_F bounds{};
    // False grays the widget and its descendants out and takes them out of
    // hit testing and the focus order.
    bool enabled = true;
    // The name UI Automation gives the widget.
    std::wstring name;
    // A locale name, such as an engine's for the text it provides; empty
    // takes the parent's. It picks the font fallback's CJK glyphs.
    std::wstring language;
    // Unique in the process, and never reused.
    int id = 0;

private:
    friend class Window;
    // Set on a root while a window shows it.
    Window *_window = nullptr;
};

Widget *FindWidget(int id);
// The widget under a point in root's own space.
Widget *HitTest(Widget *root, D2D1_POINT_2F point);
// Whether the widget is the ancestor or lies under it.
bool IsWithin(const Widget *widget, const Widget *ancestor);
// Where the widget's space sits in the window: its ancestors' offsets added
// up.
D2D1_POINT_2F OriginOf(const Widget *widget);
// What its ancestors' clips leave of the window to the widget; none when
// nothing clips it.
std::optional<D2D1_RECT_F> ClipOf(const Widget *widget);
// Whether each ancestor shows the branch the widget is on.
bool IsShown(const Widget *widget);
void CollectFocusable(Widget *root, std::vector<Widget *> &out);
// Stacks the widget's children `gap` apart and takes their extent as its
// bounds; returns its height.
float StackChildren(Widget &widget, float left, float top, float width,
                    float gap);
// Moves value toward target by step, as an Animate does; true while it has
// not arrived.
bool Approach(float &value, float target, float step);
void ForEachWidget(Widget *root, const std::function<void(Widget *)> &visit);

// The widgets of type T under root, root included, in tree order.
template <typename T> std::vector<T *> FindAll(Widget *root) {
    std::vector<T *> found;
    ForEachWidget(root, [&](Widget *widget) {
        if (auto *match = dynamic_cast<T *>(widget)) {
            found.push_back(match);
        }
    });
    return found;
}

// The first of them the test accepts.
template <typename T, typename Test>
T *FindFirst(Widget *root, const Test &accept) {
    for (T *match : FindAll<T>(root)) {
        if (accept(match)) {
            return match;
        }
    }
    return nullptr;
}

} // namespace MacishType::Windows
