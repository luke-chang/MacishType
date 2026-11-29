#include "EventLoop.h"

#include <algorithm>
#include <iterator>

namespace MacishType::Windows {

EventLoop::Handle &EventLoop::Handle::operator=(Handle &&other) noexcept {
    if (this != &other) {
        Cancel();
        _alive = std::move(other._alive);
    }
    return *this;
}

EventLoop::Handle::~Handle() { Cancel(); }

void EventLoop::Handle::Cancel() {
    if (_alive != nullptr) {
        _alive->store(false);
        _alive.reset();
    }
}

EventLoop::Handle EventLoop::Enqueue(std::chrono::steady_clock::time_point due,
                                     std::function<void()> callback,
                                     bool cancelable) {
    Task task;
    task.due = due;
    task.callback = std::move(callback);
    if (cancelable) {
        task.alive = std::make_shared<std::atomic<bool>>(true);
    }
    Handle handle(task.alive);
    {
        std::lock_guard<std::mutex> lock(_mutex);
        auto position = std::upper_bound(
            _tasks.begin(), _tasks.end(), task.due,
            [](std::chrono::steady_clock::time_point due, const Task &other) {
                return due < other.due;
            });
        _tasks.insert(position, std::move(task));
    }
    _wake.notify_one();
    return handle;
}

void EventLoop::Post(std::function<void()> task) {
    Enqueue(std::chrono::steady_clock::now(), std::move(task), false);
}

EventLoop::Handle EventLoop::PostDelayed(std::chrono::microseconds delay,
                                         std::function<void()> task) {
    return Enqueue(std::chrono::steady_clock::now() + delay, std::move(task),
                   true);
}

EventLoop::Handle EventLoop::PostDeferred(std::function<void()> task) {
    return Enqueue(std::chrono::steady_clock::now(), std::move(task), true);
}

void EventLoop::RunOnce(std::chrono::milliseconds wait) {
    using Clock = std::chrono::steady_clock;
    std::vector<Task> ready;
    {
        std::unique_lock<std::mutex> lock(_mutex);
        Clock::time_point deadline = Clock::now() + wait;
        for (;;) {
            Clock::time_point now = Clock::now();
            if (!_tasks.empty() && _tasks.front().due <= now) {
                break;
            }
            Clock::time_point until = deadline;
            if (!_tasks.empty() && _tasks.front().due < until) {
                until = _tasks.front().due;
            }
            if (until <= now) {
                break;
            }
            _wake.wait_until(lock, until);
        }
        Clock::time_point now = Clock::now();
        auto firstUndue = std::upper_bound(
            _tasks.begin(), _tasks.end(), now,
            [](Clock::time_point due, const Task &task) {
                return due < task.due;
            });
        ready.assign(std::make_move_iterator(_tasks.begin()),
                     std::make_move_iterator(firstUndue));
        _tasks.erase(_tasks.begin(), firstUndue);
    }
    for (Task &task : ready) {
        if (task.alive == nullptr || task.alive->load()) {
            task.callback();
        }
    }
}

} // namespace MacishType::Windows
