#include "WindowLook.h"

#include "Metrics.h"

namespace MacishType::Windows::Look {

namespace {

// The caption buttons as the high contrast theme draws them on the Settings
// window: lit with the selection colors while hovered or held, and not
// dimmed while the window is inactive.
void DrawCaptionButtons(Canvas &canvas, const TitleBarVisual &visual) {
    const SystemColors &s = Colors().system;
    struct Spot {
        LRESULT code;
        wchar_t glyph;
    };
    // The caption glyphs' Contrast variants, drawn heavier.
    const Spot spots[] = {{HTMINBUTTON, L'\xEF2D'},
                          {HTMAXBUTTON, visual.zoomed ? L'\xEF2F' : L'\xEF2E'},
                          {HTCLOSE, L'\xEF2C'}};
    float left = visual.width - 3 * c_CaptionButtonWidth;
    for (const Spot &spot : spots) {
        D2D1_RECT_F button =
            D2D1::RectF(left, 0, left + c_CaptionButtonWidth, c_TitleBarHeight);
        bool lit =
            visual.captionHot == spot.code || visual.captionHeld == spot.code;
        if (lit) {
            canvas.Fill(button, s.highlight);
        }
        canvas.Glyph(spot.glyph, Font().glyph10.Get(), button,
                     lit ? s.highlightText : s.buttonText);
        left += c_CaptionButtonWidth;
    }
}

} // namespace

void DrawWindowBackground(Canvas &canvas, D2D1_RECT_F client, bool mica) {
    if (HighContrast()) {
        canvas.Fill(client, Colors().system.window);
    } else if (!mica) {
        canvas.Fill(client, Colors().solidBackground);
    }
}

bool DrawsCaptionButtons() { return HighContrast(); }

void DrawTitleBar(Canvas &canvas, const TitleBarVisual &visual) {
    // High contrast's palette makes the two one color: the title does not dim
    // there, as on Settings.
    D2D1_COLOR_F titleColor =
        visual.active ? Colors().textPrimary : Colors().textSecondary;
    // Centers the ideographs on the caption button glyphs.
    canvas.Text(visual.title, Font().caption.Get(),
                D2D1::RectF(visual.titleLeft, 6.5f, visual.titleRight, 22.5f),
                titleColor);
    if (!HighContrast()) {
        return;
    }
    DrawCaptionButtons(canvas, visual);
    // The frame's top edge, which the window leaves to its client and DWM
    // draws over it only outside high contrast. DWM still blacks out the
    // topmost epx, so the edge sits under it, as on Settings.
    if (!visual.zoomed) {
        const SystemColors &s = Colors().system;
        canvas.Fill(D2D1::RectF(0, 1, visual.width, 2),
                    visual.active ? s.activeCaption : s.inactiveCaption);
    }
}

} // namespace MacishType::Windows::Look
