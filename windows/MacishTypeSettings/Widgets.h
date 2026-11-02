#pragma once

#include "App.h"

#include <optional>

#include "NavigationView.h"

#include "../MacishTypeUI/Platform/Easing.h"

namespace MacishType::Windows {

// ---------------------------------------------------------------- pane

class NavItem : public Widget {
public:
    NavItem(std::wstring page, wchar_t glyph, std::wstring badge,
            std::wstring label, bool dimmed, bool failed);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    bool OnKey(UINT key) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ListItemControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_SelectionItemPatternId ||
               pattern == UIA_InvokePatternId;
    }
    bool IsSelected() const override;
    // The menu items take a single Tab stop, preferring the selected one;
    // the footer item is a stop of its own.
    const Widget *TabGroup() const override;
    bool PreferredTabStop() const override { return IsSelected(); }
    // The ring lies inside the item's whole row, as NavigationViewItem's.
    D2D1_RECT_F FocusBounds() const override {
        return D2D1::RectF(bounds.left - 13, bounds.top + 1, bounds.right + 1,
                           bounds.bottom - 1);
    }
    float FocusRadius() const override { return 2; }

    std::wstring pageId;

private:
    std::wstring _text;
    wchar_t _glyph;
    std::wstring _badge;
    bool _dimmed;
    bool _failed;
};

// Starts the selection indicator's move between the sidebar items of two
// pages; call before the selection changes.
void MoveIndicator(const std::wstring &fromPage, const std::wstring &toPage);
// Advances that move; true while it runs.
bool StepIndicator(float milliseconds);

class NavHeader : public Widget {
public:
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
};

class Separator : public Widget {
public:
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
};

class Pane : public Widget {
public:
    float Layout(float left, float top, float width) override;
    // The selection indicator's move.
    bool Animate(float milliseconds) override {
        return StepIndicator(milliseconds);
    }
    CONTROLTYPEID ControlType() const override { return UIA_ListControlTypeId; }
    Widget *footer = nullptr;
};

// ---------------------------------------------------------------- page
// structure

class PageRoot : public Widget {
public:
    float Layout(float left, float top, float width) override;
};

class SectionHeader : public Widget {
public:
    explicit SectionHeader(std::wstring text) : _text(std::move(text)) {
        name = _text;
    }
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_TextControlTypeId; }

private:
    std::wstring _text;
};

// A manifest section's description, under the section's fields.
class SectionFooter : public Widget {
public:
    explicit SectionFooter(std::wstring text) : _text(std::move(text)) {
        name = _text;
    }
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_TextControlTypeId; }

private:
    std::wstring _text;
    ComPtr<IDWriteTextLayout> _layout;
};

// A header over a description, each wrapped to the width; either may be
// empty.
class TextPair {
public:
    void Layout(const std::wstring &header, const std::wstring &description,
                float width);
    float Height() const;
    void Draw(Canvas &canvas, D2D1_POINT_2F origin, D2D1_COLOR_F headerColor,
              D2D1_COLOR_F descriptionColor) const;

private:
    ComPtr<IDWriteTextLayout> _header;
    ComPtr<IDWriteTextLayout> _description;
};

class Card : public Widget {
public:
    Card(wchar_t icon, std::wstring header, std::wstring description,
         std::unique_ptr<Widget> control);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;

private:
    wchar_t _icon;
    std::wstring _header;
    std::wstring _description;
    Widget *_control = nullptr;
    TextPair _text;
    float _textTop = 0;
};

class InfoBar : public Widget {
public:
    InfoBar(std::wstring title, std::wstring message,
            std::unique_ptr<Widget> action);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_GroupControlTypeId;
    }

private:
    std::wstring _title;
    std::wstring _message;
    Widget *_action;
    ComPtr<IDWriteTextLayout> _layout;
};

// ---------------------------------------------------------------- controls

class ToggleSwitch : public Widget {
public:
    ToggleSwitch(bool on, std::function<void(bool)> onChange);
    float DesiredWidth() override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override { Toggle(); }
    bool Animate(float milliseconds) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ButtonControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_TogglePatternId;
    }
    ToggleState GetToggleState() const override {
        return _on ? ToggleState_On : ToggleState_Off;
    }
    void Toggle() override;

private:
    bool _on;
    float _knob;
    std::function<void(bool)> _onChange;
};

class ComboBox : public Widget {
public:
    ComboBox(std::vector<std::wstring> options, int index,
             std::function<void(int)> onChange = {});
    float DesiredWidth() override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    bool OnKey(UINT key) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ComboBoxControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_ExpandCollapsePatternId ||
               pattern == UIA_ValuePatternId;
    }
    ExpandCollapseState GetExpandState() const override;
    void SetExpanded(bool expanded) override;
    std::wstring Value() const override {
        return _options[static_cast<size_t>(_index)];
    }

private:
    void Choose(int index);
    std::vector<std::wstring> _options;
    int _index;
    std::function<void(int)> _onChange;
};

class Button : public Widget {
public:
    Button(std::wstring text, bool accent, std::function<void()> onClick = {});
    float DesiredWidth() override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ButtonControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_InvokePatternId;
    }

