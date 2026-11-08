#include "RegistryWatcher.h"

#include <chrono>
#include <utility>

#include "../Common/Log.h"

namespace MacishType::Windows {

namespace {

constexpr auto c_RetryDelay = std::chrono::seconds(5);

} // namespace

RegistryWatcher::RegistryWatcher(EventLoop *loop, const char *name, Arm arm,
                                 std::function<void()> onChange)
    : _loop(loop), _name(name), _arm(std::move(arm)),
      _onChange(std::move(onChange)),
      _signal(loop, [this] { OnSignaled(); }) {}

bool RegistryWatcher::Start() {
    if (!_signal.Start()) {
        return false;
    }
    LSTATUS status = _arm(_key, _signal.Event());
    if (status != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "cannot watch " << _name << ", error " << status;
        return false;
    }
    return true;
}

void RegistryWatcher::OnSignaled() {
    bool wasLost = _lost;
    LSTATUS status = _arm(_key, _signal.Event());
    if (status != ERROR_SUCCESS) {
        if (!_lost) {
            MACISHTYPE_ERROR() << "lost the watch on " << _name << ", error "
                               << status << "; retrying";
            _lost = true;
        }
        _retry = _loop->PostDelayed(c_RetryDelay, [this] { OnSignaled(); });
    } else if (_lost) {
        MACISHTYPE_NOTICE() << "watch on " << _name << " restored";
        _lost = false;
    }
    // A retry that fails again has nothing new to report; the one that
    // succeeds catches up on whatever changed meanwhile.
    if (!wasLost || !_lost) {
        _onChange();
    }
}

} // namespace MacishType::Windows
