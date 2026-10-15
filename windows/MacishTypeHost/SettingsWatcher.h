#pragma once

#include <functional>

#include "../Common/RegistryKey.h"
#include "EventLoop.h"
#include "LoopWait.h"

namespace MacishType::Windows {

// Watches the settings tree under HKEY_CURRENT_USER. A notification does
// not say what changed, so the listener rereads and compares. Loop thread
// only.
class SettingsWatcher {
public:
    // `onChange` runs on the loop thread once a burst of changes settles.
    SettingsWatcher(EventLoop *loop, std::function<void()> onChange);
    SettingsWatcher(const SettingsWatcher &) = delete;
    SettingsWatcher &operator=(const SettingsWatcher &) = delete;

    // Creates the settings key when missing, so there is something to
    // watch.
    bool Start();

private:
    LSTATUS Arm();
    void OnSignaled();

    EventLoop *_loop;
    std::function<void()> _onChange;
    // Outlives the key: closing the key ends the pending notification,
    // which signals the event.
    LoopWait _signal;
    RegistryKey _key;
    EventLoop::Handle _settle;
    EventLoop::Handle _retry;
    bool _lost = false;
};

} // namespace MacishType::Windows
