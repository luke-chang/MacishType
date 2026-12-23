#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>

#include <quickjs.h>

#include "MacishType/QjsUtil.h"

namespace MacishType {

// Interrupts engine code that runs past a time limit, with an exception no
// script can catch.
//
// quickjs asks whether to interrupt once per count of checkpoints (calls and
// backward jumps), and past the limit every ask interrupts. That ends a
// script unless something takes the interruption like any other exception: a
// host reader, which reads a value that threw as absent, or quickjs's own
// Promise constructor, which turns it into a rejection. A script looping over
// one of those would get a whole count after each interruption, without end,
// so once a script goes on to a second ask, every checkpoint interrupts it.
//
// quickjs builds the exception on the runtime's heap. With that full it
// throws null, which scripts can catch, and which makes an async function's
// own unwinding abort the process. The watchdog therefore keeps a block of
// the heap, and frees it as it interrupts.
class Watchdog {
public:
    // Takes over the runtime's interrupt handler, opaque pointer and memory
    // limit. `onTimeout` is called with the limit, once per arm().
    Watchdog(JSContext *ctx, size_t memoryLimit,
             std::function<void(std::chrono::seconds limit)> onTimeout);
    ~Watchdog();
    Watchdog(const Watchdog &) = delete;
    Watchdog &operator=(const Watchdog &) = delete;

    void arm(std::chrono::seconds limit);
    void disarm();

    // Starts a new script: engine code that does not continue what ran before
    // it (a queued job, a call the host makes on its own account), so that an
    // interruption of that does not count against it.
    void beginScript();

    // Whether the limit has passed since arm().
    bool timedOut() const { return timedOut_; }

    // Tells whether anything was interrupted since it was made: a value a
    // host reader read by then may be one that read as absent.
    class Mark {
    public:
        explicit Mark(const Watchdog &watchdog)
            : watchdog_(&watchdog), interruptions_(watchdog.interruptions_) {}
        // Of the runtime of `ctx`, where nothing is ever interrupted when it
        // has no watchdog.
        explicit Mark(JSContext *ctx);
        bool interrupted() const {
            return watchdog_ != nullptr &&
                   watchdog_->interruptions_ != interruptions_;
        }

    private:
        const Watchdog *watchdog_;
        uint64_t interruptions_;
    };

    // Gives script the host runs to render an error a whole count, even while
    // every checkpoint interrupts.
    class Reprieve {
    public:
        explicit Reprieve(Watchdog &watchdog);
        ~Reprieve();
        Reprieve(const Reprieve &) = delete;
        Reprieve &operator=(const Reprieve &) = delete;

    private:
        Watchdog *watchdog_ = nullptr;
    };

private:
    // Ample for quickjs to build the exception.
    static constexpr size_t kExceptionMemory = 64 * 1024;
    // The most the memory limit is raised by where there is no reserve.
    static constexpr size_t kMaxExtraMemory = 4 * 1024 * 1024;

    // The answer when quickjs asks: whether to interrupt.
    bool interrupts();
    void resetScript();
    void holdReserve();
    void makeRoomForException();
    // Leaves a single checkpoint before quickjs asks.
    void useUpCount();
    // Leaves a whole count before quickjs asks.
    void refillCount();
    // Returns whether quickjs asked, which starts its count over.
    bool passCheckpoint();

    JSContext *ctx_;
    size_t memoryLimit_;
    std::function<void(std::chrono::seconds)> onTimeout_;
    Qjs::Value noop_;
    int fullCount_ = 0;
    // kExceptionMemory of the runtime's heap. Null from an interruption until
    // its script is over, and when the heap had no room for it; an
    // interruption then raises the limit instead.
    void *reserve_ = nullptr;
    std::chrono::seconds limit_{};
    std::chrono::steady_clock::time_point deadline_{};
    uint64_t interruptions_ = 0;
    bool armed_ = false;
    bool timedOut_ = false;
    // Whether the script running now was interrupted, and then whether it
    // went on to another ask: quickjs's count is kept used up from there.
    bool interrupted_ = false;
    bool everyCheckpoint_ = false;
    bool passing_ = false;
};

} // namespace MacishType
