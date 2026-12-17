#include "InputLook.h"

#include <algorithm>
#include <optional>

#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"
#include "Motion.h"

namespace MacishType::Windows::Look {

namespace {

// A high contrast input box: outlined in the selection color while lit.
ContrastLook InputContrastLook(bool active, bool lit) {
    const SystemColors &s = Colors().system;
    return {s.buttonFace,
            !active ? s.grayText
            : lit   ? s.highlight
                    : s.buttonText,
            active ? s.buttonText : s.grayText};
}

} // namespace

void DrawToggleSwitch(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view label,
                      bool on, float knob, const ControlVisual &visual) {
    const Palette &colors = Colors();
    float middle = Center(rect);
    bool active = visual.enabled;
    canvas.Text(label, Font().body.Get(),
                D2D1::RectF(rect.left, rect.top, rect.right - 52, rect.bottom),
                active ? colors.textPrimary : colors.textDisabled,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    D2D1_RECT_F track =
        D2D1::RectF(rect.right - 40, middle - 10, rect.right, middle + 10);
    bool hover = visual.hovered;
    D2D1_COLOR_F ink = !active ? (on ? colors.textOnAccentDisabled
                                     : colors.controlStrongFillDisabled)
                       : on    ? colors.textOnAccent
                               : colors.controlStrong;
    if (HighContrast()) {
        // Hovered or held, on and off trade their colors.
        const SystemColors &s = colors.system;
        ContrastLook look =
            !active ? ContrastLook{s.window, s.grayText, s.grayText}
            : on
                ? (hover
                       ? ContrastLook{s.buttonFace, s.buttonText, s.buttonText}
                       : ContrastLook{s.highlight, s.highlight,
                                      s.highlightText})
                : (hover
                       ? ContrastLook{s.highlightText, s.highlight, s.highlight}
                       : ContrastLook{s.buttonFace, s.buttonText,
                                      s.buttonText});
        ContrastFrame(canvas, track, 10, look);
        ink = look.text;
    } else if (!active) {
        // Off loses its fill; on keeps a gray one.
        if (on) {
            canvas.FillRounded(track, 10, colors.accentDisabled);
        } else {
            canvas.StrokeRounded(track, 10, colors.controlStrongStrokeDisabled);
        }
    } else if (on) {
        canvas.FillRounded(track, 10,
                           hover ? colors.accentSecondary : colors.accent);
    } else {
        canvas.FillRounded(track, 10,
                           hover ? colors.controlAltHover : colors.controlAlt);
        canvas.StrokeRounded(track, 10, colors.controlStrong);
    }
    float position = EaseOutCubic(knob);
    float x = track.left + 10 + (track.right - track.left - 20) * position;
    float radius = hover ? 7.0f : 6.0f;
    float halfWidth = visual.pressed ? 8.5f : radius;
    canvas.FillRounded(RectAround(D2D1::Point2F(x, middle), halfWidth, radius),
                       radius, ink);
}

float ToggleSwitchWidth(std::wstring_view onLabel, std::wstring_view offLabel) {
    IDWriteFactory *dwrite = UIDevices().dwrite.Get();
    return std::max(MeasureTextWidth(dwrite, Font().body.Get(), onLabel),
                    MeasureTextWidth(dwrite, Font().body.Get(), offLabel)) +
           12 + 40;
}

void DrawCheckBox(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view label,
                  std::wstring_view language, bool checked,
                  const ControlVisual &visual) {
    const Palette &colors = Colors();
    IDWriteTextFormat *format = Font(language).body.Get();
    float middle = Center(rect);
    D2D1_RECT_F box =
        D2D1::RectF(rect.left, middle - 10, rect.left + 20, middle + 10);
    D2D1_RECT_F text =
        D2D1::RectF(rect.left + 28, rect.top, rect.right, rect.bottom);
    bool active = visual.enabled;
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        bool held = visual.pressed;
        bool hot = visual.hovered;
        ContrastLook look =
            !active ? (checked ? ContrastLook{s.grayText, s.grayText, s.window}
                               : ContrastLook{s.window, s.grayText, s.grayText})
            : checked
                ? (held ? ContrastLook{s.buttonFace, s.buttonFace, s.buttonText}
                   : hot
                       ? ContrastLook{s.buttonText, s.buttonText, s.buttonFace}
                       : ContrastLook{s.highlight, s.highlight,
                                      s.highlightText})
            : held ? ContrastLook{s.highlight, s.highlight, s.highlightText}
            : hot  ? ContrastLook{s.highlightText, s.highlight, s.highlight}
                   : ContrastLook{s.buttonFace, s.buttonText, s.buttonFace};
        ContrastFrame(canvas, box, 4, look);
        if (checked) {
            canvas.Glyph(L'\xE73E', Font().glyph12.Get(), box, look.text);
        }
        canvas.Text(label, format, text, active ? s.buttonText : s.grayText,
                    DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }
    if (checked && !active) {
        canvas.FillRounded(box, 4, colors.accentDisabled);
        canvas.Glyph(L'\xE73E', Font().glyph12.Get(), box,
                     colors.textOnAccentDisabled);
    } else if (checked) {
        canvas.FillRounded(
            box, 4, visual.hovered ? colors.accentSecondary : colors.accent);
        canvas.Glyph(L'\xE73E', Font().glyph12.Get(), box, colors.textOnAccent);
    } else if (!active) {
        canvas.StrokeRounded(box, 4, colors.controlStrongStrokeDisabled);
    } else {
        canvas.FillRounded(box, 4,
                           visual.hovered ? colors.controlAltHover
                                          : colors.controlAlt);
        canvas.StrokeRounded(box, 4, colors.controlStrong);
    }
    canvas.Text(
        label, format, text, active ? colors.textPrimary : colors.textDisabled,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void DrawRadioButton(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view label,
                     std::wstring_view language, bool checked,
                     const ControlVisual &visual) {
    const Palette &colors = Colors();
    D2D1_POINT_2F center = D2D1::Point2F(rect.left + 10, Center(rect));
    D2D1_RECT_F circle = RectAround(center, 10, 10);
    bool active = visual.enabled;
    bool held = active && visual.pressed;
    bool hot = active && visual.hovered;
    // The dot grows under the pointer and while disabled, and shrinks held;
    // a held empty circle shows one too.
    float dot = checked ? (held ? 10.0f : hot || !active ? 14.0f : 12.0f)
                : held  ? 10.0f
                        : 0.0f;
    std::optional<D2D1_COLOR_F> fill;
    D2D1_COLOR_F stroke;
    D2D1_COLOR_F ink = colors.textOnAccent;
    D2D1_COLOR_F text = active ? colors.textPrimary : colors.textDisabled;
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        // The look's text is the dot's.
        ContrastLook look =
            !active ? ContrastLook{s.window, s.grayText, s.grayText}
            : checked
                ? (held || hot ? ContrastLook{s.buttonFace,
                                              held ? s.buttonFace : s.buttonText,
                                              s.buttonText}
                               : ContrastLook{s.highlightText, s.highlight,
                                              s.highlight})
            : held ? ContrastLook{s.highlightText, s.highlightText, s.highlight}
            : hot  ? ContrastLook{s.highlightText, s.highlight, s.highlight}
                   : ContrastLook{s.buttonFace, s.buttonText, s.highlight};
        fill = look.fill;
        stroke = look.stroke;
        ink = look.text;
        text = active ? s.buttonText : s.grayText;
    } else if (checked) {
        stroke = !active ? colors.accentDisabled
                 : held  ? colors.accentTertiary
                 : hot   ? colors.accentSecondary
                         : colors.accent;
        fill = stroke;
    } else {
        if (active) {
            fill = held  ? colors.controlAltPressed
                   : hot ? colors.controlAltHover
                         : colors.controlAlt;
        }
        stroke = active && !held ? colors.controlStrong
                                 : colors.controlStrongStrokeDisabled;
    }
    if (fill) {
        canvas.FillEllipse(center, 10, 10, *fill);
    }
    canvas.StrokeRounded(circle, 10, stroke, canvas.Scale());
    // WinUI's dot keeps its fill inside a 1 epx stroke.
    if (dot > 0) {
        canvas.FillEllipse(center, dot / 2 - 0.5f, dot / 2 - 0.5f, ink);
    }
    canvas.Text(label, Font(language).body.Get(),
                D2D1::RectF(rect.left + 28, rect.top, rect.right, rect.bottom),
                text, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

float RadioButtonWidth(std::wstring_view label, std::wstring_view language) {
    // The label sits as a check box's does, in WinUI's MinWidth at least.
    return std::max(120.0f, CheckBoxWidth(label, language));
}

float CheckBoxWidth(std::wstring_view label, std::wstring_view language) {
    return 28 + MeasureTextWidth(UIDevices().dwrite.Get(),
                                 Font(language).body.Get(), label);
}

void DrawComboBox(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view text,
                  std::wstring_view language, const ControlVisual &visual) {
    const Palette &colors = Colors();
    D2D1_COLOR_F fill = visual.pressed   ? colors.controlFillPressed
                        : visual.hovered ? colors.controlFillHover
                                         : colors.controlFill;
    bool active = visual.enabled;
    D2D1_COLOR_F ink = !active          ? colors.textDisabled
                       : visual.pressed ? colors.textSecondary
                                        : colors.textPrimary;
    D2D1_COLOR_F chevron = active ? colors.textSecondary : colors.textDisabled;
    if (HighContrast()) {
        ContrastLook look = InputContrastLook(active, visual.hovered);
        ContrastFrame(canvas, rect, 4, look);
        ink = chevron = look.text;
    } else {
        ControlFrame(canvas, rect, fill, active);
    }
    canvas.Text(
        text, Font(language).body.Get(),
        D2D1::RectF(rect.left + 11, rect.top, rect.right - 40, rect.bottom),
        ink, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    float middle = Center(rect);
    canvas.Glyph(
        L'\xE70D', Font().glyph12.Get(),
        D2D1::RectF(rect.right - 32, middle - 8, rect.right - 12, middle + 8),
        chevron);
}

float ComboBoxWidth(float widestText) {
    return std::max(200.0f, widestText + 11 + 12 + 12 + 14);
}

void DrawTextBox(Canvas &canvas, D2D1_RECT_F rect,
                 const TextBoxVisual &visual) {
    const Palette &colors = Colors();
    bool focused = visual.focused;
    bool active = visual.enabled;
    D2D1_COLOR_F fill = !active          ? colors.controlFillDisabled
                        : focused        ? colors.inputActive
                        : visual.hovered ? colors.controlFillHover
                                         : colors.controlFill;
    D2D1_COLOR_F glyph = active ? colors.textSecondary : colors.textDisabled;
    if (HighContrast()) {
        ContrastLook look =
            InputContrastLook(active, focused || visual.hovered);
        ContrastFrame(canvas, rect, 4, look);
        if (active && focused) {
            canvas.Fill(D2D1::RectF(rect.left + 2, rect.bottom - 2,
                                    rect.right - 2, rect.bottom),
                        colors.system.highlight);
        }
        glyph = look.text;
    } else {
        canvas.FillRounded(rect, 4, fill);
        canvas.StrokeRounded(rect, 4, colors.controlStroke);
        // A disabled box keeps the plain outline all round.
        if (active && focused) {
            canvas.Fill(D2D1::RectF(rect.left + 2, rect.bottom - 2,
                                    rect.right - 2, rect.bottom),
                        colors.accent);
        } else if (active) {
            canvas.Fill(D2D1::RectF(rect.left + 2,
                                    rect.bottom - 1 / canvas.Scale(),
                                    rect.right - 2, rect.bottom),
                        colors.controlStrong);
        }
    }
    float middle = Center(rect);
    if (visual.number) {
        canvas.Glyph(L'\xEC8F', Font().glyph12.Get(),
                     D2D1::RectF(rect.right - 20, middle - 8, rect.right - 8,
                                 middle + 8),
                     glyph);
    }
    if (visual.search) {
        // In the middle of AutoSuggestBox's query button.
        canvas.Glyph(L'\xE721', Font().glyph12.Get(),
                     D2D1::RectF(rect.right - 36, middle - 8, rect.right - 4,
                                 middle + 8),
                     glyph);
    }
    if (!visual.clearShown) {
        return;
    }
    bool hot = visual.hovered && visual.clearHovered;
    bool held = hot && visual.clearPressed;
    const SystemColors &s = colors.system;
    if (HighContrast()) {
        if (held) {
            canvas.FillRounded(visual.clear, 4, s.highlight);
        }
        canvas.Glyph(L'\xE894', Font().glyph12.Get(), visual.clear,
                     held  ? s.highlightText
                     : hot ? s.highlight
                           : s.buttonText);
    } else {
        SubtleFill(canvas, visual.clear, held, hot);
        canvas.Glyph(L'\xE894', Font().glyph12.Get(), visual.clear,
                     held ? colors.textTertiary : colors.textSecondary);
    }
}

EditColors EditLook(bool focused, bool enabled) {
    const Palette &colors = Colors();
    return {enabled ? colors.editText : colors.editTextDisabled,
            !enabled  ? colors.editBackgroundDisabled
            : focused ? colors.editBackgroundFocused
                      : colors.editBackground};
}

COLORREF EditPlaceholder(bool enabled) {
    return enabled ? Colors().editPlaceholder : Colors().editTextDisabled;
}

} // namespace MacishType::Windows::Look
