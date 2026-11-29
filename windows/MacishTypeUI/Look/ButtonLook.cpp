#include "ButtonLook.h"

#include <algorithm>

#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"

namespace MacishType::Windows::Look {

namespace {

void DrawGlyph(Canvas &canvas, D2D1_RECT_F rect, wchar_t glyph,
               D2D1_COLOR_F color, float widthScale) {
    if (widthScale != 1) {
        float center = (rect.left + rect.right) / 2;
        canvas.PushTransform(
            D2D1::Matrix3x2F::Scale(widthScale, 1, D2D1::Point2F(center, 0)));
    }
    canvas.Glyph(glyph, Font().glyph16.Get(), rect, color);
    if (widthScale != 1) {
        canvas.PopTransform();
    }
}

} // namespace

void DrawButton(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view text,
                std::wstring_view language, bool accent,
                const ControlVisual &visual) {
    const Palette &colors = Colors();
    D2D1_COLOR_F ink = colors.textPrimary;
    if (HighContrast()) {
        ContrastLook look = ButtonContrastLook(accent, visual);
        ContrastFrame(canvas, rect, 4, look);
        ink = look.text;
    } else if (accent && !visual.enabled) {
        canvas.FillRounded(rect, 4, colors.accentDisabled);
        ink = colors.textOnAccentDisabled;
    } else if (accent) {
        D2D1_COLOR_F fill = visual.pressed   ? colors.accentTertiary
                            : visual.hovered ? colors.accentSecondary
                                             : colors.accent;
        canvas.FillRounded(rect, 4, fill);
        ink = colors.textOnAccent;
    } else {
        D2D1_COLOR_F fill = visual.pressed   ? colors.controlFillPressed
                            : visual.hovered ? colors.controlFillHover
                                             : colors.controlFill;
        ControlFrame(canvas, rect, fill, visual.enabled);
        if (!visual.enabled) {
            ink = colors.textDisabled;
        } else if (visual.pressed) {
            ink = colors.textSecondary;
        }
    }
    canvas.Text(text, Font(language).body.Get(), rect, ink,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

float ButtonWidth(std::wstring_view text, std::wstring_view language,
                  float minimum) {
    // WinUI's padding of 11 a side, and the border.
    return std::max(minimum, MeasureTextWidth(UIDevices().dwrite.Get(),
                                              Font(language).body.Get(), text) +
                                 24);
}

void DrawGlyphButton(Canvas &canvas, D2D1_RECT_F rect, wchar_t glyph,
                     const ControlVisual &visual) {
    D2D1_COLOR_F ink = Colors().textPrimary;
    if (HighContrast()) {
        ContrastLook look = ButtonContrastLook(false, visual);
        ContrastFrame(canvas, rect, 4, look);
        ink = look.text;
    } else {
        SubtleFill(canvas, rect, visual.pressed, visual.hovered);
    }
    DrawGlyph(canvas, rect, glyph, ink, 1);
}

void DrawPaneToggle(Canvas &canvas, D2D1_RECT_F rect, wchar_t glyph,
                    const ControlVisual &visual, bool windowActive,
                    float squeeze) {
    const Palette &colors = Colors();
    D2D1_COLOR_F ink = !windowActive    ? colors.textTertiary
                       : visual.pressed ? colors.textSecondary
                                        : colors.textPrimary;
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        D2D1_COLOR_F none = D2D1::ColorF(0, 0.0f);
        ContrastLook look =
            visual.hovered ? ContrastLook{s.highlight, none, s.highlightText}
                           : ContrastLook{none, none, s.buttonText};
        ContrastFrame(canvas, rect, 4, look);
        ink = look.text;
    } else {
        SubtleFill(canvas, rect, visual.pressed, visual.hovered);
    }
    DrawGlyph(canvas, rect, glyph, ink, squeeze);
}

void DrawLink(Canvas &canvas, D2D1_RECT_F rect, std::wstring_view text,
              std::wstring_view language, const ControlVisual &visual) {
    const Palette &colors = Colors();
    IDWriteTextFormat *format = Font(language).body.Get();
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        canvas.Text(text, format, rect,
                    visual.pressed   ? s.highlight
                    : visual.hovered ? s.windowText
                                     : s.hotlight,
                    DWRITE_TEXT_ALIGNMENT_CENTER,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        return;
    }
    SubtleFill(canvas, rect, visual.pressed, visual.hovered);
    canvas.Text(text, format, rect, colors.accentText,
                DWRITE_TEXT_ALIGNMENT_CENTER,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

float LinkWidth(std::wstring_view text, std::wstring_view language) {
    return MeasureTextWidth(UIDevices().dwrite.Get(), Font(language).body.Get(),
                            text) +
           22;
}

} // namespace MacishType::Windows::Look
