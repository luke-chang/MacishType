#pragma once

#include <windows.h>

#include <unknwn.h>

#include <UIAutomation.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../MacishTypeUI/Platform/Canvas.h"
#include "../MacishTypeUI/Platform/D2DDevices.h"
#include "../MacishTypeUI/Platform/DWriteHelpers.h"

namespace MacishType::Windows {

class NavigationView;
class WindowComposition;

using Microsoft::WRL::ComPtr;

inline bool Contains(const D2D1_RECT_F &rect, D2D1_POINT_2F point) {
    return point.x >= rect.left && point.x < rect.right &&
           point.y >= rect.top && point.y < rect.bottom;
}

// ---------------------------------------------------------------- theme

// The system colors a high contrast theme sets, by the names WinUI's theme
// resources give them.
struct SystemColors {
    D2D1_COLOR_F window;
    D2D1_COLOR_F windowText;
    D2D1_COLOR_F highlight;
    D2D1_COLOR_F highlightText;
    D2D1_COLOR_F hotlight;
    D2D1_COLOR_F grayText;
    D2D1_COLOR_F buttonFace;
    D2D1_COLOR_F buttonText;
    // The window frame's, active and not.
    D2D1_COLOR_F activeCaption;
    D2D1_COLOR_F inactiveCaption;
};

struct Palette {
    D2D1_COLOR_F textPrimary;
    D2D1_COLOR_F textSecondary;
    D2D1_COLOR_F textTertiary;
    D2D1_COLOR_F textDisabled;
    D2D1_COLOR_F cardBackground;
    D2D1_COLOR_F cardBackgroundHover;
    D2D1_COLOR_F cardBackgroundSolid;
    D2D1_COLOR_F cardStroke;
    D2D1_COLOR_F controlFill;
    D2D1_COLOR_F controlFillHover;
    D2D1_COLOR_F controlFillPressed;
    D2D1_COLOR_F controlStroke;
    D2D1_COLOR_F controlStrokeBottom;
    D2D1_COLOR_F controlStrong;
    D2D1_COLOR_F controlAlt;
    D2D1_COLOR_F controlAltHover;
    D2D1_COLOR_F inputActive;
    D2D1_COLOR_F subtleHover;
    D2D1_COLOR_F subtlePressed;
    D2D1_COLOR_F divider;
    D2D1_COLOR_F critical;
    D2D1_COLOR_F criticalBackground;
    D2D1_COLOR_F focusOuter;
    D2D1_COLOR_F focusInner;
    D2D1_COLOR_F accent;
    D2D1_COLOR_F accentSecondary;
    D2D1_COLOR_F accentTertiary;
    D2D1_COLOR_F accentText;
    D2D1_COLOR_F textOnAccent;
    D2D1_COLOR_F scrollThumb;
    D2D1_COLOR_F controlFillDisabled;
    D2D1_COLOR_F controlStrongFillDisabled;
    D2D1_COLOR_F controlStrongStrokeDisabled;
    D2D1_COLOR_F accentDisabled;
    D2D1_COLOR_F textOnAccentDisabled;
    COLORREF editText;
    COLORREF editBackground;
    COLORREF editBackgroundFocused;
    COLORREF editPlaceholder;
    COLORREF editTextDisabled;
    COLORREF editBackgroundDisabled;
    SystemColors system;
};

// A control's colors in a high contrast theme, in one of its states.
struct ContrastLook {
    D2D1_COLOR_F fill;
    D2D1_COLOR_F stroke;
    D2D1_COLOR_F text;
};

struct Fonts {
    ComPtr<IDWriteTextFormat> body;
    ComPtr<IDWriteTextFormat> bodyStrong;
    ComPtr<IDWriteTextFormat> caption;
    ComPtr<IDWriteTextFormat> title;
    ComPtr<IDWriteTextFormat> glyph12;
    ComPtr<IDWriteTextFormat> glyph14;
    ComPtr<IDWriteTextFormat> glyph16;
    ComPtr<IDWriteTextFormat> glyph20;
    ComPtr<IDWriteTextFormat> glyph8;
    ComPtr<IDWriteTextFormat> glyph10;
    ComPtr<IDWriteTextFormat> badge;
};

// ---------------------------------------------------------------- widgets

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

    // Lays the widget out with its top-left at (left, top) and the given
    // width; returns the height it takes.
    virtual float Layout(float left, float top, float width);
    // The width a control wants when it sits on the right of a card.
    virtual float DesiredWidth() { return 0; }
    virtual float DesiredHeight() { return 32; }
    virtual void Draw(Canvas &canvas);
    void DrawChildren(Canvas &canvas);

