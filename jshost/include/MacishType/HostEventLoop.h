#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <utility>

namespace MacishType {

// Scheduling seam for the host's main loop. Injected per engine host at
// load() time — unlike the ambient HostServices — so tests can pair each
// host with its own fake loop.
//
// Threading contract: postDelayed/postDeferred are called on the loop
// thread and fire on the loop thread. post() is the only thread-safe
// entry — it marshals a callback onto the loop thread from any thread.
class HostEventLoop {
public:
    // Destroying the handle cancels the callback if it has not fired yet.
    class Cancelable {
    public:
        virtual ~Cancelable() = default;
    };
    using Handle = std::unique_ptr<Cancelable>;

    // A handle whose only job is to own something that cancels on
    // destruction (a timer source, a task token).
    template <typename Owned>
    static Handle owningHandle(Owned owned) {
        return std::make_unique<OwningCancelable<Owned>>(std::move(owned));
    }

    virtual ~HostEventLoop() = default;

    // One-shot timer against a monotonic clock.
    virtual Handle postDelayed(std::chrono::microseconds delay,
                               std::function<void()> callback) = 0;

    // Runs on the next loop iteration; must never run synchronously from
    // within the posting call (staged-fetch settlement relies on that).
    virtual Handle postDeferred(std::function<void()> callback) = 0;

    // Thread-safe fire-and-forget marshal onto the loop thread. Not
    // cancelable; callers guard liveness with their own tokens. It must not
    // wait for the loop thread: jshost may call it under a lock the loop
    // thread takes while destroying a host. Once a host is destroyed, nothing
    // calls it on that host's behalf.
    virtual void post(std::function<void()> callback) = 0;

private:
    template <typename Owned>
    class OwningCancelable final : public Cancelable {
    public:
        explicit OwningCancelable(Owned owned) : owned_(std::move(owned)) {}

    private:
        Owned owned_;
    };
};

} // namespace MacishType
