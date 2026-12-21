#pragma once

#include <windows.h>

#include <chrono>
#include <filesystem>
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
    // passes the key through. With `handForeground`, first lets the host
    // take the foreground (AllowSetForegroundWindow), for a request that
    // may have it open a window; that works only while user input has just
    // reached this process.
    std::optional<std::string> Call(const std::string &request,
                                    bool handForeground = false);

    // The host process the connection last handshaked with (0 before the
    // first handshake). A change means a different host: whatever the
    // previous one held for this client is gone.
    uint32_t HostInstance() const { return _hostInstance; }

    // For a process that cannot start the host itself: asks for one when
    // none is serving, without connecting. Called as the text service comes
    // up or takes the focus, so the host is there by the time the user
    // switches to an engine.
    void RequestIfAbsent();

private:
    // Of its failures, only a handshake left unanswered counts toward the
    // breaker.
    bool EnsureConnected();
    bool OpenPipe();
    bool ServerIsInstalledHost();
    bool SpawnHost();
    std::filesystem::path HostExecutable() const;
    void Disconnect();
    // connectionLost (optional) reports whether the failure means the
    // pipe itself died — the one failure class a retry may replay.
    std::optional<std::string> Transact(const std::string &request,
                                        DWORD timeoutMs,
                                        bool *connectionLost = nullptr);
    void CountFailure(int weight);

    HANDLE _pipe = INVALID_HANDLE_VALUE;
    // Reused by every Transact; the pipe is strictly serial.
    HANDLE _transactEvent = nullptr;
    // The reply buffer, held while connected.
    std::unique_ptr<char[]> _reply;
    uint32_t _hostInstance = 0;
    // NT path of the host beside this DLL, resolved on first use.
    std::wstring _expectedHostPath;
    DWORD _rejectedServerPid = 0;
    // The host last connected to, which the breaker's failures count against;
    // 0 before the first.
    DWORD _hostPid = 0;
    ULONGLONG _lastSpawnTick = 0;
    // The wait from the last revival to the next: the shortest again once a
    // host is seen serving, 0 after a reply.
    ULONGLONG _spawnCooldownMs = 0;
    int _failureWeight = 0;
    // Calls fail fast until then; the next failure counted after it opens
    // the breaker again.
    std::chrono::steady_clock::time_point _retryAfter{};
};

} // namespace MacishType::Windows