    virtual bool HitTestable() const { return false; }
    virtual bool Focusable() const { return false; }
    virtual void Activate() {}
    virtual bool OnKey(UINT) { return false; }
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
    virtual HWND FocusWindow() const { return nullptr; }
    virtual void OnScrolled() {}
    // Advances the widget's own animation; true while it still runs.
    virtual bool Animate(float) { return false; }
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

    Widget *parent = nullptr;
    std::vector<std::unique_ptr<Widget>> children;
    D2D1_RECT_F bounds{};
    // False grays the widget and its descendants out and takes them out of
    // hit testing and the focus order.
    bool enabled = true;
    std::wstring name;
    int id = 0;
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
void CollectFocusable(Widget *root, std::vector<Widget *> &out);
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

template <typename T> T *FindFirst(Widget *root) {
    return FindFirst<T>(root, [](T *) { return true; });
}

// ---------------------------------------------------------------- model

enum class FieldType { System, Toggle, Picker, Number, Text, MultiSelect };

struct Field {
    FieldType type;
    std::wstring label;
    std::wstring description;
    std::vector<std::wstring> options;
    double value = 0;
    std::vector<int> selected;
    std::wstring placeholder;
    double minimum = 0;
    double maximum = 0;
    double step = 1;
    // What a disabledWhen that holds shows.
    bool disabled = false;
};

struct Section {
    std::wstring title;
    std::vector<Field> fields;
    std::wstring description;
};

enum class EngineState { Unloaded, Loaded, Failed };

struct Engine {
    std::wstring id;
    std::wstring name;
    std::wstring badge;
    bool native = false;
    bool enabled = true;
    EngineState state = EngineState::Loaded;
    std::wstring error;
    std::vector<Section> sections;
};

std::vector<Engine> &Engines();
std::wstring DisplayName(const Engine &engine);
// The engine's place in Engines(), or -1.
int EngineIndex(const std::wstring &engineId);

// ---------------------------------------------------------------- the app

struct Options {
    // --page=ID: the page shown first.
    std::wstring page = L"general";
};

struct App {
    Options options;
    HWND window = nullptr;
    UINT dpi = 96;
    bool dark = false;
    bool active = true;
    bool highContrast = false;
    Palette colors{};
    Fonts fonts;
    HFONT editFont = nullptr;

    // The window's one root.
    std::unique_ptr<NavigationView> root;
    std::wstring pageId;

    Widget *hovered = nullptr;
    Widget *pressed = nullptr;
    Widget *focused = nullptr;
    bool focusVisible = false;

