#pragma once

#include <chrono>
#include <functional>

#include "MacishType/HostEventLoop.h"

#include "../EventLoop.h"

namespace MacishType::Windows {

class JsHostEventLoop : public MacishType::HostEventLoop {
public:
    explicit JsHostEventLoop(EventLoop *loop) : _loop(loop) {}

    Handle postDelayed(std::chrono::microseconds delay,
                       std::function<void()> callback) override;
    Handle postDeferred(std::function<void()> callback) override;
    void post(std::function<void()> callback) override;

private:
    EventLoop *_loop;
};

} // namespace MacishType::Windows
