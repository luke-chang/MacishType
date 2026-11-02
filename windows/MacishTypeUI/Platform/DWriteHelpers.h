#pragma once

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <string>
#include <utility>

#include "../../Common/HostLocale.h"

namespace MacishType::Windows {

// A text format in the IME's locale, at `size` in the drawing context's
// DIPs. A failure leaves `format` as it was.
inline bool MakeTextFormat(IDWriteFactory *dwrite, const wchar_t *family,
                           DWRITE_FONT_WEIGHT weight, float size,
                           Microsoft::WRL::ComPtr<IDWriteTextFormat> &format) {
    Microsoft::WRL::ComPtr<IDWriteTextFormat> made;
    if (FAILED(dwrite->CreateTextFormat(
            family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, size, c_HostLocale, &made))) {
        return false;
    }
    format = std::move(made);
    return true;
}

// The width of the text on one line, trailing whitespace included.
inline float MeasureTextWidth(IDWriteFactory *dwrite, IDWriteTextFormat *format,
                              const std::wstring &text) {
    if (text.empty()) {
        return 0.0f;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text.c_str(),
                                        static_cast<UINT32>(text.size()),
                                        format, 1e6f, 1e6f, &layout))) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics = {};
    layout->GetMetrics(&metrics);
    return metrics.widthIncludingTrailingWhitespace;
}

// Ink bounds of a string in DIPs, relative to the layout origin. DWrite
// reports them as overhang past the layout box, negative when the ink stops
// short of an edge.
inline bool InkBox(IDWriteFactory *dwrite, IDWriteTextFormat *format,
                   const std::wstring &text, D2D1_RECT_F *ink) {
    constexpr float c_Box = 1000.0f;
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (text.empty() ||
        FAILED(dwrite->CreateTextLayout(text.c_str(),
                                        static_cast<UINT32>(text.size()),
                                        format, c_Box, c_Box, &layout))) {
        return false;
    }
    DWRITE_OVERHANG_METRICS overhang = {};
    if (FAILED(layout->GetOverhangMetrics(&overhang))) {
        return false;
    }
    *ink = D2D1::RectF(-overhang.left, -overhang.top, c_Box + overhang.right,
                       c_Box + overhang.bottom);
    return ink->right > ink->left && ink->bottom > ink->top;
}

} // namespace MacishType::Windows
