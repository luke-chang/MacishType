#pragma once

#include <windows.h>

#include <functional>
#include <memory>

#include "../Platform/Canvas.h"

namespace MacishType::Windows {

class WindowComposition;

// A window's composition, drawn whole at the window's client size. Copies
// share it.
class Surface {
public:
    // `topmost` puts the visuals over the window's child windows.
    bool Create(HWND window, bool topmost);
    // Draws the frame with DIPs at `dpi`.
    void Render(UINT dpi, const std::function<void(Canvas &)> &draw);
    void Detach();
    WindowComposition &Composition() const { return *_composition; }

private:
    HWND _window = nullptr;
    std::shared_ptr<WindowComposition> _composition;
};

} // namespace MacishType::Windows
