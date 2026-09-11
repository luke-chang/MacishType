#include "JsHostEventLoop.h"

#include <utility>

namespace MacishType::Windows {

MacishType::HostEventLoop::Handle
JsHostEventLoop::postDelayed(std::chrono::microseconds delay,
                             std::function<void()> callback) {
    return owningHandle(_loop->PostDelayed(delay, std::move(callback)));
}

MacishType::HostEventLoop::Handle
JsHostEventLoop::postDeferred(std::function<void()> callback) {
    return owningHandle(_loop->PostDeferred(std::move(callback)));
}

void JsHostEventLoop::post(std::function<void()> callback) {
    _loop->Post(std::move(callback));
}

} // namespace MacishType::Windows
