#pragma once

#include <windows.h>

#include <functional>

#include "../Common/RegistryKey.h"
#include "EventLoop.h"
#include "LoopWait.h"

namespace MacishType::Windows {

// Keeps a registry change notification armed, retrying when it cannot be. A
// notification does not say what changed, so the listener rereads. Loop
// thread only.
class RegistryWatcher {
public:
    // Asks for the next change, signaling `event`; opens the key into `key`
    // when it holds none.
    using Arm = std::function<LSTATUS(RegistryKey &key, HANDLE event)>;

    // `name` reads in a log line, as in "the settings key". `onChange` runs
    // on the loop thread after each signal, the notification already armed
    // again so a change landing meanwhile still signals.
    RegistryWatcher(EventLoop *loop, const char *name, Arm arm,
                    std::function<void()> onChange);
    RegistryWatcher(const RegistryWatcher &) = delete;
    RegistryWatcher &operator=(const RegistryWatcher &) = delete;

    bool Start();

private:
    void OnSignaled();

    EventLoop *_loop;
    const char *_name;
    Arm _arm;
    std::function<void()> _onChange;
    // Outlives the key: closing the key ends the pending notification,
    // which signals the event.
    LoopWait _signal;
    RegistryKey _key;
    EventLoop::Handle _retry;
    bool _lost = false;
};

} // namespace MacishType::Windows