private:
    std::wstring _text;
    bool _accent;
    std::function<void()> _onClick;
};

class GlyphButton : public Widget {
public:
    GlyphButton(wchar_t glyph, std::wstring accessibleName,
                std::function<void()> onClick, std::wstring tooltip = {});
    float DesiredWidth() override { return 40; }
    std::wstring TooltipText() const override { return _tooltip; }
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ButtonControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_InvokePatternId;
    }

protected:
    virtual D2D1_COLOR_F GlyphColor() const;
    virtual ContrastLook HighContrastLook() const;
    // The glyph's horizontal scale about its center.
    virtual float GlyphWidthScale() const { return 1; }

private:
    wchar_t _glyph;
    std::function<void()> _onClick;
    std::wstring _tooltip;
};

// An engine row's "..." button. The rows share a single Tab stop, and the
// arrow keys move between their buttons.
class RowMenuButton : public GlyphButton {
public:
    using GlyphButton::GlyphButton;
    bool OnKey(UINT key) override;
    // The rows' buttons take a single Tab stop, as a ListView does,
    // preferring the one Tab left last.
    const Widget *TabGroup() const override;
    bool PreferredTabStop() const override;
    void OnTabbedAway() override;
};

// The TitleBar control's pane button. Its lines squeeze while it is held
// and spring back on release, as AnimatedGlobalNavigationButtonVisualSource
// draws them, and it dims with the window's title.
class PaneToggle : public GlyphButton {
public:
    using GlyphButton::GlyphButton;
    void OnPress(D2D1_POINT_2F point) override;
    void OnRelease(bool inside) override;
    // WinUI's pane button loses its hover as the pane opens, until the
    // pointer moves again.
    bool KeepsHoverAfterRelease() const override;
    bool Animate(float milliseconds) override;

protected:
    D2D1_COLOR_F GlyphColor() const override;
    ContrastLook HighContrastLook() const override;
    float GlyphWidthScale() const override { return _squeeze; }

private:
    bool _held = false;
    bool _moving = false;
    float _clock = 0;
    float _from = 1;
    float _squeeze = 1;
};

class CheckBox : public Widget {
public:
    CheckBox(std::wstring label, bool checked);
    float DesiredWidth() override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override { Toggle(); }
    CONTROLTYPEID ControlType() const override {
        return UIA_CheckBoxControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_TogglePatternId;
    }
    ToggleState GetToggleState() const override {
        return _checked ? ToggleState_On : ToggleState_Off;
    }
    void Toggle() override;

private:
    std::wstring _text;
    bool _checked;
};

class Label : public Widget {
public:
    explicit Label(std::wstring text) : _text(std::move(text)) { name = _text; }
    float DesiredWidth() override;
    float DesiredHeight() override { return 20; }
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_TextControlTypeId; }

private:
    std::wstring _text;
};

class Link : public Widget {
public:
    Link(std::wstring text, std::wstring url);
    float DesiredWidth() override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    LPCWSTR Cursor(D2D1_POINT_2F) const override { return IDC_HAND; }
    CONTROLTYPEID ControlType() const override {
        return UIA_HyperlinkControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_InvokePatternId;
    }

private:
    std::wstring _text;
    std::wstring _url;
};

// A rich edit child window inside a self-drawn frame, clipped to the
// viewport with a window region while the page scrolls.
class TextBox : public Widget {
public:
    TextBox(std::wstring text, std::wstring placeholder, float width,
            bool number, double minimum = 0, double maximum = 0,
            double step = 1);
    ~TextBox() override;
    float DesiredWidth() override { return _width; }
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    void OnHover(D2D1_POINT_2F point) override;
    void OnPress(D2D1_POINT_2F point) override;
    void OnRelease(bool inside) override;
    HWND FocusWindow() const override { return _edit; }
    void OnScrolled() override { PlaceWindow(); }
    void OnChildCommand(WORD code) override;
    // A key going to the edit; true when the box took it instead.
    bool OnChildKey(UINT key) override;
    void OnDpiChanged() override { ApplyFont(); }
    void OnThemeChanged() override { ApplyColors(); }
    void OnWindowMoved() override;
    void ApplyColors();
    void ApplyFont();
    void Commit();
    void Wheel(int delta);
    void OnFocusLost() override { ApplyColors(); }
    LPCWSTR Cursor(D2D1_POINT_2F point) const override;
    // A number box with the focus takes the wheel over its buttons too.
    bool OnWheel(int delta) override;
    // lParam is WM_CONTEXTMENU's.
    void ShowContextMenu(LPARAM lParam);
    // Whether the point, in the box's space, is on its clear button.
    bool OnDeleteButton(D2D1_POINT_2F point) const;
    bool IsNumber() const { return _number; }
    double Minimum() const { return _minimum; }
    double Maximum() const { return _maximum; }
    // What one arrow key or spin button adds; the page keys add ten.
    double StepSize() const { return _step; }
    // The number shown, or the last one held while the text is not one.
    double Number() const;
    // Clamped, then rounded to the decimals the box shows.
    void SetNumber(double value);
    std::wstring Text() const;
    // Replaces the text and, in a number box, takes it as the value.
    void SetText(const std::wstring &text);
    const std::wstring &Placeholder() const { return _placeholder; }

private:
    void PlaceWindow();
    // The edit got or lost the keyboard focus.
    void FocusChanged(bool focused);
    void TextChanged();
    void Step(int steps);
    std::wstring Format(double value) const;
    static std::optional<double> Parse(const std::wstring &text);
    bool DeleteVisible() const;
    D2D1_RECT_F DeleteRect() const;
    // A number box keeps its spin indicator at the right end.
    float IndicatorWidth() const { return _number ? 20.0f : 0.0f; }
    HWND _edit = nullptr;
    std::wstring _placeholder;
    float _width;
    bool _number;
    double _minimum;
    double _maximum;
    double _step;
    int _decimals = 0;
    double _value = 0;
    int _wheel = 0;
    bool _appliedEnabled = true;
    bool _deleteHovered = false;
    bool _deletePressed = false;
    // The edit window's height in pixels, for its font.
    int _editHeight = 0;
    // The edit window's place in the client's pixels and the part of it its
    // region shows, as last applied; empty while it is hidden.
    RECT _placed{};
    RECT _visible{};
    // Whether the text was empty at its last change.
    bool _empty = true;
};

