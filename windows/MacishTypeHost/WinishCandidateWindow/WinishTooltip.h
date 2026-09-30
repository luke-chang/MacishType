#pragma once

#include <windows.h>

#include <dwrite.h>

#include <string>

#include "../D2DDevices.h"
#include "../WindowComposition.h"
#include "WinishTheme.h"

namespace MacishType::Windows {

// One tooltip flyout: a mouse-transparent, never-activated popup owned by
// the candidate panel, which computes its placement and times its fades.
// Rendering borrows the panel's devices per call; the tooltip owns only
// its window, swap chain, and composition target.
class WinishTooltip {
public:
    ~WinishTooltip();

    // Measures `text` at `format` (the panel's 12px one); the visible flyout
    // is the text plus its paddings.
    static float VisibleWidth(const D2DDevices &devices,
                              IDWriteTextFormat *format,
                              const std::wstring &text, float scale);

    // Positions and presents `text` with the flyout's visible top-left at
    // `topLeft` (physical screen pixels).
    bool Show(const D2DDevices &devices, IDWriteTextFormat *format,
              HWND owner, std::wstring text, float scale,
              const ThemeColors &theme, POINT topLeft);
    // Re-presents the current text. False is a lost device.
    bool Render(const D2DDevices &devices, IDWriteTextFormat *format,
                const ThemeColors &theme);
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
    bool EnsureComposition(const D2DDevices &devices, SIZE size);
    void ResetOpacity();
    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);

    HWND _window = nullptr;
    std::wstring _text;
    float _scale = 1.0f;
    float _visibleWidth = 0.0f;
    float _visibleHeight = 0.0f;
    WindowComposition _composition;
};

} // namespace MacishType::Windows
