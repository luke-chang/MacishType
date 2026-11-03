#include "FlyoutLook.h"

#include "../Platform/D2DHelpers.h"
#include "Metrics.h"

namespace MacishType::Windows::Look {

namespace {

constexpr MaterialRecipe c_LightMaterial{0.976f, 0.855f, 0.85f};
constexpr MaterialRecipe c_DarkMaterial{0.175f, 0.961f, 0.36f};

// Draws a panel's shadow, the mask the given size, then clears the panel's
// own area for the translucent material drawn under the canvas.
void DrawShadow(Canvas &canvas, const D2D1_ROUNDED_RECT &panel,
                D2D1_SIZE_F size, const ShadowLook &look) {
    ID2D1DeviceContext *context = canvas.Context();
    DrawRoundedShadow(context, panel, size, look.blur,
                      D2D1::ColorF(0, 0, 0, look.opacity),
                      D2D1::Point2F(0, look.offset));
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> eraser;
    context->CreateSolidColorBrush(D2D1::ColorF(0, 0.0f), &eraser);
    context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
    context->FillRoundedRectangle(panel, eraser.Get());
    context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
}

} // namespace

PopupBacking FlyoutBacking() {
    bool dark = Dark();
    D2D1_COLOR_F flat = HighContrast() ? Colors().system.window
                        : dark         ? D2D1::ColorF(0x2C2C2C)
                                       : D2D1::ColorF(0xF9F9F9);
    return {dark ? c_DarkMaterial : c_LightMaterial, flat};
}

void DrawFlyoutFrame(Canvas &canvas, D2D1_RECT_F panel, float radius,
                     D2D1_SIZE_F extent, const ShadowLook &shadow) {
    bool contrast = HighContrast();
    if (!contrast) {
        DrawShadow(canvas, D2D1_ROUNDED_RECT{panel, radius, radius}, extent,
                   shadow);
    }
    D2D1_COLOR_F border =
        contrast ? Colors().system.windowText
                 : D2D1::ColorF(0, Dark() ? 51.0f / 255.0f : 15.0f / 255.0f);
    canvas.StrokeRounded(D2D1::RectF(panel.left - 1, panel.top - 1,
                                     panel.right + 1, panel.bottom + 1),
                         radius + 0.5f, border, canvas.Scale());
}

void DrawComboRow(Canvas &canvas, D2D1_RECT_F row, float textLeft,
                  const ListRowVisual &visual) {
    const Palette &colors = Colors();
    bool contrast = HighContrast();
    bool lit = visual.hovered || visual.selected;
    D2D1_COLOR_F ink = contrast ? (lit ? colors.system.highlightText
                                       : colors.system.buttonText)
                                : colors.textPrimary;
    SubtleFill(canvas, row, visual.pressed && visual.hovered, lit);
    // High contrast marks the selection by its fill alone.
    if (visual.selected && !contrast) {
        float middle = (row.top + row.bottom) / 2;
        canvas.FillRounded(D2D1::RectF(row.left + 1.5f, middle - 8,
                                       row.left + 4.5f, middle + 8),
                           1.5f, colors.accent);
    }
    if (visual.glyph) {
        canvas.Glyph(
            visual.glyph, Font().glyph16.Get(),
            D2D1::RectF(textLeft, row.top + 4, textLeft + 16, row.bottom - 4),
            ink);
        textLeft += 28;
    }
    canvas.Text(visual.text, Font(visual.language).body.Get(),
                D2D1::RectF(textLeft, row.top, row.right - 11, row.bottom), ink,
                DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (visual.keyboard && visual.hovered) {
        DrawFocusRing(canvas,
                      D2D1::RectF(row.left + 1, row.top + 1, row.right - 1,
                                  row.bottom - 1),
                      3);
    }
}

void DrawMenuRow(Canvas &canvas, D2D1_RECT_F slot, D2D1_RECT_F row,
                 float textLeft, const ListRowVisual &visual) {
    const Palette &colors = Colors();
    // The keyboard's row gets the ring alone; a held row is lighter than a
    // hovered one, its text unchanged.
    bool held = visual.pressed && visual.hovered;
    bool lit = held || (visual.hovered && visual.enabled && !visual.keyboard);
    D2D1_COLOR_F ink =
        visual.enabled ? colors.textPrimary : colors.textDisabled;
    D2D1_COLOR_F shortcut =
        visual.enabled ? colors.textSecondary : colors.textDisabled;
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        ink = !visual.enabled ? s.grayText
              : lit           ? s.highlightText
                              : s.buttonText;
        shortcut = !visual.enabled ? s.grayText
                   : lit           ? s.highlightText
                                   : s.windowText;
    }
    SubtleFill(canvas, row, held, lit);
    if (visual.glyph) {
        float middle = (slot.top + slot.bottom) / 2 - 0.5f;
        float iconLeft = slot.left + c_MenuIconLeft;
        canvas.Glyph(
            visual.glyph, Font().glyph16.Get(),
            D2D1::RectF(iconLeft, middle - 8, iconLeft + 16, middle + 8), ink);
    }
    // Menu items set no line height, so their text sits 1 above body text
    // centered in the same slot.
    canvas.Text(visual.text, Font().body.Get(),
                D2D1::RectF(textLeft, slot.top - 1,
                            slot.right - c_MenuTextRight, slot.bottom - 1),
                ink, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    if (!visual.shortcut.empty()) {
        canvas.Text(visual.shortcut, Font().caption.Get(),
                    D2D1::RectF(textLeft, slot.top - 1,
                                slot.right - c_MenuShortcutRight,
                                slot.bottom - 1),
                    shortcut, DWRITE_TEXT_ALIGNMENT_TRAILING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    // The ring spans the whole slot, flush with the panel's inner edges: 2
    // outside, 1 inside, in epx.
    if (visual.keyboard && visual.hovered) {
        DrawFocusRing(canvas,
                      D2D1::RectF(slot.left + 3, slot.top + 3, slot.right - 3,
                                  slot.bottom - 3),
                      1, 3);
    }
}

void DrawSpinButton(Canvas &canvas, D2D1_RECT_F rect, bool up,
                    const ControlVisual &visual) {
    const Palette &colors = Colors();
    bool hot = visual.enabled && visual.hovered;
    bool held = hot && visual.pressed;
    D2D1_COLOR_F ink = !visual.enabled ? colors.textDisabled
                       : held          ? colors.textTertiary
                                       : colors.textSecondary;
    if (HighContrast()) {
        const SystemColors &s = colors.system;
        ink = !visual.enabled ? s.grayText
              : hot           ? s.highlightText
                              : s.buttonText;
    }
    SubtleFill(canvas, rect, held, hot);
    canvas.Glyph(up ? L'\xE70E' : L'\xE70D', Font().glyph16.Get(), rect, ink);
}

} // namespace MacishType::Windows::Look