// ---------------------------------------------------------------- expander

class Expander : public Widget {
public:
    // `bitmap`, when given, hands out the picture shown in place of the icon
    // each time the header is drawn.
    Expander(wchar_t icon, ID2D1Bitmap *(*bitmap)(), std::wstring header,
             std::wstring description, std::unique_ptr<Widget> headerControl,
             bool expanded);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool HitSelf(D2D1_POINT_2F point) const override;
    bool Focusable() const override { return true; }
    void Activate() override { SetExpanded(!_expanded); }
    bool Animate(float milliseconds) override;
    bool ItemsVisible() const { return _expanded || _collapsing; }
    D2D1_RECT_F FocusBounds() const override {
        return D2D1::RectF(bounds.left, bounds.top, bounds.right,
                           bounds.top + _headerHeight);
    }
    CONTROLTYPEID ControlType() const override {
        return UIA_GroupControlTypeId;
    }
    bool Supports(PATTERNID pattern) const override {
        return pattern == UIA_ExpandCollapsePatternId;
    }
    ExpandCollapseState GetExpandState() const override {
        return _expanded ? ExpandCollapseState_Expanded
                         : ExpandCollapseState_Collapsed;
    }
    void SetExpanded(bool expanded) override;
    Widget *AddItem(std::unique_ptr<Widget> item);

private:
    float IconSpace() const {
        return _bitmap != nullptr ? 48.0f : _icon ? 42.0f : 0.0f;
    }
    wchar_t _icon;
    ID2D1Bitmap *(*_bitmap)();
    std::wstring _header;
    std::wstring _description;
    Widget *_headerControl = nullptr;
    Widget *_content = nullptr;
    bool _expanded;
    // The content slides in from above as the WinUI expander's does: the
    // layout takes the full height at once on expand and gives it back only
    // once the slide out has finished.
    bool _collapsing = false;
    float _progress;
    float _headerHeight = 68;
    float _itemsHeight = 0;
    TextPair _text;
};

class ExpanderItem : public Widget {
public:
    ExpanderItem(std::wstring header, std::wstring description,
                 std::unique_ptr<Widget> control, bool leading);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;

private:
    std::wstring _header;
    std::wstring _description;
    Widget *_control;
    bool _leading;
    TextPair _text;
};

// ---------------------------------------------------------------- engine order

class OrderRow;

// The "..." button of an engine's row on the page, if the page shows one.
Widget *EngineMenuButton(const std::wstring &engineId);

class OrderList : public Widget {
public:
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    CONTROLTYPEID ControlType() const override { return UIA_ListControlTypeId; }
    void BeginDrag(OrderRow *row, D2D1_POINT_2F point);
    void Drag(D2D1_POINT_2F point);
    void EndDrag();
    OrderRow *draggingRow = nullptr;

private:
    float _grab = 0;
};

class OrderRow : public Widget {
public:
    explicit OrderRow(const Engine &engine);
    float Layout(float left, float top, float width) override;
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Draggable() const override { return true; }
    void OnPress(D2D1_POINT_2F point) override;
    void OnDrag(D2D1_POINT_2F point) override;
    void OnRelease(bool inside) override;
    CONTROLTYPEID ControlType() const override {
        return UIA_ListItemControlTypeId;
    }
    bool Animate(float milliseconds) override;
    Widget *MenuButton() const { return children.front().get(); }

    std::wstring engineId;
    float offset = 0;

private:
    OrderList *List() const { return static_cast<OrderList *>(parent); }
    void OpenMenu();
    std::wstring _title;
    std::wstring _kind;
    std::wstring _name;
    bool _native;
    bool _dimmed;
    bool _dragStarted = false;
    D2D1_POINT_2F _pressPoint{};
    // 0 at rest, 1 while another row is being dragged: the row shrinks and
    // fades, as the WinUI list does during a reorder.
    float _hint = 0;
};

} // namespace MacishType::Windows
