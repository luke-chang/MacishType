#include "Canvas.h"

#include <algorithm>

#include "D2DHelpers.h"
#include "ThreadGraphics.h"

namespace MacishType::Windows {

ID2D1SolidColorBrush *Canvas::Brush(D2D1_COLOR_F color) {
    if (_brush == nullptr) {
        _context->CreateSolidColorBrush(color, &_brush);
    } else {
        _brush->SetColor(color);
    }
    return _brush.Get();
}

void Canvas::FillRounded(D2D1_RECT_F rect, float radius, D2D1_COLOR_F color) {
    _context->FillRoundedRectangle(D2D1::RoundedRect(rect, radius, radius),
                                   Brush(color));
}

void Canvas::StrokeRounded(D2D1_RECT_F rect, float radius, D2D1_COLOR_F color,
                           float thickness) {
    float pixel = 96.0f / _dpi;
    float width = thickness * pixel;
    float inset = width / 2;
    D2D1_RECT_F inner = D2D1::RectF(rect.left + inset, rect.top + inset,
                                    rect.right - inset, rect.bottom - inset);
    _context->DrawRoundedRectangle(D2D1::RoundedRect(inner, radius, radius),
                                   Brush(color), width);
}

void Canvas::Fill(D2D1_RECT_F rect, D2D1_COLOR_F color) {
    _context->FillRectangle(rect, Brush(color));
}

void Canvas::FillEllipse(D2D1_POINT_2F center, float radiusX, float radiusY,
                         D2D1_COLOR_F color) {
    _context->FillEllipse(D2D1::Ellipse(center, radiusX, radiusY),
                          Brush(color));
}

void Canvas::Text(std::wstring_view text, IDWriteTextFormat *format,
                  D2D1_RECT_F rect, D2D1_COLOR_F color,
                  DWRITE_TEXT_ALIGNMENT alignment,
                  DWRITE_PARAGRAPH_ALIGNMENT paragraph,
                  const LanguageRun &run) {
    if (run.range.length > 0) {
        // DrawText's own layout, with the run's language set on it.
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        if (FAILED(UIDevices().dwrite->CreateTextLayout(
                text.data(), static_cast<UINT32>(text.size()), format,
                std::max(rect.right - rect.left, 0.0f),
                std::max(rect.bottom - rect.top, 0.0f), &layout))) {
            return;
        }
        layout->SetTextAlignment(alignment);
        layout->SetParagraphAlignment(paragraph);
        ApplyRun(layout.Get(), run);
        _context->DrawTextLayout(D2D1::Point2F(rect.left, rect.top),
                                 layout.Get(), Brush(color),
                                 D2D1_DRAW_TEXT_OPTIONS_CLIP);
        return;
    }
    format->SetTextAlignment(alignment);
    format->SetParagraphAlignment(paragraph);
    _context->DrawText(text.data(), static_cast<UINT32>(text.size()), format,
                       rect, Brush(color), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
}

void Canvas::Layout(IDWriteTextLayout *layout, D2D1_POINT_2F origin,
                    D2D1_COLOR_F color) {
    _context->DrawTextLayout(origin, layout, Brush(color));
}

void Canvas::Glyph(wchar_t glyph, IDWriteTextFormat *format, D2D1_RECT_F rect,
                   D2D1_COLOR_F color) {
    _context->DrawText(&glyph, 1, format, rect, Brush(color));
}

void Canvas::Bitmap(ID2D1Bitmap *bitmap, D2D1_RECT_F rect) {
    if (bitmap != nullptr) {
        _context->DrawBitmap(bitmap, rect, 1.0f,
                             D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
    }
}

void Canvas::PushClip(D2D1_RECT_F rect) {
    _context->PushAxisAlignedClip(rect, D2D1_ANTIALIAS_MODE_ALIASED);
}

void Canvas::PopClip() { _context->PopAxisAlignedClip(); }

void Canvas::PushRoundedClip(D2D1_RECT_F rect, float radius) {
    PushRoundedLayer(_context, D2D1::RoundedRect(rect, radius, radius));
}

void Canvas::PopRoundedClip() { _context->PopLayer(); }

void Canvas::PushOffset(float x, float y) {
    PushTransform(D2D1::Matrix3x2F::Translation(x, y));
}

void Canvas::PopOffset() { PopTransform(); }

void Canvas::PushTransform(const D2D1_MATRIX_3X2_F &transform) {
    D2D1::Matrix3x2F outer =
        _transforms.empty()
            ? D2D1::Matrix3x2F::Identity()
            : *D2D1::Matrix3x2F::ReinterpretBaseType(&_transforms.back());
    D2D1::Matrix3x2F total =
        *D2D1::Matrix3x2F::ReinterpretBaseType(&transform) * outer;
    _transforms.push_back(total);
    _context->SetTransform(total);
}

void Canvas::PopTransform() {
    _transforms.pop_back();
    _context->SetTransform(_transforms.empty() ? D2D1::Matrix3x2F::Identity()
                                               : _transforms.back());
}

// A layer costs a surface of its own, and at full opacity changes nothing.
void Canvas::PushOpacity(float opacity) {
    bool layer = opacity < 1;
    _layers.push_back(layer);
    if (layer) {
        _context->PushLayer(
            D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr,
                                   D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                   D2D1::IdentityMatrix(), opacity),
            nullptr);
    }
}

void Canvas::PopOpacity() {
    if (_layers.back()) {
        _context->PopLayer();
    }
    _layers.pop_back();
}

} // namespace MacishType::Windows
