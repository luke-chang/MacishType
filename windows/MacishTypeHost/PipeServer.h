#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <string>
#include <thread>

#include "EventLoop.h"

namespace MacishType::Windows {

// The backend's end of the TIP pipe: one accept thread, one short-lived
// thread per connection reading one JSON request at a time, marshaling it
// onto the loop thread through the handler, and writing the reply back.
class PipeServer {
public:
    // Returns the UTF-8 JSON reply. Runs on the loop thread.
    using Handler = std::function<std::string(const std::string &request)>;

    PipeServer(EventLoop *loop, Handler handler);
    ~PipeServer();
    PipeServer(const PipeServer &) = delete;
    PipeServer &operator=(const PipeServer &) = delete;

    // False when the pipe could not be created (name squatted, bad SDDL).
    bool Start();
    void Stop();

private:
    void AcceptLoop();
    void ServeConnection(HANDLE pipe);

    EventLoop *_loop;
    Handler _handler;
    std::atomic<bool> _stopping{false};
    // The instance parked in ConnectNamedPipe, closed by Stop() to break
    // the wait.
    std::atomic<HANDLE> _pendingPipe{INVALID_HANDLE_VALUE};
    std::thread _acceptThread;
};

} // namespace MacishType::Windows
