#pragma once

#include <functional>
#include <string_view>

#include "Primitives.h"

namespace MacishType::Windows::Look {

// A settings card: an icon, if any, then its text from c_CardPadding plus
// c_CardIconSpace in; its control draws itself over it.
void DrawCard(Canvas &canvas, D2D1_RECT_F rect, wchar_t icon,
              const TextPair &text, float textTop, bool enabled);

enum class InfoBarSeverity { Informational, Error };

// An InfoBar's surface and its severity's badge, which takes the 16 past
// the border and its padding; the text goes 47 in.
void DrawInfoBar(Canvas &canvas, D2D1_RECT_F rect, InfoBarSeverity severity);

struct ExpanderVisual {
    bool hovered = false;
    bool enabled = true;
    // The picture shown in place of the icon, or else the icon, if any.
    ID2D1Bitmap *bitmap = nullptr;
    wchar_t icon = 0;
    const TextPair *text = nullptr;
    float textLeft = 0;
    float headerHeight = 0;
    // How far the content is through its slide: 0 hidden, 1 in place.
    float shown = 1;
};
// An expander, drawn around its items: the card and the header's hover
// first, then `items`, then the outline and the header's content.
void DrawExpander(Canvas &canvas, D2D1_RECT_F rect,
                  const ExpanderVisual &visual,
                  const std::function<void()> &items);
// One of its items: a divider above, except where high contrast's header
// outline divides it, and its text, if any.
void DrawExpanderItem(Canvas &canvas, D2D1_RECT_F rect, bool first,
                      const TextPair *text, float textLeft, bool enabled);

struct ReorderItemVisual {
    // Where the row is drawn from its place.
    float offset = 0;
    // 0 at rest, 1 while another row is dragged.
    float hint = 0;
    bool dragging = false;
};
// A row of a reorderable list, as the WinUI list draws it: a card with a
// grip, which shrinks and fades while another row is dragged. `content`
// draws over it, moving with it.
void DrawReorderItem(Canvas &canvas, D2D1_RECT_F rect,
                     const ReorderItemVisual &visual,
                     const std::function<void()> &content);
// What stands in for the rows of a reorderable list with none: a card,
// with `text` where a card's text starts past its icon.
void DrawReorderPlaceholder(Canvas &canvas, D2D1_RECT_F rect,
                            std::wstring_view text);

} // namespace MacishType::Windows::Look
