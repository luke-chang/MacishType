#include "PipeClient.h"

#include "../Common/JsonReader.h"
#include "../Common/PipeProtocol.h"
#include "../Common/Log.h"
#include "../Common/ProcessName.h"
#include "../Common/StringConvert.h"

extern HMODULE g_module; // DllMain.cpp

namespace MacishType::Windows {

namespace {

constexpr auto c_BreakerCooldown = std::chrono::seconds(5);

// The handshake never reaches an engine, so it must not eat the engine
// watchdog's budget on the input thread.
constexpr DWORD c_HandshakeTimeoutMs = 500;

// One spawn attempt per cooldown, so a backend that dies on startup is not
// respawned on every keystroke.
constexpr ULONGLONG c_SpawnCooldownMs = 5000;

// Bounded wait for a just-spawned backend's pipe; this blocks the input
// thread, so keep it short.
constexpr ULONGLONG c_SpawnWaitMs = 300;
constexpr DWORD c_SpawnPollMs = 30;

} // namespace

PipeClient::~PipeClient() {
    Disconnect();
    if (_transactEvent != nullptr) {
        CloseHandle(_transactEvent);
    }
}

void PipeClient::Disconnect() {
    if (_pipe != INVALID_HANDLE_VALUE) {
        CloseHandle(_pipe);
        _pipe = INVALID_HANDLE_VALUE;
    }
    _reply.reset();
}

std::optional<std::string> PipeClient::Transact(const std::string &request,
                                                DWORD timeoutMs,
                                                bool *connectionLost) {
    if (connectionLost != nullptr) {
        *connectionLost = false;
    }
    // Overlapped so the wait carries the protocol timeout; the pipe is
    // otherwise used strictly serially.
    if (_transactEvent == nullptr) {
        _transactEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (_transactEvent == nullptr) {
            return std::nullopt;
        }
    }
    ResetEvent(_transactEvent);
    // On the heap, and only while connected: the input thread is the
    // application's, with whatever stack it was given.
    if (!_reply) {
        _reply = std::make_unique_for_overwrite<char[]>(c_MaxMessageBytes);
    }
    OVERLAPPED overlapped = {};
    overlapped.hEvent = _transactEvent;
    DWORD replyBytes = 0;
    BOOL ok = TransactNamedPipe(_pipe, const_cast<char *>(request.data()),
                                static_cast<DWORD>(request.size()),
                                _reply.get(), c_MaxMessageBytes, &replyBytes,
                                &overlapped);
    DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    if (!ok && error == ERROR_IO_PENDING) {
        DWORD wait = WaitForSingleObject(_transactEvent, timeoutMs);
        if (wait != WAIT_OBJECT_0) {
            // The connection's request/reply pairing is now ambiguous —
            // cancel and drop it. A timeout is never a lost connection:
            // the backend may still be processing the request. The
            // canceled call still writes its OVERLAPPED and buffer, so wait
            // for it before they go.
            CancelIoEx(_pipe, &overlapped);
            GetOverlappedResult(_pipe, &overlapped, &replyBytes, TRUE);
            MACISHTYPE_ERROR() << "pipe call timed out";
            return std::nullopt;
        }
        ok = GetOverlappedResult(_pipe, &overlapped, &replyBytes, FALSE);
        error = ok ? ERROR_SUCCESS : GetLastError();
    }
    if (!ok) {
        if (connectionLost != nullptr) {
            // A handle whose server has since exited answers
            // ERROR_BAD_PIPE, not one of the classic disconnect codes.
            *connectionLost = error == ERROR_BROKEN_PIPE ||
                              error == ERROR_PIPE_NOT_CONNECTED ||
                              error == ERROR_NO_DATA ||
                              error == ERROR_BAD_PIPE ||
                              error == ERROR_INVALID_HANDLE;
        }
        return std::nullopt;
    }
    return std::string(_reply.get(), replyBytes);
}

bool PipeClient::OpenPipe() {
    std::wstring name = PipeName();
    if (name.empty()) {
        SetLastError(ERROR_INVALID_NAME);
        return false;
    }
    _pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                        nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED,
                        nullptr);
    if (_pipe == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(_pipe, &mode, nullptr, nullptr)) {
        Disconnect();
        return false;
    }
    return true;
}

