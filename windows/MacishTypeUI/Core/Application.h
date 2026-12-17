#pragma once

#include <memory>
#include <vector>

#include "../Platform/ThreadGraphics.h"

namespace MacishType::Windows {

class Popup;

// The window of class `className` of an instance already running, which may
// still be starting, with the right to take the foreground handed to it;
// null when none shows up.
HWND FindRunningWindow(const wchar_t *className);

// The UI thread's graphics and its message loop, which shows each message
// to the windows before dispatch, for their keys and light dismiss.
class Application {
public:
    Application();
    ~Application();
    Application(const Application &) = delete;
    Application &operator=(const Application &) = delete;

    // False when the thread cannot draw.
    bool Start();
    // Runs until WM_QUIT; returns its exit code.
    int Run();
    // Holds a popup the windows share until the thread's application ends,
    // and lets it go ahead of the graphics its composition was made with.
    // Only while one runs: a process has the one, around its message loop.
    template <typename T> static T &Keep(std::unique_ptr<T> popup) {
        T &kept = *popup;
        KeepPopup(std::move(popup));
        return kept;
    }

private:
    static void KeepPopup(std::unique_ptr<Popup> popup);

    ThreadGraphics _graphics;
    // After the graphics, so they go first.
    std::vector<std::unique_ptr<Popup>> _popups;
};

} // namespace MacishType::Windows
