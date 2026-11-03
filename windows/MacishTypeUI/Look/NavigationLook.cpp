#include "NavigationLook.h"

#include "Metrics.h"

namespace MacishType::Windows::Look {

namespace {

constexpr float c_OverlayRadius = 8;

float Center(const D2D1_RECT_F &rect) { return (rect.top + rect.bottom) / 2; }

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

void DrawNavItem(Canvas &canvas, D2D1_RECT_F rect,
                 const NavItemVisual &visual) {
    const Palette &colors = Colors();
    bool contrast = HighContrast();
    bool lit = visual.hovered || visual.selected;
    SubtleFill(canvas, rect, visual.pressed, lit);
    float middle = Center(rect);
    if (visual.indicator) {
        // Each item clips its own indicator, 1 inside its fill.
        canvas.PushClip(D2D1::RectF(rect.left, rect.top + 1, rect.left + 3,
                                    rect.bottom - 1));
        canvas.PushOpacity(visual.indicator->opacity);
        canvas.FillRounded(
            D2D1::RectF(rect.left, visual.indicator->top, rect.left + 3,
                        visual.indicator->bottom),
            1.5f, contrast ? colors.system.highlightText : colors.accent);
        canvas.PopOpacity();
        canvas.PopClip();
    }
    // A disabled engine's item stays selectable, so high contrast keeps its
    // text out of the disabled gray.
    D2D1_COLOR_F color = contrast        ? (lit ? colors.system.highlightText
                                                : colors.system.buttonText)
                         : visual.dimmed ? colors.textDisabled
                                         : colors.textPrimary;
    D2D1_RECT_F icon =
        D2D1::RectF(rect.left + 8, middle - 12, rect.left + 32, middle + 12);
    if (!visual.badge.empty()) {
        std::wstring_view badgeLanguage =
            visual.run.range.length > 0 ? visual.run.language : visual.language;
        canvas.Glyph(visual.badge[0], Font(badgeLanguage).badge.Get(), icon,
                     color);
    } else {
        canvas.Glyph(visual.glyph, Font().glyph16.Get(), icon, color);
    }
    float right = rect.right - (visual.failed ? 44 : 12);
    canvas.Text(visual.text, Font(visual.language).body.Get(),
                D2D1::RectF(rect.left + 44, rect.top, right, rect.bottom),
                color, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER, visual.run);
    if (visual.failed) {
        const SystemColors &s = colors.system;
        DrawErrorBadge(canvas, D2D1::Point2F(rect.right - 20, middle),
                       contrast ? (lit ? s.highlightText : s.highlight)
                                : colors.critical,
                       contrast ? (lit ? s.highlight : s.highlightText)
                                : colors.textOnAccent);
    }
}

// SplitView's high contrast pane border: the button text color down the
// pane's right edge, from just under the frame's top edge as on Settings.
void DrawPaneEdge(Canvas &canvas, float bottom) {
    if (HighContrast()) {
        canvas.Fill(D2D1::RectF(c_PaneWidth - 1, 4, c_PaneWidth, bottom),
                    Colors().system.buttonText);
    }
}

// As on Settings the overlay takes the window's whole height under the title
// bar's content and casts no shadow.
void DrawOverlayPane(Canvas &canvas, float bottom) {
    if (HighContrast()) {
        canvas.Fill(D2D1::RectF(0, 0, c_PaneWidth, bottom),
                    Colors().system.window);
        DrawPaneEdge(canvas, bottom);
        return;
    }
    // SolidBackgroundFillColorBase, its right corners rounded; the left ones
    // sit off the window, the top just under the frame's edge.
    canvas.FillRounded(D2D1::RectF(-c_OverlayRadius, 1, c_PaneWidth, bottom),
                       c_OverlayRadius, Colors().solidBackground);
}

void DrawScrollbar(Canvas &canvas, D2D1_RECT_F viewport, float thumbTop,
                   float thumbHeight, bool wide) {
    const Palette &colors = Colors();
    float width = wide ? 6.0f : 2.0f;
    float right = viewport.right - 4;
    D2D1_RECT_F track = D2D1::RectF(right - 10, viewport.top + 2, right + 2,
                                    viewport.bottom - 2);
    D2D1_COLOR_F ink = colors.scrollThumb;
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        if (wide) {
            ContrastFrame(canvas, track, 4,
                          {s.window, s.buttonText, s.buttonText});
        }
        ink = wide ? s.highlight : s.buttonText;
    } else if (wide) {
        canvas.FillRounded(track, 4, colors.subtleHover);
    }
    canvas.FillRounded(
        D2D1::RectF(right - width, thumbTop, right, thumbTop + thumbHeight),
        width / 2, ink);
}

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
