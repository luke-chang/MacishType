#include "WindowWatchers.h"

#include <utility>
#include <vector>

namespace MacishType::Windows {

DWORD WindowProcess(HWND window) {
    DWORD pid = 0;
    return GetWindowThreadProcessId(window, &pid) != 0 ? pid : 0;
}

WindowWatchers::WindowWatchers(EventLoop *loop, UINT message,
                               std::function<void(DWORD pid)> gone)
    : _loop(loop), _message(message), _gone(std::move(gone)) {}

bool WindowWatchers::Add(DWORD pid, HWND window) {
    Prune();
    return _windows.insert_or_assign(pid, window).second;
}

bool WindowWatchers::Remove(DWORD pid) { return _windows.erase(pid) != 0; }

void WindowWatchers::Ring() {
    if (_windows.empty()) {
        return;
    }
    _ring = _loop->PostDeferred([this] {
        Prune();
        for (const auto &[pid, window] : _windows) {
            PostMessageW(window, _message, 0, 0);
        }
    });
}

void WindowWatchers::Tell(DWORD pid) const {
    auto found = _windows.find(pid);
    if (found != _windows.end() && WindowProcess(found->second) == pid) {
        PostMessageW(found->second, _message, 0, 0);
    }
}

void WindowWatchers::Prune() {
    std::vector<DWORD> gone;
    std::erase_if(_windows, [&gone](const auto &watcher) {
        const auto &[pid, window] = watcher;
        if (WindowProcess(window) == pid) {
            return false;
        }
        gone.push_back(pid);
        return true;
    });
    if (_gone) {
        for (DWORD pid : gone) {
            _gone(pid);
        }
    }
}

} // namespace MacishType::Windows
