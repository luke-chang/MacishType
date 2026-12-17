#include "TableLook.h"

namespace MacishType::Windows::Look {

namespace {

constexpr float c_Radius = 4;

// A card reaching past `part`, the piece of it to draw.
void DrawCardPart(Canvas &canvas, D2D1_RECT_F card, D2D1_RECT_F part) {
    const Palette &colors = Colors();
    canvas.PushClip(part);
    canvas.FillRounded(card, c_Radius, colors.cardBackground);
    canvas.StrokeRounded(card, c_Radius, colors.cardStroke,
                         OutlineWidth(canvas));
    canvas.PopClip();
}

} // namespace

void DrawTableHeader(Canvas &canvas, D2D1_RECT_F rect) {
    D2D1_RECT_F card = rect;
    card.bottom += 2 * c_Radius;
    DrawCardPart(canvas, card, rect);
    rect.top = rect.bottom - OutlineWidth(canvas) / canvas.Scale();
    DrawSeparator(canvas, rect);
}

void DrawTableBody(Canvas &canvas, D2D1_RECT_F rect) {
    D2D1_RECT_F card = rect;
    card.top -= 2 * c_Radius;
    DrawCardPart(canvas, card, rect);
}

void DrawTableRow(Canvas &canvas, D2D1_RECT_F rect, size_t index,
                  size_t count) {
    if (HighContrast()) {
        if (index > 0) {
            DrawSeparator(canvas, rect);
        }
        return;
    }
    if (index % 2 == 0) {
        return;
    }
    // The last row keeps the card's rounded corners.
    D2D1_RECT_F band = rect;
    if (index + 1 < count) {
        band.bottom += 2 * c_Radius;
    }
    band.top -= 2 * c_Radius;
    canvas.PushClip(rect);
    canvas.FillRounded(band, c_Radius, Colors().subtlePressed);
    canvas.PopClip();
}

} // namespace MacishType::Windows::Look
