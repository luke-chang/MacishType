#include "App.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <algorithm>
#include <cmath>

#include "../MacishTypeUI/Platform/SystemTheme.h"
#include "Harness.h"

namespace MacishType::Windows {

namespace {

D2D1_COLOR_F Rgba(int red, int green, int blue, float alpha) {
    return D2D1::ColorF(red / 255.0f, green / 255.0f, blue / 255.0f, alpha);
}

D2D1_COLOR_F FromUI(winrt::Windows::UI::Color color, float alpha = 1.0f) {
    return Rgba(color.R, color.G, color.B, alpha);
}

// XAML's default line stacking: a line is never shorter than the primary
// font's ascent plus descent, and the height a style adds goes above the text.
void StackLikeXaml(IDWriteTextFormat *format, float lineHeight) {
    float ascent = lineHeight * 0.8f;
    float descent = lineHeight * 0.2f;
    ComPtr<IDWriteFontCollection> collection;
    format->GetFontCollection(&collection);
    if (collection == nullptr) {
        UIDevices().dwrite->GetSystemFontCollection(&collection);
    }
    wchar_t family[LF_FACESIZE];
    UINT32 index = 0;
    BOOL exists = FALSE;
    ComPtr<IDWriteFontFamily> fontFamily;
    ComPtr<IDWriteFont> font;
    if (SUCCEEDED(format->GetFontFamilyName(family, LF_FACESIZE)) &&
        SUCCEEDED(collection->FindFamilyName(family, &index, &exists)) &&
        exists && SUCCEEDED(collection->GetFontFamily(index, &fontFamily)) &&
        SUCCEEDED(fontFamily->GetFirstMatchingFont(
            format->GetFontWeight(), format->GetFontStretch(),
            format->GetFontStyle(), &font))) {
        DWRITE_FONT_METRICS metrics;
        font->GetMetrics(&metrics);
        float scale = format->GetFontSize() / metrics.designUnitsPerEm;
        ascent = metrics.ascent * scale;
        descent = metrics.descent * scale;
    }
    float height = std::max(lineHeight, ascent + descent);
    format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, height,
                           height - descent);
}

D2D1_COLOR_F SystemColor(int index) { return D2D1::ColorF(SysColor(index)); }

COLORREF ToColorRef(D2D1_COLOR_F color) {
    auto channel = [](float value) {
        return static_cast<BYTE>(std::lround(value * 255));
    };
    return RGB(channel(color.r), channel(color.g), channel(color.b));
}

// The base colors under a high contrast theme, as WinUI maps its theme
// resources onto the system colors. Controls whose states map otherwise
// draw those from the system colors themselves.
void ApplyHighContrast(Palette &p) {
    const SystemColors &s = p.system;
    p.textPrimary = p.textSecondary = p.textTertiary = s.windowText;
    p.textDisabled = s.grayText;
    p.cardBackground = p.cardBackgroundHover = p.cardBackgroundSolid = s.window;
    p.cardStroke = s.windowText;
    p.controlFill = p.controlFillHover = p.controlFillPressed = s.buttonFace;
    p.controlStroke = p.controlStrokeBottom = p.controlStrong = s.buttonText;
    p.controlAlt = p.controlAltHover = p.inputActive = s.buttonFace;
    p.subtleHover = p.subtlePressed = s.highlight;
    p.divider = s.windowText;
    p.critical = s.windowText;
    p.criticalBackground = s.window;
    p.focusOuter = s.windowText;
    p.focusInner = s.window;
    p.accent = p.accentSecondary = p.accentTertiary = s.highlight;
    p.accentText = s.hotlight;
    p.textOnAccent = s.highlightText;
    p.scrollThumb = s.buttonText;
    p.controlFillDisabled = s.buttonFace;
    p.controlStrongFillDisabled = p.controlStrongStrokeDisabled =
        p.accentDisabled = s.grayText;
    p.textOnAccentDisabled = s.window;
    p.editText = ToColorRef(s.buttonText);
    p.editBackground = p.editBackgroundFocused = p.editBackgroundDisabled =
        ToColorRef(s.buttonFace);
    p.editPlaceholder = ToColorRef(s.windowText);
    p.editTextDisabled = ToColorRef(s.grayText);
}

} // namespace

