#include "SettingsWatcher.h"

#include <chrono>
#include <utility>

#include "../Common/SettingsWatch.h"

namespace MacishType::Windows {

namespace {

constexpr auto c_SettleDelay = std::chrono::milliseconds(100);

} // namespace

SettingsWatcher::SettingsWatcher(EventLoop *loop,
                                 std::function<void()> onChange)
    : _loop(loop), _onChange(std::move(onChange)),
      _watcher(loop, "the settings key", WatchSettings, [this] {
          _settle = _loop->PostDelayed(c_SettleDelay, [this] { _onChange(); });
      }) {}

bool SettingsWatcher::Start() { return _watcher.Start(); }

} // namespace MacishType::Windows
