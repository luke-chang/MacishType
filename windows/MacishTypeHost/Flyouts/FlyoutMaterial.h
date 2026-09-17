#pragma once

#include <windows.h>

#include <unknwn.h>

#include <winrt/Windows.UI.Composition.h>

#include "FlyoutTheme.h"

namespace MacishType::Windows {

// Whether the backdrop blur is both available and wanted. Two signals have to
// agree: the compositor's (its capabilities for the window, absent when they
// could not be read and then taken as fast) and the user's transparency
// setting -- AreEffectsFast stays true with the setting off, so it cannot
// gate this on its own.
bool FlyoutEffectsFast(
    const winrt::Windows::UI::Composition::CompositionCapabilities
        &capabilities);

// The flyout's material: the host backdrop, its chroma scaled, taking a gray
// tone's brightness through a luminosity blend. The tint over it is painted
// by the D2D pass, so one brush serves the body and the footer.
winrt::Windows::UI::Composition::CompositionBrush
MakeFlyoutMaterial(const winrt::Windows::UI::Composition::Compositor &compositor,
                   const FlyoutTheme &theme);

} // namespace MacishType::Windows
