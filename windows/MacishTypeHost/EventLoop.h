#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace MacishType::Windows {

// Single-threaded task queue: connection threads post work, the main
// thread drains it. Every task carries a due time; RunOnce runs the ones
// already due when it starts, in due order, so a task scheduled from
// inside a running task never runs before its poster returns.
class EventLoop {
public:
    // Owns a scheduled task's cancellation: destroying the handle drops the
    // task if it has not run yet. A default-constructed handle owns nothing.
    class Handle {
    public:
        Handle() = default;
        Handle(Handle &&) = default;
        Handle &operator=(Handle &&other) noexcept;
        ~Handle();
        Handle(const Handle &) = delete;
        Handle &operator=(const Handle &) = delete;

    private:
        friend class EventLoop;
        explicit Handle(std::shared_ptr<std::atomic<bool>> alive)
            : _alive(std::move(alive)) {}
        void Cancel();

        std::shared_ptr<std::atomic<bool>> _alive;
    };

    // Callable from any thread; not cancelable.
    void Post(std::function<void()> task);
    // The cancelable posts are loop-thread only: a handle dropped from
    // another thread could race the task it cancels.
    Handle PostDelayed(std::chrono::microseconds delay,
                       std::function<void()> task);
    // Never runs inside the posting call.
    Handle PostDeferred(std::function<void()> task);
    // Runs the tasks due now, waiting up to `wait` for one to become due.
    void RunOnce(std::chrono::milliseconds wait);

private:
    struct Task {
        std::chrono::steady_clock::time_point due;
        std::function<void()> callback;
        std::shared_ptr<std::atomic<bool>> alive; // null = not cancelable
    };

    Handle Enqueue(std::chrono::steady_clock::time_point due,
                   std::function<void()> callback, bool cancelable);

    std::mutex _mutex;
    std::condition_variable _wake;
    // Sorted by due time; ties keep enqueue order.
    std::vector<Task> _tasks;
};

} // namespace MacishType::Windows
