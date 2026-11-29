#pragma once

#include <unknwn.h>

#include <winrt/Windows.UI.Composition.h>

namespace MacishType::Windows {

// The compositor of the calling thread's ThreadGraphics, made on its first
// use and shared by every surface on the thread; null on a thread without
// one, and where the thread cannot have a compositor.
winrt::Windows::UI::Composition::Compositor UICompositor();

} // namespace MacishType::Windows
