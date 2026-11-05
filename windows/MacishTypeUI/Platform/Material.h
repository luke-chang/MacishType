#pragma once

#include <windows.h>

#include <d2d1_1.h>
#include <unknwn.h>

#include <winrt/Windows.UI.Composition.h>

namespace MacishType::Windows {

// An acrylic recipe. The host backdrop's chroma is scaled by `saturation`,
// then a gray tone at `toneLevel` and `toneAlpha` is blended in by
// luminosity: the material takes the tone's brightness and keeps only the
// backdrop's hue and chroma, which is why it stays at its own gray over both
// black and white instead of following them.
struct MaterialRecipe {
    float toneLevel;
    float toneAlpha;
    float saturation;
};

// The WinUI menu flyout's surface, measured: the material over the host
// backdrop, the flat 0xRRGGBB panel without it, and the outline's black
// wash. The host's context menu and the settings app's flyouts draw it.
struct MenuSurface {
    MaterialRecipe material;
    UINT32 panel;
    float borderAlpha;
};
inline constexpr MenuSurface c_LightMenuSurface{
    {0.976f, 0.855f, 0.85f}, 0xF9F9F9, 15.0f / 255.0f};
inline constexpr MenuSurface c_DarkMenuSurface{
    {0.175f, 0.961f, 0.36f}, 0x2C2C2C, 51.0f / 255.0f};

// What a panel sits on: the material while effects are live, else a flat
// color.
struct MaterialBacking {
    MaterialRecipe material;
    D2D1_COLOR_F flat;
};

winrt::Windows::UI::Composition::CompositionBrush
MakeMaterial(const winrt::Windows::UI::Composition::Compositor &compositor,
             const MaterialRecipe &recipe);

} // namespace MacishType::Windows
