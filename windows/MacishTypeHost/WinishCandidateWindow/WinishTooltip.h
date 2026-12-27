#pragma once

#include <windows.h>

#include <dwrite.h>
#include <wrl/client.h>

#include <string>

#include "../../MacishTypeUI/Platform/WindowComposition.h"
#include "WinishTheme.h"

namespace MacishType::Windows {

// One tooltip flyout: a mouse-transparent, never-activated popup owned by
// the candidate panel, which computes its placement and times its fades.
// Rendering uses the UI thread's devices; the tooltip owns only its window,
// swap chain, and composition target.
class WinishTooltip {
public:
    ~WinishTooltip();

    // Measures `text` at `format`; the visible flyout is the text plus its
    // paddings.
    static float VisibleWidth(IDWriteTextFormat *format,
                              const std::wstring &text, float scale);

    // Positions and presents `text` in `format`, a TrimToOneLine one, with
    // the flyout's visible top-left at `topLeft` and its visible size `size`
    // (physical screen pixels); text too long for it is trimmed. `shadows`
    // follows the effects.
    bool Show(IDWriteTextFormat *format, HWND owner, std::wstring text,
              float scale, D2D1_SIZE_F size, const ThemeColors &theme,
              bool shadows, POINT topLeft);
    // Presents the current text. False when no frame was presented.
    bool Render(const ThemeColors &theme, bool shadows);
    // Runs the whole flyout's opacity to `to` on the compositor from wherever
    // it stands, linearly, over the share of the fade time the span from
    // `from` covers.
    void Fade(float from, float to);
    // Unlike Show, leaves the text and size untouched.
    void MoveTo(POINT topLeft);
    float ShownWidth() const { return _visibleWidth; }
    void Hide();

private:
    void EnsureWindow(HWND owner);
    bool EnsureComposition();
    void ResetOpacity();
    void Draw(const ThemeColors &theme, bool shadows);
    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);

    HWND _window = nullptr;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> _format;
    std::wstring _text;
    float _scale = 1.0f;
    float _visibleWidth = 0.0f;
    float _visibleHeight = 0.0f;
    SIZE _windowSize = {};
    WindowComposition _composition;
};

} // namespace MacishType::Windows