    float Scale() const { return static_cast<float>(dpi) / 96.0f; }
    float ClientWidth() const;
    float ClientHeight() const;
    // The navigation pane and the page shown; null before there are any.
    Widget *Pane() const;
    Widget *Page() const;
    // Where the overlaid pane stops covering the page; 0 when nothing
    // covers it.
    float OverlayRight() const;
    // A rect in the widget's space, in the window's.
    D2D1_RECT_F ToWindow(const Widget *widget, D2D1_RECT_F rect) const;
    RECT ToScreenPixels(const Widget *widget, D2D1_RECT_F rect) const;
};

// The height of the caption buttons DWM draws.
inline constexpr float c_TitleBarHeight = 29;

App &TheApp();

// A client pixel position in epx.
inline D2D1_POINT_2F ToEpx(POINT point) {
    float scale = TheApp().Scale();
    return D2D1::Point2F(static_cast<float>(point.x) / scale,
                         static_cast<float>(point.y) / scale);
}
inline D2D1_POINT_2F ToEpx(LPARAM lParam) {
    return ToEpx(POINT{static_cast<short>(LOWORD(lParam)),
                       static_cast<short>(HIWORD(lParam))});
}

// Theme.cpp
void LoadTheme();
void CreateFonts();
bool HighContrast();
// WinUI's high contrast button, accent or not, in the state given.
ContrastLook ButtonContrastLook(bool accent, bool hovered, bool pressed,
                                bool enabled);
// Fills a high contrast control and outlines it 1 epx wide.
void ContrastFrame(Canvas &canvas, D2D1_RECT_F rect, float radius,
                   const ContrastLook &look);
// The elevation border WinUI draws around controls: a 1-pixel stroke whose
// bottom edge is darker. A disabled control loses its fill and that edge.
void ControlFrame(Canvas &canvas, D2D1_RECT_F rect, D2D1_COLOR_F fill,
                  bool active = true);
// The subtle fill of a held or hovered control, which high contrast's
// palette makes the selection color.
void SubtleFill(Canvas &canvas, D2D1_RECT_F rect, bool pressed, bool hovered);
// The focus ring: 2 epx from 3 outside the rect, then 1 epx right outside
// it, its corners rounded to follow the rect's radius unless the inner ring
// is given its own.
void DrawFocusRing(Canvas &canvas, D2D1_RECT_F rect, float radius,
                   float innerRadius);
inline void DrawFocusRing(Canvas &canvas, D2D1_RECT_F rect, float radius) {
    DrawFocusRing(canvas, rect, radius, radius + 1);
}

// Main.cpp
// Scrolls the page to its end at once.
void ScrollToEnd();
// The app icon on the thread's current device.
ID2D1Bitmap *AppIcon();
void Invalidate();
void Relayout();
void StartAnimation();
void ShowPage(const std::wstring &pageId);
void RebuildPane();
void SetFocusWidget(Widget *widget, bool keyboard);
void ScrollIntoView(Widget *widget);
// Draws the focus ring when the focused widget lies under `scope` and is
// drawn by the window; the canvas is in the widget's space.
void DrawFocusWithin(Canvas &canvas, const Widget *scope);
// The widget under a client point, in epx, as the pointer reaches it.
Widget *WidgetAt(D2D1_POINT_2F point);

// Pages.cpp
void MoveEngine(const std::wstring &engineId, int to);
void RemoveEngine(const std::wstring &engineId);
void RefreshPage();
std::unique_ptr<Widget> BuildPane();
std::unique_ptr<Widget> BuildPage(const std::wstring &pageId,
                                  std::wstring &title);
bool AnimationsStep(float milliseconds);

// Popup.cpp
struct PopupItem {
    std::wstring text;
    wchar_t glyph = 0;
    bool enabled = true;
    std::wstring shortcut;
};
void OpenPopup(Widget *anchor, std::vector<PopupItem> items, int selected,
               bool alignSelected, std::function<void(int)> onChoose);
void ClosePopup();
bool PopupOpen();
Widget *PopupAnchor();
HWND PopupWindow();
bool PopupKey(UINT key);
// A text box's context menu near the screen pixel it was asked for at.
void OpenContextMenu(POINT screen, bool keyboard, std::vector<PopupItem> items,
                     std::function<void(int)> onChoose);
// A flyout under the anchor asking to confirm an action.
void OpenConfirm(Widget *anchor, const std::wstring &question,
                 const std::wstring &detail, std::wstring action,
                 std::function<void()> onConfirm);
void ShowTooltip(Widget *target);
void HideTooltip();
// A number box's spin buttons: a flyout beside the box while it has the
// focus. onStep gets +1 or -1.
void OpenSpin(Widget *owner, std::function<void(int)> onStep);
void UpdateSpin(bool upEnabled, bool downEnabled);
// Follows the owner box after it moved.
void PlaceSpin();
void CloseSpin(const Widget *owner);

// Accessibility.cpp
class TextBox;
LRESULT HandleGetObject(HWND window, WPARAM wParam, LPARAM lParam);
void RaiseFocusChanged(Widget *widget);
void RaiseToggleChanged(Widget *widget, ToggleState before, ToggleState after);
void RaiseStructureChanged();
// Answers UI Automation for a text box's edit window when the edit's own
// answer would be wrong; false leaves the message to the edit.
bool TextBoxGetObject(TextBox *box, WPARAM wParam, LPARAM lParam,
                      LRESULT &result);
void RaiseNumberChanged(TextBox *box, double before, double after);

// A window's composition, drawn whole at the window's client size and DPI.
// Copies share it.
class Surface {
public:
    bool Create(HWND window);
    void Render(const std::function<void(Canvas &)> &draw);
    void Detach();
    WindowComposition &Composition() const { return *_composition; }

private:
    HWND _window = nullptr;
    std::shared_ptr<WindowComposition> _composition;
};

struct ShadowLook {
    float blur;
    float offset;
    float opacity;
};
// Draws a panel's shadow, the mask the given size; clearPanel then clears the
// panel's own area, for a translucent material drawn under the canvas.
void DrawShadow(Canvas &canvas, const D2D1_ROUNDED_RECT &panel,
                D2D1_SIZE_F size, const ShadowLook &look, bool clearPanel);

} // namespace MacishType::Windows
