#pragma once

#include "Primitives.h"

namespace MacishType::Windows::Look {

// A table on a card whose header stays while the rows scroll under it: the
// header is the card's top, the body the rest of it, each drawn in its own
// rect, one right under the other.
void DrawTableHeader(Canvas &canvas, D2D1_RECT_F rect);
void DrawTableBody(Canvas &canvas, D2D1_RECT_F rect);
// What sets the body's row `index` of `count` apart from the one above.
void DrawTableRow(Canvas &canvas, D2D1_RECT_F rect, size_t index,
                  size_t count);

} // namespace MacishType::Windows::Look
