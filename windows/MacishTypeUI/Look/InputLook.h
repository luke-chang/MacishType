#pragma once

#include <string_view>

#include "Primitives.h"

namespace MacishType::Windows::Look {

// `knob` runs from 0 off to 1 on as the switch moves.
void DrawToggleSwitch(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view label,
                      bool on, float knob, const ControlVisual &visual);
// Wide enough for either label.
float ToggleSwitchWidth(std::wstring_view onLabel, std::wstring_view offLabel);

// `language` is the label's, as a widget's Language() gives it.
void DrawCheckBox(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view label,
                  std::wstring_view language, bool checked,
                  const ControlVisual &visual);
float CheckBoxWidth(std::wstring_view label, std::wstring_view language);

// One choice of a radio group, in a 32 epx tall rect.
void DrawRadioButton(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view label,
                     std::wstring_view language, bool checked,
                     const ControlVisual &visual);
float RadioButtonWidth(std::wstring_view label, std::wstring_view language);

void DrawComboBox(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view text,
                  std::wstring_view language, const ControlVisual &visual);
// Wide enough for the widest of its texts.
float ComboBoxWidth(float widestText);

struct TextBoxVisual {
    bool focused = false;
    bool hovered = false;
    bool enabled = true;
    // A number box's spin indicator at the right end.
    bool number = false;
    // A search box's magnifier at the right end.
    bool search = false;
    // The clear button, while there is text to clear.
    bool clearShown = false;
    bool clearHovered = false;
    bool clearPressed = false;
    D2D1_RECT_F clear{};
};
// The box around a text box's edit window.
void DrawTextBox(Canvas &canvas, D2D1_RECT_F rect, const TextBoxVisual &visual);

// The edit window's own colors.
struct EditColors {
    COLORREF text;
    COLORREF background;
};
EditColors EditLook(bool focused, bool enabled);
COLORREF EditPlaceholder(bool enabled);

} // namespace MacishType::Windows::Look
