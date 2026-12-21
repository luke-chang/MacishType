#pragma once

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <string_view>
#include <vector>

#include "DWriteHelpers.h"

namespace MacishType::Windows {

// A drawing pass in DIPs on a device context set to `dpi`. Offsets,
// transforms and opacity nest; each Push has its Pop.
class Canvas {
public:
    Canvas(ID2D1DeviceContext *context, float dpi)
        : _context(context), _dpi(dpi) {}
    ID2D1DeviceContext *Context() const { return _context; }
    // Device pixels per DIP.
    float Scale() const { return _dpi / 96.0f; }
    void FillRounded(D2D1_RECT_F rect, float radius, D2D1_COLOR_F color);
    // `thickness` is in device pixels, inside the rect.
    void StrokeRounded(D2D1_RECT_F rect, float radius, D2D1_COLOR_F color,
                       float thickness = 1.0f);
    void Fill(D2D1_RECT_F rect, D2D1_COLOR_F color);
    void FillEllipse(D2D1_POINT_2F center, float radiusX, float radiusY,
                     D2D1_COLOR_F color);
    void
    Text(std::wstring_view text, IDWriteTextFormat *format, D2D1_RECT_F rect,
         D2D1_COLOR_F color,
         DWRITE_TEXT_ALIGNMENT alignment = DWRITE_TEXT_ALIGNMENT_LEADING,
         DWRITE_PARAGRAPH_ALIGNMENT paragraph = DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
         const LanguageRun &run = {});
    void Layout(IDWriteTextLayout *layout, D2D1_POINT_2F origin,
                D2D1_COLOR_F color);
    void Glyph(wchar_t glyph, IDWriteTextFormat *format, D2D1_RECT_F rect,
               D2D1_COLOR_F color);
    void Bitmap(ID2D1Bitmap *bitmap, D2D1_RECT_F rect);
    void PushClip(D2D1_RECT_F rect);
    void PopClip();
    // Smooth-edged; costs a layer.
    void PushRoundedClip(D2D1_RECT_F rect, float radius);
    void PopRoundedClip();
    void PushOffset(float x, float y);
    void PopOffset();
    // Applies `transform` before whatever transform is already in place.
    void PushTransform(const D2D1_MATRIX_3X2_F &transform);
    void PopTransform();
    void PushOpacity(float opacity);
    void PopOpacity();

private:
    ID2D1SolidColorBrush *Brush(D2D1_COLOR_F color);

    ID2D1DeviceContext *_context;
    float _dpi;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> _brush;
    std::vector<D2D1_MATRIX_3X2_F> _transforms;
    // Whether each PushOpacity pushed a layer.
    std::vector<bool> _layers;
};

} // namespace MacishType::Windows
