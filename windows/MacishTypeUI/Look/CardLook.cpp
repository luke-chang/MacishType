#include "CardLook.h"

#include "Metrics.h"
#include "Motion.h"

namespace MacishType::Windows::Look {

namespace {

void DrawIcon(Canvas &canvas, D2D1_RECT_F rect, wchar_t icon,
              D2D1_COLOR_F color) {
    float middle = Center(rect);
    canvas.Glyph(
        icon, Font().glyph20.Get(),
        D2D1::RectF(rect.left + 18, middle - 12, rect.left + 38, middle + 12),
        color);
}

} // namespace

void DrawCard(Canvas &canvas, D2D1_RECT_F rect, wchar_t icon,
              const TextPair &text, float textTop, bool enabled) {
    const Palette &colors = Colors();
    canvas.FillRounded(rect, 4, colors.cardBackground);
    canvas.StrokeRounded(rect, 4, colors.cardStroke, OutlineWidth(canvas));
    if (icon) {
        DrawIcon(canvas, rect, icon,
                 enabled ? colors.textPrimary : colors.textDisabled);
    }
    float textLeft = rect.left + c_CardPadding + (icon ? c_CardIconSpace : 0);
    text.Draw(canvas, D2D1::Point2F(textLeft, textTop), enabled);
}

void DrawInfoBar(Canvas &canvas, D2D1_RECT_F rect, InfoBarSeverity severity) {
    const Palette &colors = Colors();
    bool error = severity == InfoBarSeverity::Error;
    canvas.FillRounded(rect, 4, error ? colors.criticalBackground
                                      : colors.attentionBackground);
    canvas.StrokeRounded(rect, 4, colors.cardStroke, OutlineWidth(canvas));
    // WinUI's two glyphs: a disc, and the severity's mark cut out of it.
    D2D1_RECT_F badge = D2D1::RectF(rect.left + 17, rect.top + 17,
                                    rect.left + 33, rect.top + 33);
    IDWriteTextFormat *glyphs = Font().glyph16.Get();
    canvas.Glyph(L'\xF136', glyphs, badge,
                 error ? colors.critical : colors.attention);
    canvas.Glyph(error ? L'\xF13D' : L'\xF13F', glyphs, badge,
                 colors.textOnAccent);
}

void DrawExpander(Canvas &canvas, D2D1_RECT_F rect,
                  const ExpanderVisual &visual,
                  const std::function<void()> &items) {
    const Palette &colors = Colors();
    canvas.FillRounded(rect, 4, colors.cardBackground);
    D2D1_RECT_F header = D2D1::RectF(rect.left, rect.top, rect.right,
                                     rect.top + visual.headerHeight);
    if (visual.hovered) {
        canvas.FillRounded(header, 4, colors.cardBackgroundHover);
    }
    items();
    canvas.StrokeRounded(rect, 4, colors.cardStroke, OutlineWidth(canvas));
    float middle = Center(header);
    bool active = visual.enabled;
    D2D1_COLOR_F primary = active ? colors.textPrimary : colors.textDisabled;
    // High contrast draws the header as a button: its own outline, and its
    // title and chevron in the button colors.
    D2D1_COLOR_F title = primary;
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        title = !active          ? s.grayText
                : visual.hovered ? s.highlight
                                 : s.buttonText;
        canvas.StrokeRounded(header, 4, title, canvas.Scale());
    }
    if (visual.bitmap != nullptr) {
        canvas.Bitmap(visual.bitmap, D2D1::RectF(rect.left + 16, middle - 16,
                                                 rect.left + 48, middle + 16));
    } else if (visual.icon) {
        DrawIcon(canvas, header, visual.icon, primary);
    }
    if (visual.text != nullptr) {
        float textTop =
            header.top + (visual.headerHeight - visual.text->Height()) / 2;
        visual.text->Draw(canvas, D2D1::Point2F(visual.textLeft, textTop),
                          title,
                          active ? colors.textSecondary : colors.textDisabled);
    }
    // Measured on the WinUI expander: the chevron's center 25 from the card's
    // right edge, the glyph at 14.
    D2D1_POINT_2F pivot = D2D1::Point2F(rect.right - 25, middle + 0.75f);
    D2D1_RECT_F chevron = RectAround(pivot, 16, 16);
    canvas.PushTransform(
        D2D1::Matrix3x2F::Rotation(180.0f * visual.shown, pivot));
    canvas.Glyph(L'\xE70D', Font().glyph14.Get(), chevron, title);
    canvas.PopTransform();
}

void DrawExpanderItem(Canvas &canvas, D2D1_RECT_F rect, bool first,
                      const TextPair *text, float textLeft, bool enabled) {
    if (!(HighContrast() && first)) {
        canvas.Fill(
            D2D1::RectF(rect.left, rect.top, rect.right,
                        rect.top + OutlineWidth(canvas) / canvas.Scale()),
            Colors().cardStroke);
    }
    if (text != nullptr) {
        float textTop =
            rect.top + (rect.bottom - rect.top - text->Height()) / 2;
        text->Draw(canvas, D2D1::Point2F(textLeft, textTop), enabled);
    }
}

void DrawReorderItem(Canvas &canvas, D2D1_RECT_F rect,
                     const ReorderItemVisual &visual,
                     const std::function<void()> &content) {
    const Palette &colors = Colors();
    float middle = Center(rect);
    canvas.PushOffset(0, visual.offset);
    float hint = EaseOutCubic(visual.hint);
    float scale = 1.0f - 0.05f * hint;
    canvas.PushTransform(D2D1::Matrix3x2F::Scale(
        scale, scale, D2D1::Point2F((rect.left + rect.right) / 2, middle)));
    // High contrast keeps every row opaque.
    canvas.PushOpacity(HighContrast()    ? 1.0f
                       : visual.dragging ? 0.8f
                                         : 1.0f - 0.5f * hint);
    canvas.FillRounded(rect, 4,
                       visual.dragging ? colors.cardBackgroundSolid
                                       : colors.cardBackground);
    canvas.StrokeRounded(rect, 4, colors.cardStroke, OutlineWidth(canvas));
    for (int column = 0; column < 2; column++) {
        for (int row = -1; row <= 1; row++) {
            canvas.FillEllipse(
                D2D1::Point2F(rect.left + 23.75f +
                                  7.5f * static_cast<float>(column),
                              middle + 6.25f * static_cast<float>(row)),
                1.5f, 1.5f, colors.textPrimary);
        }
    }
    content();
    canvas.PopOpacity();
    canvas.PopTransform();
    canvas.PopOffset();
}

void DrawReorderPlaceholder(Canvas &canvas, D2D1_RECT_F rect,
                            std::wstring_view text) {
    const Palette &colors = Colors();
    canvas.FillRounded(rect, 4, colors.cardBackground);
    canvas.StrokeRounded(rect, 4, colors.cardStroke, OutlineWidth(canvas));
    canvas.Text(text, Font().body.Get(),
                D2D1::RectF(rect.left + c_CardPadding + c_CardIconSpace,
                            rect.top, rect.right - c_CardPadding, rect.bottom),
                colors.textSecondary, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

} // namespace MacishType::Windows::Look
