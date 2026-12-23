#include "MacishType/Watchdog.h"

#include <utility>

namespace MacishType {

Watchdog::Watchdog(JSContext *ctx, size_t memoryLimit,
                   std::function<void(std::chrono::seconds limit)> onTimeout)
    : ctx_(ctx), memoryLimit_(memoryLimit), onTimeout_(std::move(onTimeout)),
      noop_(ctx, JS_NewCFunction(
                     ctx,
                     [](JSContext *, JSValueConst, int, JSValueConst *)
                         -> JSValue { return JS_UNDEFINED; },
                     "", 0)) {
    JSRuntime *runtime = JS_GetRuntime(ctx_);
    JS_SetRuntimeOpaque(runtime, this);
    JS_SetInterruptHandler(
        runtime,
        [](JSContext *, void *opaque) -> int {
            return static_cast<Watchdog *>(opaque)->interrupts() ? 1 : 0;
        },
        this);
    holdReserve();
}

Watchdog::~Watchdog() {
    JSRuntime *runtime = JS_GetRuntime(ctx_);
    JS_SetInterruptHandler(runtime, nullptr, nullptr);
    JS_SetRuntimeOpaque(runtime, nullptr);
    js_free_rt(runtime, reserve_);
}

Watchdog::Mark::Mark(JSContext *ctx)
    : watchdog_(static_cast<Watchdog *>(
          JS_GetRuntimeOpaque(JS_GetRuntime(ctx)))),
      interruptions_(watchdog_ != nullptr ? watchdog_->interruptions_ : 0) {}

void Watchdog::arm(std::chrono::seconds limit) {
    limit_ = limit;
    deadline_ = std::chrono::steady_clock::now() + limit;
    timedOut_ = false;
    armed_ = true;
}

void Watchdog::disarm() {
    armed_ = false;
    resetScript();
}

void Watchdog::beginScript() {
    // Within the limit there is nothing to reset, and a missing reserve is
    // left for disarm() to ask for again.
    if (timedOut_) {
        resetScript();
    }
}

void Watchdog::resetScript() {
    if (std::exchange(everyCheckpoint_, false)) {
        refillCount();
    }
    interrupted_ = false;
    holdReserve();
}

bool Watchdog::interrupts() {
    if (std::exchange(passing_, false) || !armed_) {
        return false;
    }
    if (!everyCheckpoint_) {
        if (std::chrono::steady_clock::now() <= deadline_) {
            return false;
        }
        if (!std::exchange(timedOut_, true)) {
            onTimeout_(limit_);
        }
        // A script's first interruption leaves the count quickjs has just
        // started over: room for what unwinds the script, or renders the
        // exception.
        everyCheckpoint_ = std::exchange(interrupted_, true);
    }
    interruptions_++;
    makeRoomForException();
    if (everyCheckpoint_) {
        useUpCount();
    }
    return true;
}

void Watchdog::holdReserve() {
    JSRuntime *runtime = JS_GetRuntime(ctx_);
    JS_SetMemoryLimit(runtime, memoryLimit_);
    if (reserve_ == nullptr) {
        reserve_ = js_malloc_rt(runtime, kExceptionMemory);
    }
}

void Watchdog::makeRoomForException() {
    JSRuntime *runtime = JS_GetRuntime(ctx_);
    if (reserve_ != nullptr) {
        js_free_rt(runtime, reserve_);
        reserve_ = nullptr;
        return;
    }
    for (size_t extra = kExceptionMemory;; extra *= 2) {
        if (void *room = js_malloc_rt(runtime, kExceptionMemory)) {
            js_free_rt(runtime, room);
            return;
        }
        if (extra > kMaxExtraMemory) {
            return;
        }
        JS_SetMemoryLimit(runtime, memoryLimit_ + extra);
    }
}

void Watchdog::useUpCount() {
    if (fullCount_ == 0) {
        refillCount();
        do {
            fullCount_++;
        } while (!passCheckpoint());
    }
    // The count is full here when quickjs has just asked. It is not when a
    // regular expression asked, on a count of its own, or when a Reprieve
    // ends: quickjs then asks on the way, and the passing starts over.
    for (int passed = 1; passed < fullCount_; passed++) {
        if (passCheckpoint()) {
            passed = 0;
        }
    }
}

void Watchdog::refillCount() {
    while (!passCheckpoint()) {
    }
}

bool Watchdog::passCheckpoint() {
    // quickjs has no way to set its count, but a call is one checkpoint.
    passing_ = true;
    JS_FreeValue(ctx_, JS_Call(ctx_, noop_.get(), JS_UNDEFINED, 0, nullptr));
    return !std::exchange(passing_, false);
}

Watchdog::Reprieve::Reprieve(Watchdog &watchdog) {
    if (std::exchange(watchdog.everyCheckpoint_, false)) {
        watchdog_ = &watchdog;
        watchdog.refillCount();
    }
}

Watchdog::Reprieve::~Reprieve() {
    // Unless what ran went on to another ask itself.
    if (watchdog_ != nullptr && !watchdog_->everyCheckpoint_) {
        watchdog_->everyCheckpoint_ = true;
        watchdog_->useUpCount();
    }
}

} // namespace MacishType
