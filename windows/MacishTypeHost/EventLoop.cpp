#include "EventLoop.h"

namespace MacishType::Windows {

void EventLoop::Post(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _tasks.push_back(std::move(task));
    }
    _wake.notify_all();
}

void EventLoop::RunOnce(std::chrono::milliseconds wait) {
    std::vector<std::function<void()>> ready;
    {
        std::unique_lock<std::mutex> lock(_mutex);
        if (_tasks.empty()) {
            _wake.wait_for(lock, wait);
        }
        ready.swap(_tasks);
    }
    for (auto &task : ready) {
        task();
    }
}

} // namespace MacishType::Windows
