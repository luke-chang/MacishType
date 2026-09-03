#pragma once

#include <windows.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "EventLoop.h"

namespace MacishType::Windows {

struct PipeInstance;

// The backend's end of the TIP pipe. A fixed pool of instances is reserved
// up front and never released: holding every slot is what stops another
// program from adding a listening instance and impersonating the host.
// Each instance runs one thread cycling connect -> serve -> disconnect;
// when the pool runs low on free slots a new connection evicts the
// least-recently-used idle one, so an unbounded number of applications can
// still type (the evicted one reconnects on its next key).
class PipeServer {
public:
    // Returns the UTF-8 JSON reply. Runs on the loop thread.
    using Handler = std::function<std::string(const std::string &request)>;
    // Runs on the loop thread after a client connection ended; carries
    // the departed client's pid (0 when unknown).
    using DisconnectHandler = std::function<void(DWORD pid)>;

    PipeServer(EventLoop *loop, Handler handler,
               DisconnectHandler disconnected = {});
    ~PipeServer();
    PipeServer(const PipeServer &) = delete;
    PipeServer &operator=(const PipeServer &) = delete;

    // False when the pool could not be reserved (name squatted, joined by
    // another program, bad SDDL).
    bool Start();
    void Stop();

private:
    void InstanceLoop(PipeInstance *inst);
    void ServeConnection(PipeInstance *inst, HANDLE ioEvent);
    void MaybeEvict(PipeInstance *justConnected);

    EventLoop *_loop;
    Handler _handler;
    DisconnectHandler _disconnected;
    std::atomic<bool> _stopping{false};
    // Signaled by Stop() to break every instance thread out of its
    // overlapped wait.
    HANDLE _stopEvent = nullptr;
    std::vector<std::unique_ptr<PipeInstance>> _instances;
    std::vector<std::thread> _threads;
    std::atomic<int> _serving{0};
    // Serializes eviction so two connections cannot pick the same victim.
    std::mutex _evictMutex;
};

} // namespace MacishType::Windows
