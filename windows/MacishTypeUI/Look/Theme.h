#pragma once

#include <windows.h>

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <string_view>

namespace MacishType::Windows::Look {

// The system colors a high contrast theme sets, by the names WinUI's theme
// resources give them.
struct SystemColors {
    D2D1_COLOR_F window;
    D2D1_COLOR_F windowText;
    D2D1_COLOR_F highlight;
    D2D1_COLOR_F highlightText;
    D2D1_COLOR_F hotlight;
    D2D1_COLOR_F grayText;
    D2D1_COLOR_F buttonFace;
    D2D1_COLOR_F buttonText;
    // The window frame's, active and not.
    D2D1_COLOR_F activeCaption;
    D2D1_COLOR_F inactiveCaption;
};

// The theme's colors by WinUI's resource names; under high contrast they
// map onto the system colors as WinUI maps them.
struct Palette {
    D2D1_COLOR_F textPrimary;
    D2D1_COLOR_F textSecondary;
    D2D1_COLOR_F textTertiary;
    D2D1_COLOR_F textDisabled;
    D2D1_COLOR_F cardBackground;
    D2D1_COLOR_F cardBackgroundHover;
    D2D1_COLOR_F cardBackgroundSolid;
    D2D1_COLOR_F cardStroke;
    D2D1_COLOR_F controlFill;
    D2D1_COLOR_F controlFillHover;
    D2D1_COLOR_F controlFillPressed;
    D2D1_COLOR_F controlStroke;
    D2D1_COLOR_F controlStrokeBottom;
    D2D1_COLOR_F controlStrong;
    D2D1_COLOR_F controlAlt;
    D2D1_COLOR_F controlAltHover;
    D2D1_COLOR_F controlAltPressed;
    D2D1_COLOR_F inputActive;
    D2D1_COLOR_F subtleHover;
    D2D1_COLOR_F subtlePressed;
    D2D1_COLOR_F divider;
    D2D1_COLOR_F critical;
    D2D1_COLOR_F criticalBackground;
    D2D1_COLOR_F attention;
    D2D1_COLOR_F attentionBackground;
    D2D1_COLOR_F focusOuter;
    D2D1_COLOR_F focusInner;
    D2D1_COLOR_F accent;
    D2D1_COLOR_F accentSecondary;
    D2D1_COLOR_F accentTertiary;
    D2D1_COLOR_F accentText;
    D2D1_COLOR_F textOnAccent;
    D2D1_COLOR_F scrollThumb;
    D2D1_COLOR_F controlFillDisabled;
    D2D1_COLOR_F controlStrongFillDisabled;
    D2D1_COLOR_F controlStrongStrokeDisabled;
    D2D1_COLOR_F accentDisabled;
    D2D1_COLOR_F textOnAccentDisabled;
    // Solid surfaces over the page, such as an overlaid pane.
    D2D1_COLOR_F solidBackground;
    COLORREF editText;
    COLORREF editBackground;
    COLORREF editBackgroundFocused;
    COLORREF editPlaceholder;
    COLORREF editTextDisabled;
    COLORREF editBackgroundDisabled;
    SystemColors system;
};

struct Fonts {
    Microsoft::WRL::ComPtr<IDWriteTextFormat> body;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> bodyStrong;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> caption;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> title;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> subtitle;
    // 14 in a fixed width, on body's lines.
    Microsoft::WRL::ComPtr<IDWriteTextFormat> code;
    // 14 with no line height of their own, as a TextBlock with no style
    // stacks its lines.
    Microsoft::WRL::ComPtr<IDWriteTextFormat> text;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> textStrong;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> glyph8;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> glyph10;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> glyph12;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> glyph14;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> glyph16;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> glyph20;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> glyph32;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> badge;
};

// Reads the app mode, high contrast, the accent and the system colors. UI
// thread only, as every window of the process shares the look.
void Refresh();

bool Dark();
bool HighContrast();
const Palette &Colors();
// The text formats for text in `language`, a locale name; empty is the
// UI's.
const Fonts &Font(std::wstring_view language = {});
// The text boxes' GDI font at a DPI, kept for the process.
HFONT EditFont(UINT dpi);

} // namespace MacishType::Windows::Look
