#include "SettingsWatcher.h"

#include <chrono>
#include <utility>

#include "../Common/Log.h"
#include "../Common/SettingsWatch.h"

namespace MacishType::Windows {

namespace {

constexpr auto c_SettleDelay = std::chrono::milliseconds(100);
constexpr auto c_RetryDelay = std::chrono::seconds(5);

} // namespace

SettingsWatcher::SettingsWatcher(EventLoop *loop,
                                 std::function<void()> onChange)
    : _loop(loop), _onChange(std::move(onChange)),
      _signal(loop, [this] { OnSignaled(); }) {}

bool SettingsWatcher::Start() {
    if (!_signal.Start()) {
        return false;
    }
    LSTATUS status = Arm();
    if (status != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "cannot watch the settings key, error "
                           << status;
        return false;
    }
    return true;
}

LSTATUS SettingsWatcher::Arm() { return WatchSettings(_key, _signal.Event()); }

void SettingsWatcher::OnSignaled() {
    // Rearmed before the listener reads, so a change landing meanwhile still
    // signals.
    LSTATUS status = Arm();
    if (status != ERROR_SUCCESS) {
        if (!_lost) {
            MACISHTYPE_ERROR() << "lost the settings watch, error " << status
                               << "; retrying";
            _lost = true;
        }
        // The reread that follows a successful retry catches up on whatever
        // changed meanwhile.
        _retry = _loop->PostDelayed(c_RetryDelay, [this] { OnSignaled(); });
    } else if (_lost) {
        MACISHTYPE_NOTICE() << "settings watch restored";
        _lost = false;
    }
    _settle = _loop->PostDelayed(c_SettleDelay, [this] { _onChange(); });
}

} // namespace MacishType::Windows
