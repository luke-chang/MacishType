#pragma once

#include <windows.h>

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

winrt::Windows::UI::Composition::CompositionBrush
MakeMaterial(const winrt::Windows::UI::Composition::Compositor &compositor,
             const MaterialRecipe &recipe);

} // namespace MacishType::Windows
