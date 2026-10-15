#include "SettingsWatcher.h"

#include <chrono>
#include <utility>

#include "../Common/Log.h"
#include "../Common/SettingsNames.h"

namespace MacishType::Windows {

namespace {

// Thread-agnostic so the watch does not hang on the thread that armed it.
constexpr DWORD c_NotifyFilter = REG_NOTIFY_CHANGE_NAME |
                                 REG_NOTIFY_CHANGE_LAST_SET |
                                 REG_NOTIFY_THREAD_AGNOSTIC;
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

// Asks for the next change, first recreating the key when it has gone: a
// deleted key (regedit removing the whole tree) refuses the request.
LSTATUS SettingsWatcher::Arm() {
    LSTATUS status = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!_key) {
            _key = RegistryKey::Create(HKEY_CURRENT_USER,
                                       SettingsNames::c_RootPath, KEY_READ,
                                       &status);
            if (!_key) {
                return status;
            }
        }
        status = RegNotifyChangeKeyValue(_key.Get(), TRUE, c_NotifyFilter,
                                         _signal.Event(), TRUE);
        if (status != ERROR_KEY_DELETED) {
            return status;
        }
        _key = RegistryKey();
    }
    return status;
}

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
