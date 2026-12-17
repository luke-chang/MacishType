#include "Theme.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <unordered_map>

#include "../Platform/D2DDevices.h"
#include "../Platform/DWriteHelpers.h"
#include "../Platform/SystemTheme.h"
#include "../UIStrings.h"

namespace MacishType::Windows::Look {

namespace {

using Microsoft::WRL::ComPtr;

struct Theme {
    bool dark = false;
    bool highContrast = false;
    Palette colors{};
    // By language, made as text first asks for them.
    std::map<std::wstring, Fonts, std::less<>> fonts;
    std::unordered_map<UINT, HFONT> editFonts;
};

Theme &TheTheme() {
    static Theme theme;
    return theme;
}

D2D1_COLOR_F Rgba(int red, int green, int blue, float alpha) {
    return D2D1::ColorF(red / 255.0f, green / 255.0f, blue / 255.0f, alpha);
}

D2D1_COLOR_F FromUI(winrt::Windows::UI::Color color, float alpha = 1.0f) {
    return Rgba(color.R, color.G, color.B, alpha);
}

// XAML's default line stacking: a line is never shorter than the primary
// font's own, and the height a style adds goes above the text. The font's
// line is measured on a line of Latin text, which it draws itself.
void StackLikeXaml(IDWriteTextFormat *format, float lineHeight) {
    // Unmeasured, a format with no line height of its own takes the line
    // most fonts have, 4/3 of the size.
    float height =
        lineHeight > 0 ? lineHeight : format->GetFontSize() * 4 / 3;
    float descent = height * 0.2f;
    ComPtr<IDWriteTextLayout> sample =
        MakeLayout(UIDevices().dwrite.Get(), L"x", format, 1000);
    DWRITE_LINE_METRICS line{};
    UINT32 lines = 0;
    if (sample != nullptr &&
        SUCCEEDED(sample->GetLineMetrics(&line, 1, &lines)) && lines == 1) {
        descent = line.height - line.baseline;
        height = std::max(lineHeight, line.height);
    }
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
    p.controlAlt = p.controlAltHover = p.controlAltPressed = p.inputActive =
        s.buttonFace;
    p.subtleHover = p.subtlePressed = s.highlight;
    p.divider = s.windowText;
    p.solidBackground = s.window;
    // As InfoBar maps both severities.
    p.critical = p.attention = s.highlight;
    p.criticalBackground = p.attentionBackground = s.window;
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

// None when DirectWrite turns the language down.
std::optional<Fonts> MakeFonts(const std::wstring &language) {
    Fonts fonts;
    bool made = true;
    auto make = [&](const wchar_t *family, DWRITE_FONT_WEIGHT weight,
                    float size, ComPtr<IDWriteTextFormat> &out) {
        made = MakeAxisTextFormat(UIDevices().dwrite.Get(), family, weight,
                                  size, language.c_str(), out) &&
               made;
    };
    make(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_NORMAL, 14, fonts.body);
    make(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_SEMI_BOLD, 14,
         fonts.bodyStrong);
    make(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_NORMAL, 12,
         fonts.caption);
    make(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_NORMAL, 14, fonts.text);
    make(L"Segoe UI Variable Text", DWRITE_FONT_WEIGHT_SEMI_BOLD, 14,
         fonts.textStrong);
    make(L"Segoe UI Variable Display", DWRITE_FONT_WEIGHT_SEMI_BOLD, 28,
         fonts.title);
    make(L"Segoe UI Variable Display", DWRITE_FONT_WEIGHT_SEMI_BOLD, 20,
         fonts.subtitle);
    make(L"Consolas", DWRITE_FONT_WEIGHT_NORMAL, 14, fonts.code);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 8, fonts.glyph8);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 10, fonts.glyph10);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 12, fonts.glyph12);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 14, fonts.glyph14);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 16, fonts.glyph16);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 20, fonts.glyph20);
    make(L"Segoe Fluent Icons", DWRITE_FONT_WEIGHT_NORMAL, 32, fonts.glyph32);
    make(L"Microsoft JhengHei UI", DWRITE_FONT_WEIGHT_NORMAL, 17, fonts.badge);
    if (!made) {
        return std::nullopt;
    }
    for (auto *format :
         {fonts.glyph8.Get(), fonts.glyph10.Get(), fonts.glyph12.Get(),
          fonts.glyph14.Get(), fonts.glyph16.Get(), fonts.glyph20.Get(),
          fonts.glyph32.Get(), fonts.badge.Get()}) {
        format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    for (auto *format :
         {fonts.body.Get(), fonts.bodyStrong.Get(), fonts.caption.Get(),
          fonts.title.Get(), fonts.subtitle.Get(), fonts.code.Get(),
          fonts.text.Get(), fonts.textStrong.Get()}) {
        format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }
    StackLikeXaml(fonts.body.Get(), 20);
    StackLikeXaml(fonts.bodyStrong.Get(), 20);
    StackLikeXaml(fonts.caption.Get(), 16);
    StackLikeXaml(fonts.title.Get(), 36);
    StackLikeXaml(fonts.subtitle.Get(), 28);
    StackLikeXaml(fonts.code.Get(), 20);
    StackLikeXaml(fonts.text.Get(), 0);
    StackLikeXaml(fonts.textStrong.Get(), 0);
    return fonts;
}

} // namespace

