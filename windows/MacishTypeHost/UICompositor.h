#pragma once

#include <unknwn.h>

#include <winrt/Windows.UI.Composition.h>

namespace MacishType::Windows {

// The UI thread's compositor, made on its first use there and shared by every
// surface on the thread; null on any other thread, and where the thread
// cannot have one.
winrt::Windows::UI::Composition::Compositor UICompositor();

} // namespace MacishType::Windows
