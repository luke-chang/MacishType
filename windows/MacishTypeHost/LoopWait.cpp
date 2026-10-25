#include "LoopWait.h"

#include <utility>

#include "../Common/Log.h"

namespace MacishType::Windows {

LoopWait::LoopWait(EventLoop *loop, std::function<void()> onSignal)
    : _loop(loop), _onSignal(std::move(onSignal)) {}

LoopWait::~LoopWait() {
    Stop();
    if (_event != nullptr) {
        CloseHandle(_event);
    }
}

void LoopWait::Stop() {
    *_alive = false;
    if (_wait != nullptr) {
        // Blocks until a callback in flight has returned.
        UnregisterWaitEx(_wait, INVALID_HANDLE_VALUE);
        _wait = nullptr;
    }
}

bool LoopWait::Start() {
    _event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (_event == nullptr) {
        MACISHTYPE_ERROR() << "cannot create an event, error "
                           << GetLastError();
        return false;
    }
    if (!RegisterWaitForSingleObject(&_wait, _event, Signaled, this, INFINITE,
                                     WT_EXECUTEDEFAULT)) {
        _wait = nullptr;
        MACISHTYPE_ERROR() << "cannot wait on an event, error "
                           << GetLastError();
        return false;
    }
    return true;
}

void CALLBACK LoopWait::Signaled(void *parameter, BOOLEAN) {
    auto *wait = static_cast<LoopWait *>(parameter);
    wait->_loop->Post([wait, alive = wait->_alive] {
        if (*alive) {
            wait->_onSignal();
        }
    });
}

} // namespace MacishType::Windows