void LoadTheme() {
    Theme &theme = TheTheme();
    const std::wstring &forced = TheHarness().theme;
    theme.dark = forced == L"dark" || (forced.empty() && !AppsUseLightTheme());
    winrt::Windows::UI::ViewManagement::UISettings settings;
    using winrt::Windows::UI::ViewManagement::UIColorType;
    Palette &p = theme.colors;
    if (theme.dark) {
        p.textPrimary = Rgba(255, 255, 255, 1.0f);
        p.textSecondary = Rgba(255, 255, 255, 0.786f);
        p.textTertiary = Rgba(255, 255, 255, 0.545f);
        p.textDisabled = Rgba(255, 255, 255, 0.363f);
        p.cardBackground = Rgba(255, 255, 255, 0.0512f);
        p.cardBackgroundHover = Rgba(255, 255, 255, 0.0837f);
        p.cardBackgroundSolid = Rgba(0x2B, 0x2B, 0x2B, 1.0f);
        p.cardStroke = Rgba(0, 0, 0, 0.1f);
        p.controlFill = Rgba(255, 255, 255, 0.0605f);
        p.controlFillHover = Rgba(255, 255, 255, 0.0837f);
        p.controlFillPressed = Rgba(255, 255, 255, 0.0326f);
        p.controlStroke = Rgba(255, 255, 255, 0.0698f);
        p.controlStrokeBottom = Rgba(255, 255, 255, 0.0698f);
        p.controlStrong = Rgba(255, 255, 255, 0.545f);
        p.controlAlt = Rgba(0, 0, 0, 0.1f);
        p.controlAltHover = Rgba(255, 255, 255, 0.0419f);
        p.inputActive = Rgba(30, 30, 30, 0.7f);
        p.subtleHover = Rgba(255, 255, 255, 0.0605f);
        p.subtlePressed = Rgba(255, 255, 255, 0.0419f);
        p.divider = Rgba(255, 255, 255, 0.0837f);
        p.critical = Rgba(0xFF, 0x99, 0xA4, 1.0f);
        p.criticalBackground = Rgba(0x44, 0x27, 0x26, 1.0f);
        p.focusOuter = Rgba(255, 255, 255, 1.0f);
        p.focusInner = Rgba(0, 0, 0, 0.7f);
        p.accent = FromUI(settings.GetColorValue(UIColorType::AccentLight2));
        p.accentText =
            FromUI(settings.GetColorValue(UIColorType::AccentLight3));
        p.textOnAccent = Rgba(0, 0, 0, 1.0f);
        p.scrollThumb = Rgba(255, 255, 255, 0.545f);
        p.editText = RGB(0xFF, 0xFF, 0xFF);
        p.editBackground = RGB(0x37, 0x37, 0x37);
        p.editBackgroundFocused = RGB(0x22, 0x22, 0x22);
        p.editPlaceholder = RGB(0xD4, 0xD4, 0xD4);
        p.controlFillDisabled = Rgba(255, 255, 255, 0.043f);
        p.controlStrongFillDisabled = Rgba(255, 255, 255, 0.247f);
        p.controlStrongStrokeDisabled = Rgba(255, 255, 255, 0.157f);
        p.accentDisabled = Rgba(255, 255, 255, 0.157f);
        p.textOnAccentDisabled = Rgba(255, 255, 255, 0.529f);
        p.editTextDisabled = RGB(0x7B, 0x7B, 0x7B);
        p.editBackgroundDisabled = RGB(0x30, 0x30, 0x30);
    } else {
        p.textPrimary = Rgba(0, 0, 0, 0.894f);
        p.textSecondary = Rgba(0, 0, 0, 0.62f);
        p.textTertiary = Rgba(0, 0, 0, 0.447f);
        p.textDisabled = Rgba(0, 0, 0, 0.361f);
        p.cardBackground = Rgba(255, 255, 255, 0.7f);
        p.cardBackgroundHover = Rgba(249, 249, 249, 0.5f);
        p.cardBackgroundSolid = Rgba(0xFB, 0xFB, 0xFB, 1.0f);
        p.cardStroke = Rgba(0, 0, 0, 0.0578f);
        p.controlFill = Rgba(255, 255, 255, 0.7f);
        p.controlFillHover = Rgba(249, 249, 249, 0.5f);
        p.controlFillPressed = Rgba(249, 249, 249, 0.3f);
        p.controlStroke = Rgba(0, 0, 0, 0.0578f);
        p.controlStrokeBottom = Rgba(0, 0, 0, 0.1622f);
        p.controlStrong = Rgba(0, 0, 0, 0.447f);
        p.controlAlt = Rgba(0, 0, 0, 0.0241f);
        p.controlAltHover = Rgba(0, 0, 0, 0.0578f);
        p.inputActive = Rgba(255, 255, 255, 1.0f);
        p.subtleHover = Rgba(0, 0, 0, 0.0373f);
        p.subtlePressed = Rgba(0, 0, 0, 0.0241f);
        p.divider = Rgba(0, 0, 0, 0.0803f);
        p.critical = Rgba(0xC4, 0x2B, 0x1C, 1.0f);
        p.criticalBackground = Rgba(0xFD, 0xE7, 0xE9, 1.0f);
        p.focusOuter = Rgba(0, 0, 0, 0.894f);
        p.focusInner = Rgba(255, 255, 255, 1.0f);
        p.accent = FromUI(settings.GetColorValue(UIColorType::AccentDark1));
        p.accentText = FromUI(settings.GetColorValue(UIColorType::AccentDark2));
        p.textOnAccent = Rgba(255, 255, 255, 1.0f);
        p.scrollThumb = Rgba(0, 0, 0, 0.447f);
        p.editText = RGB(0x1B, 0x1B, 0x1B);
        p.editBackground = RGB(0xFE, 0xFE, 0xFE);
        p.editBackgroundFocused = RGB(0xFF, 0xFF, 0xFF);
        p.editPlaceholder = RGB(0x61, 0x61, 0x61);
        p.controlFillDisabled = Rgba(249, 249, 249, 0.302f);
        p.controlStrongFillDisabled = Rgba(0, 0, 0, 0.318f);
        p.controlStrongStrokeDisabled = Rgba(0, 0, 0, 0.216f);
        p.accentDisabled = Rgba(0, 0, 0, 0.216f);
        p.textOnAccentDisabled = Rgba(255, 255, 255, 1.0f);
        p.editTextDisabled = RGB(0xA0, 0xA0, 0xA0);
        p.editBackgroundDisabled = RGB(0xFA, 0xFA, 0xFC);
    }
    p.accentSecondary = D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b, 0.9f);
    p.accentTertiary = D2D1::ColorF(p.accent.r, p.accent.g, p.accent.b, 0.8f);
    theme.highContrast = HighContrastOn();
    p.system = {
        SystemColor(COLOR_WINDOW),        SystemColor(COLOR_WINDOWTEXT),
        SystemColor(COLOR_HIGHLIGHT),     SystemColor(COLOR_HIGHLIGHTTEXT),
        SystemColor(COLOR_HOTLIGHT),      SystemColor(COLOR_GRAYTEXT),
        SystemColor(COLOR_BTNFACE),       SystemColor(COLOR_BTNTEXT),
        SystemColor(COLOR_ACTIVECAPTION), SystemColor(COLOR_INACTIVECAPTION)};
    if (theme.highContrast) {
        ApplyHighContrast(p);
    }
}

