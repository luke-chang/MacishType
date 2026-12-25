#pragma once

#include <functional>
#include <optional>
#include <string>
#include <utility>

#include "ControlLook.h"

struct IAccPropServices;

namespace MacishType::Windows {

// A rich edit child window inside a self-drawn frame, made once the box is
// first placed in a window, and clipped to the viewport with a window
// region while the page scrolls.
class TextBox : public Widget {
public:
    // A number box shows the number `text` gives, even outside the bounds,
    // to as many decimals as the longest of the bounds, the step and
    // `defaultNumber`; edits and steps round to those and keep it within the
    // bounds. It takes a `step` that is not a positive number as 1, and a
    // `maximum` below `minimum` as `minimum`.
    TextBox(std::wstring text, std::wstring placeholder, float width,
            bool number, double minimum = 0, double maximum = 0,
            double step = 1, double defaultNumber = 0);
    ~TextBox() override;
    float DesiredWidth() override { return _width; }
    void Draw(Canvas &canvas) override;
    bool HitTestable() const override { return true; }
    bool Focusable() const override { return true; }
    void Activate() override;
    void OnHover(D2D1_POINT_2F point) override;
    void OnPress(D2D1_POINT_2F point) override;
    void OnRelease(bool inside) override;
    HWND FocusWindow() const override { return _edit; }
    void OnPlaced() override;
    void OnChildCommand(WORD code) override;
    // A key going to the edit; true when the box took it instead.
    bool OnChildKey(UINT key) override;
    void OnDpiChanged() override { ApplyFont(); }
    void OnThemeChanged() override { ApplyColors(); }
    void ApplyColors();
    void ApplyFont();
    void Commit();
    // Whether the box holds a text it has not committed, one an input method
    // is composing included.
    bool Edited() const { return Text() != _committedText; }
    void Wheel(int delta);
    // In an inactive window the edit has no focus to lose, which would commit.
    void OnFocusLost() override {
        Commit();
        ApplyColors();
    }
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
    // The number held since the last commit. It can have more decimals than
    // the box shows when it is a bound.
    double CommittedNumber() const { return _value; }
    // Commits the number rounded to the decimals the box shows, then clamped.
    void SetNumber(double value);
    std::wstring Text() const;
    // Replaces the text and, in a number box, takes it as the value.
    void SetText(const std::wstring &text);
    void SelectAll();
    // The selected characters' start and end, equal at a bare caret; Select
    // before the box is shown applies as it is.
    std::pair<LONG, LONG> Selection() const;
    void Select(std::pair<LONG, LONG> selection);
    // A value as the number box shows it.
    std::wstring Format(double value) const;
    const std::wstring &Placeholder() const { return _placeholder; }

    // Shows a magnifier at the right end, as a search box has, and leaves
    // the page keys to what it searches; set before the box is shown.
    bool search = false;

    // Runs with the new text each time it changes once the box has been
    // shown, SetText included; what an input method composes counts once it
    // is committed. The box must outlast the call.
    std::function<void(const std::wstring &text)> onChange;

    // Runs when the box commits a text other than the last it committed:
    // on losing the focus or on Enter, and in a number box on each step.
    std::function<void()> onCommit;

private:
    // False while the box is in no window, or when the edit could not be
    // made.
    bool MakeEdit();
    void SetEditText(const std::wstring &text);
    void PlaceWindow();
    // The edit got or lost the keyboard focus.
    void FocusChanged(bool focused);
    void TextChanged();
    void Step(int steps);
    // Where a number is too long for the box: through the last digit a step
    // changes while the edit has the focus, the start of it otherwise.
    void ScrollToDigits();
    void ReportCommit();
    static std::optional<double> Parse(const std::wstring &text);
    bool DeleteVisible() const;
    D2D1_RECT_F DeleteRect() const;
    // A number box keeps its spin indicator at the right end, a search box
    // its magnifier.
    float IndicatorWidth() const {
        return _number ? 20.0f : search ? 34.0f : 0.0f;
    }
    HWND _edit = nullptr;
    // The text and the selection until the edit is made.
    std::wstring _pendingText;
    std::pair<LONG, LONG> _pendingSelection;
    std::wstring _committedText;
    // The text last given to onChange.
    std::wstring _reportedText;
    bool _editFailed = false;
    // Names the edit window and marks it unavailable for accessibility.
    ComPtr<IAccPropServices> _accessibility;
    std::wstring _placeholder;
    float _width;
    bool _number;
    double _minimum;
    double _maximum;
    double _step;
    int _decimals;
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

} // namespace MacishType::Windows
