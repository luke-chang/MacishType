#pragma once

#include <windows.h>

#include "../Common/SettingsNames.h"
#include "EventLoop.h"

namespace MacishType::Windows {

// The desktop's alert sound: the Default Beep the user picked in the Sound
// control panel, so the engine never brings a sound of its own. Loop thread
// only.
class AlertSound {
public:
    explicit AlertSound(EventLoop *loop) : _loop(loop) {}

    void SetEnabled(bool enabled) {
        _enabled = enabled;
        if (!enabled) {
            _pending = {};
        }
    }

    // Plays once the current loop turn ends, so a key's reply does not wait
    // on it; requests within one turn collapse into one sound.
    void Play() {
        if (_enabled) {
            _pending = _loop->PostDeferred([] { MessageBeep(MB_OK); });
        }
    }

private:
    EventLoop *_loop;
    bool _enabled = SettingsNames::c_EngineAlertSoundsDefault;
    EventLoop::Handle _pending;
};

} // namespace MacishType::Windows
