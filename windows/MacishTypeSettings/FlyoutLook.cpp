#include "FlyoutLook.h"

#include "../MacishTypeUI/Platform/D2DHelpers.h"

namespace MacishType::Windows {

namespace {

constexpr MaterialRecipe c_LightMaterial{0.976f, 0.855f, 0.85f};
constexpr MaterialRecipe c_DarkMaterial{0.175f, 0.961f, 0.36f};

} // namespace

PopupBacking FlyoutBacking() {
    bool dark = TheTheme().dark;
    D2D1_COLOR_F flat = HighContrast() ? Colors().system.window
                        : dark         ? D2D1::ColorF(0x2C2C2C)
                                       : D2D1::ColorF(0xF9F9F9);
    return {dark ? c_DarkMaterial : c_LightMaterial, flat};
}

void DrawShadow(Canvas &canvas, const D2D1_ROUNDED_RECT &panel,
                D2D1_SIZE_F size, const ShadowLook &look, bool clearPanel) {
    ID2D1DeviceContext *context = canvas.Context();
    DrawRoundedShadow(context, panel, size, look.blur,
                      D2D1::ColorF(0, 0, 0, look.opacity),
                      D2D1::Point2F(0, look.offset));
    if (clearPanel) {
        ComPtr<ID2D1SolidColorBrush> eraser;
        context->CreateSolidColorBrush(D2D1::ColorF(0, 0.0f), &eraser);
        context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
        context->FillRoundedRectangle(panel, eraser.Get());
        context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
    }
}

void DrawOutline(Canvas &canvas, D2D1_RECT_F panel, float radius) {
    D2D1_COLOR_F border =
        HighContrast() ? Colors().system.windowText
                       : D2D1::ColorF(0, TheTheme().dark ? 51.0f / 255.0f
                                                         : 15.0f / 255.0f);
    canvas.StrokeRounded(D2D1::RectF(panel.left - 1, panel.top - 1,
                                     panel.right + 1, panel.bottom + 1),
                         radius + 0.5f, border, TheApp().window->Scale());
}

void DrawFlyoutFrame(Canvas &canvas, D2D1_RECT_F panel, float radius,
                     D2D1_SIZE_F extent, const ShadowLook &shadow) {
    if (!HighContrast()) {
        DrawShadow(canvas, D2D1_ROUNDED_RECT{panel, radius, radius}, extent,
                   shadow, true);
    }
    DrawOutline(canvas, panel, radius);
}

} // namespace MacishType::Windows
