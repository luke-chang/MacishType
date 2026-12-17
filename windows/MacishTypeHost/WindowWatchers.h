#pragma once

#include <windows.h>

#include <functional>
#include <map>

#include "EventLoop.h"

namespace MacishType::Windows {

// The process that owns `window`; 0 once the window is gone.
DWORD WindowProcess(HWND window);

// The processes that asked to hear when something changes, each with the
// window to tell, by a posted message. Loop thread only.
class WindowWatchers {
public:
    // `gone` hears of a process dropped because its window is gone, or now
    // belongs to another process that took its handle.
    WindowWatchers(EventLoop *loop, UINT message,
                   std::function<void(DWORD pid)> gone = {});

    // Returns whether the process is new; one known names its window anew.
    bool Add(DWORD pid, HWND window);
    // Returns whether the process was there.
    bool Remove(DWORD pid);
    // Tells every window once the loop turn ends, so a burst of changes
    // reaches each once. A post that fails (a hung window's full queue)
    // keeps the process.
    void Ring();
    // Tells the window of one process, if it is there.
    void Tell(DWORD pid) const;

    const std::map<DWORD, HWND> &All() const { return _windows; }

private:
    void Prune();

    EventLoop *_loop;
    UINT _message;
    std::function<void(DWORD pid)> _gone;
    std::map<DWORD, HWND> _windows;
    EventLoop::Handle _ring;
};

} // namespace MacishType::Windows
