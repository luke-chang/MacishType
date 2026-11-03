#include "Primitives.h"

#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"

namespace MacishType::Windows::Look {

ContrastLook ButtonContrastLook(bool accent, const ControlVisual &visual) {
    const SystemColors &s = Colors().system;
    if (!visual.enabled) {
        return {s.buttonFace, s.grayText, s.grayText};
    }
    if (accent) {
        if (visual.pressed) {
            return {s.buttonFace, s.highlight, s.highlight};
        }
        return visual.hovered
                   ? ContrastLook{s.buttonText, s.highlight, s.buttonFace}
                   : ContrastLook{s.highlight, s.highlight, s.highlightText};
    }
    if (visual.pressed) {
        return {s.highlightText, s.highlightText, s.highlight};
    }
    return visual.hovered
               ? ContrastLook{s.highlightText, s.highlight, s.highlight}
               : ContrastLook{s.buttonFace, s.buttonText, s.buttonText};
}

void ContrastFrame(Canvas &canvas, D2D1_RECT_F rect, float radius,
                   const ContrastLook &look) {
    canvas.FillRounded(rect, radius, look.fill);
    canvas.StrokeRounded(rect, radius, look.stroke, canvas.Scale());
}

void ControlFrame(Canvas &canvas, D2D1_RECT_F rect, D2D1_COLOR_F fill,
                  bool active) {
    const Palette &colors = Colors();
    canvas.FillRounded(rect, 4, active ? fill : colors.controlFillDisabled);
    canvas.StrokeRounded(rect, 4, colors.controlStroke);
    if (active) {
        float pixel = 1 / canvas.Scale();
        canvas.Fill(D2D1::RectF(rect.left + 3, rect.bottom - pixel,
                                rect.right - 3, rect.bottom),
                    colors.controlStrokeBottom);
    }
}

void SubtleFill(Canvas &canvas, D2D1_RECT_F rect, bool pressed, bool hovered) {
    const Palette &colors = Colors();
    if (pressed) {
        canvas.FillRounded(rect, 4, colors.subtlePressed);
    } else if (hovered) {
        canvas.FillRounded(rect, 4, colors.subtleHover);
    }
}

float OutlineWidth(const Canvas &canvas) {
    return HighContrast() ? canvas.Scale() : 1.0f;
}

void DrawFocusRing(Canvas &canvas, D2D1_RECT_F rect, float radius,
                   float innerRadius) {
    const Palette &colors = Colors();
    float scale = canvas.Scale();
    canvas.StrokeRounded(D2D1::RectF(rect.left - 3, rect.top - 3,
                                     rect.right + 3, rect.bottom + 3),
                         radius + 3, colors.focusOuter, 2 * scale);
    canvas.StrokeRounded(D2D1::RectF(rect.left - 1, rect.top - 1,
                                     rect.right + 1, rect.bottom + 1),
                         innerRadius, colors.focusInner, scale);
}

void DrawErrorBadge(Canvas &canvas, D2D1_POINT_2F center, D2D1_COLOR_F fill,
                    D2D1_COLOR_F cross) {
    canvas.FillEllipse(center, 8, 8, fill);
    canvas.Glyph(
        L'\xE711', Font().glyph8.Get(),
        D2D1::RectF(center.x - 8, center.y - 8, center.x + 8, center.y + 8),
        cross);
}

void DrawSeparator(Canvas &canvas, D2D1_RECT_F rect) {
    canvas.Fill(D2D1::RectF(rect.left, rect.top, rect.right,
                            rect.top + OutlineWidth(canvas) / canvas.Scale()),
                Colors().divider);
}

void TextPair::Layout(const std::wstring &header,
                      const std::wstring &description,
                      std::wstring_view language, float width) {
    const Fonts &fonts = Font(language);
    _header = WrappedLayout(UIDevices().dwrite.Get(), header, fonts.body.Get(),
                            width);
    _description = WrappedLayout(UIDevices().dwrite.Get(), description,
                                 fonts.caption.Get(), width);
}

float TextPair::Height() const {
    return LayoutHeight(_header.Get()) + LayoutHeight(_description.Get());
}

void TextPair::Draw(Canvas &canvas, D2D1_POINT_2F origin,
                    D2D1_COLOR_F headerColor,
                    D2D1_COLOR_F descriptionColor) const {
    if (_header) {
        canvas.Layout(_header.Get(), origin, headerColor);
    }
    if (_description) {
        canvas.Layout(
            _description.Get(),
            D2D1::Point2F(origin.x, origin.y + LayoutHeight(_header.Get())),
            descriptionColor);
    }
}

void TextPair::Draw(Canvas &canvas, D2D1_POINT_2F origin, bool enabled) const {
    const Palette &colors = Colors();
    Draw(canvas, origin, enabled ? colors.textPrimary : colors.textDisabled,
         enabled ? colors.textSecondary : colors.textDisabled);
}

} // namespace MacishType::Windows::Look
