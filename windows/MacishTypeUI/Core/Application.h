#pragma once

#include "../Platform/ThreadGraphics.h"

namespace MacishType::Windows {

// The UI thread's graphics and its message loop, which shows each message
// to the windows before dispatch, for their keys and light dismiss.
class Application {
public:
    // False when the thread cannot draw.
    bool Start();
    // Runs until WM_QUIT; returns its exit code.
    int Run();

private:
    ThreadGraphics _graphics;
};

} // namespace MacishType::Windows
