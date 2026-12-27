#pragma once

#include <d2d1_1.h>
#include <dwrite_3.h>
#include <wrl/client.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

namespace MacishType::Windows {

// A text format at `size` in the drawing context's DIPs, for text in
// `locale`, which picks the font fallback's CJK glyphs. A failure leaves
// `format` as it was.
inline bool MakeTextFormat(IDWriteFactory *dwrite, const wchar_t *family,
                           DWRITE_FONT_WEIGHT weight, float size,
                           const wchar_t *locale,
                           Microsoft::WRL::ComPtr<IDWriteTextFormat> &format) {
    Microsoft::WRL::ComPtr<IDWriteTextFormat> made;
    if (FAILED(dwrite->CreateTextFormat(
            family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL, size, locale, &made))) {
        return false;
    }
    format = std::move(made);
    return true;
}

// As MakeTextFormat, with the weight a value on the font's weight axis, as
// XAML gives it: a fallback font that lacks the weight, such as a CJK one
// under semibold, then draws its regular face emboldened instead of its
// bold one.
inline bool
MakeAxisTextFormat(IDWriteFactory *dwrite, const wchar_t *family,
                   DWRITE_FONT_WEIGHT weight, float size, const wchar_t *locale,
                   Microsoft::WRL::ComPtr<IDWriteTextFormat> &format) {
    Microsoft::WRL::ComPtr<IDWriteFactory6> factory;
    Microsoft::WRL::ComPtr<IDWriteTextFormat3> made;
    DWRITE_FONT_AXIS_VALUE axis{DWRITE_FONT_AXIS_TAG_WEIGHT,
                                static_cast<float>(weight)};
    if (FAILED(dwrite->QueryInterface(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateTextFormat(family, nullptr, &axis, 1, size,
                                         locale, &made))) {
        return false;
    }
    format = std::move(made);
    return true;
}

// A stretch of a text in another language than its format's, such as an
// engine's name in a sentence of the UI; no run when the range is empty.
struct LanguageRun {
    DWRITE_TEXT_RANGE range{};
    std::wstring language;
};

inline void ApplyRun(IDWriteTextLayout *layout, const LanguageRun &run) {
    if (layout != nullptr && run.range.length > 0) {
        layout->SetLocaleName(run.language.c_str(), run.range);
    }
}

// The width of the layout's widest line, trailing whitespace included; 0
// for none.
inline float LayoutWidth(IDWriteTextLayout *layout) {
    DWRITE_TEXT_METRICS metrics = {};
    if (layout != nullptr) {
        layout->GetMetrics(&metrics);
    }
    return metrics.widthIncludingTrailingWhitespace;
}

// The width of the text on one line, trailing whitespace included.
inline float MeasureTextWidth(IDWriteFactory *dwrite, IDWriteTextFormat *format,
                              std::wstring_view text,
                              const LanguageRun &run = {}) {
    if (text.empty()) {
        return 0.0f;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite->CreateTextLayout(text.data(),
                                        static_cast<UINT32>(text.size()),
                                        format, 1e6f, 1e6f, &layout))) {
        return 0.0f;
    }
    ApplyRun(layout.Get(), run);
    return LayoutWidth(layout.Get());
}

// The text laid out `width` wide, wrapping as the format says.
inline Microsoft::WRL::ComPtr<IDWriteTextLayout>
MakeLayout(IDWriteFactory *dwrite, std::wstring_view text,
           IDWriteTextFormat *format, float width) {
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    dwrite->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()),
                             format, std::max(width, 1.0f), 10000.0f, &layout);
    return layout;
}

// The text wrapped at `width`; none for no text.
inline Microsoft::WRL::ComPtr<IDWriteTextLayout>
WrappedLayout(IDWriteFactory *dwrite, std::wstring_view text,
              IDWriteTextFormat *format, float width) {
    if (text.empty()) {
        return nullptr;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout =
        MakeLayout(dwrite, text, format, width);
    if (layout != nullptr) {
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    }
    return layout;
}

// Has text in `format` stay on one line, cut with an ellipsis where it runs
// out of room.
inline void TrimToOneLine(IDWriteFactory *dwrite, IDWriteTextFormat *format) {
    DWRITE_TRIMMING trimming = {DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    Microsoft::WRL::ComPtr<IDWriteInlineObject> ellipsis;
    dwrite->CreateEllipsisTrimmingSign(format, &ellipsis);
    format->SetTrimming(&trimming, ellipsis.Get());
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
}

// The text on one line at most `maxWidth` wide, in a TrimToOneLine format.
inline Microsoft::WRL::ComPtr<IDWriteTextLayout>
OneLineLayout(IDWriteFactory *dwrite, std::wstring_view text,
              IDWriteTextFormat *format, float maxWidth) {
    // The width comes back out of sums of measured ones, and DirectWrite
    // trims anything a rounding error short; this much slack is far below a
    // pixel.
    constexpr float c_TrimSlack = 0.01f;
    return MakeLayout(dwrite, text, format, maxWidth + c_TrimSlack);
}

// The height a layout takes; 0 for none.
inline float LayoutHeight(IDWriteTextLayout *layout) {
    if (layout == nullptr) {
        return 0;
    }
    DWRITE_TEXT_METRICS metrics = {};
    layout->GetMetrics(&metrics);
    return metrics.height;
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