void Refresh() {
    Theme &theme = TheTheme();
    theme.dark = !AppsUseLightTheme();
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
        p.controlAltPressed = Rgba(255, 255, 255, 0.0698f);
        p.inputActive = Rgba(30, 30, 30, 0.7f);
        p.subtleHover = Rgba(255, 255, 255, 0.0605f);
        p.subtlePressed = Rgba(255, 255, 255, 0.0419f);
        p.divider = Rgba(255, 255, 255, 0.0837f);
        p.critical = Rgba(0xFF, 0x99, 0xA4, 1.0f);
        p.criticalBackground = Rgba(0x44, 0x27, 0x26, 1.0f);
        p.attention =
            FromUI(settings.GetColorValue(UIColorType::AccentLight2));
        p.attentionBackground = Rgba(255, 255, 255, 0.0314f);
        p.focusOuter = Rgba(255, 255, 255, 1.0f);
        p.focusInner = Rgba(0, 0, 0, 0.7f);
        p.accent = FromUI(settings.GetColorValue(UIColorType::AccentLight2));
        p.accentText =
            FromUI(settings.GetColorValue(UIColorType::AccentLight3));
        p.textOnAccent = Rgba(0, 0, 0, 1.0f);
        p.scrollThumb = Rgba(255, 255, 255, 0.545f);
        p.solidBackground = Rgba(0x20, 0x20, 0x20, 1.0f);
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
        p.controlAltPressed = Rgba(0, 0, 0, 0.0924f);
        p.inputActive = Rgba(255, 255, 255, 1.0f);
        p.subtleHover = Rgba(0, 0, 0, 0.0373f);
        p.subtlePressed = Rgba(0, 0, 0, 0.0241f);
        p.divider = Rgba(0, 0, 0, 0.0803f);
        p.critical = Rgba(0xC4, 0x2B, 0x1C, 1.0f);
        p.criticalBackground = Rgba(0xFD, 0xE7, 0xE9, 1.0f);
        p.attention = FromUI(settings.GetColorValue(UIColorType::Accent));
        p.attentionBackground = Rgba(0xF6, 0xF6, 0xF6, 0.502f);
        p.focusOuter = Rgba(0, 0, 0, 0.894f);
        p.focusInner = Rgba(255, 255, 255, 1.0f);
        p.accent = FromUI(settings.GetColorValue(UIColorType::AccentDark1));
        p.accentText = FromUI(settings.GetColorValue(UIColorType::AccentDark2));
        p.textOnAccent = Rgba(255, 255, 255, 1.0f);
        p.scrollThumb = Rgba(0, 0, 0, 0.447f);
        p.solidBackground = Rgba(0xF3, 0xF3, 0xF3, 1.0f);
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

bool Dark() { return TheTheme().dark; }

bool HighContrast() { return TheTheme().highContrast; }

const Palette &Colors() { return TheTheme().colors; }

const Fonts &Font(std::wstring_view language) {
    if (language.empty()) {
        language = UILanguage();
    }
    auto &fonts = TheTheme().fonts;
    auto found = fonts.find(language);
    if (found == fonts.end()) {
        std::wstring name(language);
        std::optional<Fonts> made = MakeFonts(name);
        if (!made && name != UILanguage()) {
            // Text in a language DirectWrite turns down is drawn as the
            // UI's.
            made = Font();
        }
        found = fonts.emplace(name, made.value_or(Fonts{})).first;
    }
    return found->second;
}

HFONT EditFont(UINT dpi) {
    HFONT &font = TheTheme().editFonts[dpi];
    if (font == nullptr) {
        font = CreateFontW(-MulDiv(14, static_cast<int>(dpi), 96), 0, 0, 0,
                           FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           ANTIALIASED_QUALITY, DEFAULT_PITCH,
                           L"Segoe UI Variable Text");
    }
    return font;
}

} // namespace MacishType::Windows::Look
