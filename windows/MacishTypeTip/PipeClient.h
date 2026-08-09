#pragma once

#include <windows.h>

#include <chrono>
#include <memory>
#include <optional>
#include <string>

namespace MacishType::Windows {

// The TIP's end of the backend pipe: synchronous request/reply with the
// protocol timeout, connect-on-demand with a hello handshake, and a
// circuit breaker so a wedged backend degrades to passthrough typing.
// Single-threaded: called only from the host's input thread.
class PipeClient {
public:
    PipeClient() = default;
    ~PipeClient();
    PipeClient(const PipeClient &) = delete;
    PipeClient &operator=(const PipeClient &) = delete;

    // nullopt = backend unreachable, timeout, or breaker open; the caller
    // passes the key through.
    std::optional<std::string> Call(const std::string &request);

    bool Connected() const { return _pipe != INVALID_HANDLE_VALUE; }

private:
    bool EnsureConnected();
    bool OpenPipe();
    bool SpawnHost();
    void Disconnect();
    std::optional<std::string> Transact(const std::string &request);

    HANDLE _pipe = INVALID_HANDLE_VALUE;
    // Reused by every Transact; the pipe is strictly serial.
    HANDLE _transactEvent = nullptr;
    // The reply buffer, held while connected.
    std::unique_ptr<char[]> _reply;
    ULONGLONG _lastSpawnTick = 0;
    int _consecutiveFailures = 0;
    // Breaker-open window: calls fail fast until it elapses, then one
    // half-open probe decides.
    std::chrono::steady_clock::time_point _retryAfter{};
};

} // namespace MacishType::Windows