bool HighContrast() { return TheTheme().highContrast; }

ContrastLook ButtonContrastLook(bool accent, bool hovered, bool pressed,
                                bool enabled) {
    const SystemColors &s = Colors().system;
    if (!enabled) {
        return {s.buttonFace, s.grayText, s.grayText};
    }
    if (accent) {
        if (pressed) {
            return {s.buttonFace, s.highlight, s.highlight};
        }
        return hovered
                   ? ContrastLook{s.buttonText, s.highlight, s.buttonFace}
                   : ContrastLook{s.highlight, s.highlight, s.highlightText};
    }
    if (pressed) {
        return {s.highlightText, s.highlightText, s.highlight};
    }
    return hovered ? ContrastLook{s.highlightText, s.highlight, s.highlight}
                   : ContrastLook{s.buttonFace, s.buttonText, s.buttonText};
}

void ContrastFrame(Canvas &canvas, D2D1_RECT_F rect, float radius,
                   const ContrastLook &look) {
    canvas.FillRounded(rect, radius, look.fill);
    canvas.StrokeRounded(rect, radius, look.stroke, TheApp().window->Scale());
}

void ControlFrame(Canvas &canvas, D2D1_RECT_F rect, D2D1_COLOR_F fill,
                  bool active) {
    const Palette &colors = TheTheme().colors;
    canvas.FillRounded(rect, 4, active ? fill : colors.controlFillDisabled);
    canvas.StrokeRounded(rect, 4, colors.controlStroke);
    if (active) {
        float pixel = 1 / TheApp().window->Scale();
        canvas.Fill(D2D1::RectF(rect.left + 3, rect.bottom - pixel,
                                rect.right - 3, rect.bottom),
                    colors.controlStrokeBottom);
    }
}

