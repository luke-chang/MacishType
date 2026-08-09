#pragma once

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <vector>

namespace MacishType::Windows {

// Single-threaded task queue: connection threads post work, the main
// thread drains it.
class EventLoop {
public:
    // Callable from any thread.
    void Post(std::function<void()> task);
    // Runs queued tasks, waiting up to `wait` for the first one to arrive.
    // Loop thread only.
    void RunOnce(std::chrono::milliseconds wait);

private:
    std::mutex _mutex;
    std::condition_variable _wake;
    std::vector<std::function<void()>> _tasks;
};

} // namespace MacishType::Windows
