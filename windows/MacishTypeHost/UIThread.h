#pragma once

#include <windows.h>

#include <functional>
#include <thread>

namespace MacishType::Windows {

// Owns the host's UI thread: an OS-driven message pump serving the
// windows the candidate UI creates there. Post marshals a closure onto
// it. Not a counterpart of EventLoop — that is a passive task queue with
// no thread of its own; this owns a thread and its loop.
class UIThread {
public:
    UIThread();
    ~UIThread();
    UIThread(const UIThread &) = delete;
    UIThread &operator=(const UIThread &) = delete;

    // Loop thread only; runs `task` on the UI thread, in post order. Tasks
    // are dropped when the UI thread could not make its window.
    void Post(std::function<void()> task);

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message,
                                       WPARAM wparam, LPARAM lparam);
    void Run(HANDLE ready);

    HWND _window = nullptr; // message-only, created and owned UI-thread side
    std::thread _thread;
};

} // namespace MacishType::Windows
