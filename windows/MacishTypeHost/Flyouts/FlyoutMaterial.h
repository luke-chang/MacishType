#pragma once

#include <windows.h>

#include <unknwn.h>

#include <winrt/Windows.UI.Composition.h>

#include "FlyoutTheme.h"

namespace MacishType::Windows {

// The flyout's material: the host backdrop, its chroma scaled, taking a gray
// tone's brightness through a luminosity blend. The tint over it is painted
// by the D2D pass, so one brush serves the body and the footer.
winrt::Windows::UI::Composition::CompositionBrush
MakeFlyoutMaterial(const winrt::Windows::UI::Composition::Compositor &compositor,
                   const FlyoutTheme &theme);

} // namespace MacishType::Windows
