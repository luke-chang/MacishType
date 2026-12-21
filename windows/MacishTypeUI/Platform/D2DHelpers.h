#pragma once

#include <d2d1_1.h>
#include <d2d1effects.h>
#include <wrl/client.h>

#pragma comment(lib, "dxguid")

namespace MacishType::Windows {

// The rect's vertical middle.
inline float Center(const D2D1_RECT_F &rect) {
    return (rect.top + rect.bottom) / 2;
}

inline D2D1_RECT_F RectAround(D2D1_POINT_2F center, float halfWidth,
                              float halfHeight) {
    return D2D1::RectF(center.x - halfWidth, center.y - halfHeight,
                       center.x + halfWidth, center.y + halfHeight);
}

// Clears the rounded rect to transparent: a translucent panel would show
// the shadow drawn under it through as a veil.
inline void EraseRounded(ID2D1DeviceContext *context,
                         const D2D1_ROUNDED_RECT &rounded) {
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> eraser;
    if (FAILED(
            context->CreateSolidColorBrush(D2D1::ColorF(0, 0.0f), &eraser))) {
        return;
    }
    context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_COPY);
    context->FillRoundedRectangle(rounded, eraser.Get());
    context->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
}

// Cuts what is drawn until PopLayer by the rounded rect, smooth-edged.
// Without the geometry the layer still goes on, unmasked, for the pop.
inline void PushRoundedLayer(ID2D1DeviceContext *context,
                             const D2D1_ROUNDED_RECT &rounded) {
    Microsoft::WRL::ComPtr<ID2D1Factory> factory;
    context->GetFactory(&factory);
    Microsoft::WRL::ComPtr<ID2D1RoundedRectangleGeometry> geometry;
    factory->CreateRoundedRectangleGeometry(rounded, &geometry);
    context->PushLayer(D2D1::LayerParameters1(rounded.rect, geometry.Get()),
                       nullptr);
}

// `silhouette` and `maskSize` are in the mask's own coordinates; `offset`
// places the mask's origin on the target.
inline void DrawRoundedShadow(ID2D1DeviceContext *context,
                              const D2D1_ROUNDED_RECT &silhouette,
                              D2D1_SIZE_F maskSize, float blur,
                              const D2D1_COLOR_F &color,
                              D2D1_POINT_2F offset) {
    Microsoft::WRL::ComPtr<ID2D1BitmapRenderTarget> maskTarget;
    if (FAILED(context->CreateCompatibleRenderTarget(maskSize, &maskTarget))) {
        return;
    }
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> maskBrush;
    maskTarget->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::Black),
                                      &maskBrush);
    maskTarget->BeginDraw();
    maskTarget->Clear(D2D1::ColorF(0, 0.0f));
    maskTarget->FillRoundedRectangle(silhouette, maskBrush.Get());
    maskTarget->EndDraw();

    Microsoft::WRL::ComPtr<ID2D1Bitmap> mask;
    maskTarget->GetBitmap(&mask);
    Microsoft::WRL::ComPtr<ID2D1Effect> shadow;
    if (FAILED(context->CreateEffect(CLSID_D2D1Shadow, &shadow))) {
        return;
    }
    shadow->SetInput(0, mask.Get());
    shadow->SetValue(D2D1_SHADOW_PROP_BLUR_STANDARD_DEVIATION, blur);
    D2D1_VECTOR_4F tint = {color.r, color.g, color.b, color.a};
    shadow->SetValue(D2D1_SHADOW_PROP_COLOR, tint);
    context->DrawImage(shadow.Get(), offset);
}

} // namespace MacishType::Windows
