#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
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
    // Returns the UTF-8 JSON reply. Runs on the loop thread. connection
    // names the client connection the request arrived on — one id per
    // accepted connection, never reused — so the handler can tell which
    // clients a later disconnect takes with it. clientPid is the client's
    // process as the kernel reports it. sandboxed says the client is one
    // the host serves typing and nothing more (the rule is in
    // PipeProtocol.h).
    using Handler =
        std::function<std::string(const std::string &request,
                                  uint64_t connection, DWORD clientPid,
                                  bool sandboxed)>;
    // Runs on the loop thread after a client connection ended; carries
    // the connection id and whether this server evicted it (the client is
    // alive and reconnects on its next call) rather than the peer closing
    // (the client is gone).
    using DisconnectHandler =
        std::function<void(uint64_t connection, bool evictedByHost)>;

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
    void ServeConnection(PipeInstance *inst, HANDLE ioEvent, DWORD clientPid);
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
    std::atomic<uint64_t> _nextConnection{1};
    // Serializes eviction so two connections cannot pick the same victim.
    std::mutex _evictMutex;
};

} // namespace MacishType::Windows