void SubtleFill(Canvas &canvas, D2D1_RECT_F rect, bool pressed, bool hovered) {
    const Palette &colors = Colors();
    if (pressed) {
        canvas.FillRounded(rect, 4, colors.subtlePressed);
    } else if (hovered) {
        canvas.FillRounded(rect, 4, colors.subtleHover);
    }
}

void DrawFocusRing(Canvas &canvas, D2D1_RECT_F rect, float radius,
                   float innerRadius) {
    Theme &theme = TheTheme();
    float scale = TheApp().window->Scale();
    canvas.StrokeRounded(D2D1::RectF(rect.left - 3, rect.top - 3,
                                     rect.right + 3, rect.bottom + 3),
                         radius + 3, theme.colors.focusOuter, 2 * scale);
    canvas.StrokeRounded(D2D1::RectF(rect.left - 1, rect.top - 1,
                                     rect.right + 1, rect.bottom + 1),
                         innerRadius, theme.colors.focusInner, scale);
}

void DrawFocusWithin(Canvas &canvas, const Widget *scope) {
    Window *window = scope->OwnerWindow();
    if (Widget *focused =
            window != nullptr ? window->FocusRingTarget(scope) : nullptr) {
        DrawFocusRing(canvas, focused->FocusBounds(), focused->FocusRadius());
    }
}

void CreateFonts(UINT dpi) {
    Theme &theme = TheTheme();
    auto make = [&](const wchar_t *family, DWRITE_FONT_WEIGHT weight,
                    float size, ComPtr<IDWriteTextFormat> &out) {
        MakeTextFormat(UIDevices().dwrite.Get(), family, weight, size, out);
    };
    make(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_NORMAL, 14,
         theme.fonts.body);
    make(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_SEMI_BOLD, 14,
         theme.fonts.bodyStrong);
    make(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_NORMAL, 12,
         theme.fonts.caption);
    make(L"Segoe UI Variable Display", DWRITE_FONT_WEIGHT_SEMI_BOLD, 28,
         theme.fonts.title);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 8,
         theme.fonts.glyph8);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 10,
         theme.fonts.glyph10);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 12,
         theme.fonts.glyph12);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 14,
         theme.fonts.glyph14);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 16,
         theme.fonts.glyph16);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 20,
         theme.fonts.glyph20);
    make(L"Microsoft JhengHei UI", DWRITE_FONT_WEIGHT_NORMAL, 17,
         theme.fonts.badge);
    for (auto *format : {theme.fonts.glyph8.Get(), theme.fonts.glyph10.Get(),
                         theme.fonts.glyph12.Get(), theme.fonts.glyph14.Get(),
                         theme.fonts.glyph16.Get(), theme.fonts.glyph20.Get(),
                         theme.fonts.badge.Get()}) {
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    for (auto *format : {theme.fonts.body.Get(), theme.fonts.bodyStrong.Get(),
                         theme.fonts.caption.Get(), theme.fonts.title.Get()}) {
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    StackLikeXaml(theme.fonts.body.Get(), 20);
    StackLikeXaml(theme.fonts.bodyStrong.Get(), 20);
    StackLikeXaml(theme.fonts.caption.Get(), 16);
    StackLikeXaml(theme.fonts.title.Get(), 36);

    if (theme.editFont) {
        DeleteObject(theme.editFont);
    }
    theme.editFont = CreateFontW(
        -MulDiv(14, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE,
        FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI Variable Text");
}

Theme &TheTheme() {
    static Theme theme;
    return theme;
}

} // namespace MacishType::Windows
