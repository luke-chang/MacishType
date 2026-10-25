#pragma once

#include <windows.h>

#include <functional>
#include <memory>

#include "EventLoop.h"

namespace MacishType::Windows {

// An auto-reset event whose signals run a callback on the loop thread,
// through a thread-pool wait. Destroying it waits out a callback in flight;
// one already queued on the loop then finds it gone and does nothing.
class LoopWait {
public:
    LoopWait(EventLoop *loop, std::function<void()> onSignal);
    ~LoopWait();
    LoopWait(const LoopWait &) = delete;
    LoopWait &operator=(const LoopWait &) = delete;

    // Creates the event and starts waiting on it.
    bool Start();
    // Stops waiting, as destruction does, but leaves the event open for an
    // overlapped request that still has to complete into it.
    void Stop();
    HANDLE Event() const { return _event; }

private:
    // Thread-pool thread: marshals to the loop and nothing else.
    static void CALLBACK Signaled(void *parameter, BOOLEAN);

    EventLoop *_loop;
    std::function<void()> _onSignal;
    HANDLE _event = nullptr;
    HANDLE _wait = nullptr;
    // Read and cleared on the loop thread only.
    std::shared_ptr<bool> _alive = std::make_shared<bool>(true);
};

} // namespace MacishType::Windows