// The host exe ships beside this DLL; revive it when its pipe is absent.
// AppContainer processes cannot spawn — they stay degraded until a normal
// process's TIP revives the backend. Concurrent spawns are settled by the
// pipe's FILE_FLAG_FIRST_PIPE_INSTANCE (losers exit).
bool PipeClient::SpawnHost() {
    ULONGLONG now = GetTickCount64();
    if (_lastSpawnTick != 0 && now - _lastSpawnTick < c_SpawnCooldownMs) {
        return false;
    }
    _lastSpawnTick = now;
    wchar_t modulePath[MAX_PATH] = L"";
    GetModuleFileNameW(g_module, modulePath, MAX_PATH);
    std::wstring exe(modulePath);
    size_t slash = exe.find_last_of(L'\\');
    if (slash == std::wstring::npos) {
        return false;
    }
    exe.resize(slash + 1);
    exe += L"MacishTypeHost.exe";
    // CreateProcess may rewrite the command-line buffer.
    std::wstring commandLine = L"\"" + exe + L"\"";
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr,
                        FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup,
                        &process)) {
        MACISHTYPE_FAULT() << "host spawn failed, error "
                           << GetLastError();
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    MACISHTYPE_NOTICE() << "spawned " << Narrow(exe);
    return true;
}

bool PipeClient::EnsureConnected() {
    if (_pipe != INVALID_HANDLE_VALUE) {
        return true;
    }
    if (!OpenPipe()) {
        // An absent pipe means no backend in this logon session: revive it
        // and give the triggering key a bounded chance to still land.
        if (GetLastError() != ERROR_FILE_NOT_FOUND || !SpawnHost()) {
            return false;
        }
        ULONGLONG start = GetTickCount64();
        while (!OpenPipe()) {
            if (GetTickCount64() - start >= c_SpawnWaitMs) {
                return false;
            }
            Sleep(c_SpawnPollMs);
        }
    }
    std::string hello = R"({"method":"hello","protocol":)" +
                        std::to_string(c_ProtocolVersion) + R"(,"pid":)" +
                        std::to_string(GetCurrentProcessId()) +
                        R"(,"exe":")" + ProcessFileName() + R"("})";
    auto reply = Transact(hello, c_HandshakeTimeoutMs);
    JsonValue parsed;
    if (!reply || !ParseJson(*reply, &parsed) || !parsed.BoolField("ok")) {
        MACISHTYPE_ERROR() << "handshake failed";
        Disconnect();
        return false;
    }
    // The cooldown guards against a backend that dies on startup; a
    // completed handshake closes that spawn's case.
    _lastSpawnTick = 0;
    MACISHTYPE_INFO() << "connected to backend";
    return true;
}

std::optional<std::string> PipeClient::Call(const std::string &request) {
    auto now = std::chrono::steady_clock::now();
    if (_consecutiveFailures >= c_CircuitBreakerThreshold) {
        if (now < _retryAfter) {
            return std::nullopt; // breaker open: fail fast
        }
        // Half-open: this call is the probe.
    }
    if (!EnsureConnected()) {
        return std::nullopt;
    }
    bool connectionLost = false;
    auto reply = Transact(request, c_CallTimeoutMs, &connectionLost);
    if (!reply && connectionLost) {
        // A dead backend leaves a stale handle behind: one reconnect
        // (which may spawn a fresh host) lets the call that discovered
        // the corpse still land. Only a lost connection may replay —
        // anything else risks double-processing on a live backend.
        _reconnected = true;
        Disconnect();
        if (EnsureConnected()) {
            reply = Transact(request, c_CallTimeoutMs);
        }
    }
    if (!reply) {
        Disconnect();
        _consecutiveFailures++;
        if (_consecutiveFailures >= c_CircuitBreakerThreshold) {
            _retryAfter = now + c_BreakerCooldown;
            MACISHTYPE_NOTICE() << "circuit breaker open ("
                                << _consecutiveFailures
                                << " consecutive failures)";
        }
        return std::nullopt;
    }
    _consecutiveFailures = 0;
    return reply;
}

bool PipeClient::ConsumeReconnected() {
    bool reconnected = _reconnected;
    _reconnected = false;
    return reconnected;
}

} // namespace MacishType::Windows
