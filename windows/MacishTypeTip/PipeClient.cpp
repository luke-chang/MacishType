#include "PipeClient.h"

#include <algorithm>
#include <filesystem>

#include "../Common/JsonReader.h"
#include "../Common/Log.h"
#include "../Common/ModulePath.h"
#include "../Common/PipePeer.h"
#include "../Common/PipeProtocol.h"
#include "../Common/ProcessName.h"
#include "../Common/StringConvert.h"
#include "../Common/VersionStamp.h"
#include "HostLaunch.h"

extern HMODULE g_module; // DllMain.cpp

namespace MacishType::Windows {

namespace {

// Failures in a row that add up to this open the breaker: a call without a
// reply plus any other. An unanswered handshake weighs less, as a host still
// starting fails the two of a focus change and may fail the first key's.
constexpr int c_BreakerThreshold = 4;
constexpr int c_CallFailure = c_BreakerThreshold - 1;
constexpr int c_HandshakeFailure = 1;
constexpr auto c_BreakerCooldown = std::chrono::seconds(5);

// The handshake never reaches an engine, so it must not eat the engine
// watchdog's budget on the input thread.
constexpr DWORD c_HandshakeTimeoutMs = 500;

// One attempt at reviving the host per cooldown, so a backend that dies on
// startup is not revived on every keystroke. Each attempt that goes
// unanswered doubles the wait up to the cap: a host that cannot start must
// not crowd what explains it out of the event log.
constexpr ULONGLONG c_SpawnCooldownMinMs = 5000;
constexpr ULONGLONG c_SpawnCooldownMaxMs = 5 * 60 * 1000;

// Bounded wait for a just-spawned backend's pipe; this blocks the input
// thread, so keep it short.
constexpr ULONGLONG c_SpawnWaitMs = 300;
constexpr DWORD c_SpawnPollMs = 30;

// Wait for a free instance when the pool is momentarily full (backend
// evicting an idle connection). Blocks the input thread, so keep it short.
constexpr DWORD c_BusyWaitMs = 50;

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
        MACISHTYPE_DEBUG() << "pipe transact failed, error " << error;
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
    // A second attempt covers the brief window where every instance is taken
    // while the backend evicts an idle one; wait rather than lose the key.
    for (int attempt = 0;; ++attempt) {
        // Identification-only: a server may otherwise impersonate its client
        // at the SecurityImpersonation level, and the backend never needs to.
        _pipe = CreateFileW(
            name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT |
                SECURITY_IDENTIFICATION | SECURITY_EFFECTIVE_ONLY,
            nullptr);
        if (_pipe != INVALID_HANDLE_VALUE) {
            break;
        }
        if (attempt >= 1 || GetLastError() != ERROR_PIPE_BUSY ||
            !WaitNamedPipeW(name.c_str(), c_BusyWaitMs)) {
            return false;
        }
    }
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(_pipe, &mode, nullptr, nullptr)) {
        Disconnect();
        return false;
    }
    return true;
}

// The host exe ships beside this DLL. Empty on failure.
std::filesystem::path PipeClient::HostExecutable() const {
    std::filesystem::path directory = ModuleDirectory(g_module);
    if (directory.empty()) {
        return {};
    }
    return directory / L"MacishTypeHost.exe";
}

// Revive the host when its pipe is absent: directly when
// SpawnsHostDirectly, otherwise through the task. A request reports no
// spawn, since the task takes up to a second, too long for the input thread
// to wait on. Concurrent starts are settled by the pipe's
// FILE_FLAG_FIRST_PIPE_INSTANCE (losers exit).
bool PipeClient::SpawnHost() {
    ULONGLONG now = GetTickCount64();
    if (now - _lastSpawnTick < _spawnCooldownMs) {
        return false;
    }
    _lastSpawnTick = now;
    _spawnCooldownMs = std::clamp(_spawnCooldownMs * 2, c_SpawnCooldownMinMs,
                                  c_SpawnCooldownMaxMs);
    if (!SpawnsHostDirectly()) {
        RequestHostFromTask();
        return false;
    }
    std::wstring exe = HostExecutable().wstring();
    if (exe.empty()) {
        return false;
    }
    // CreateProcess may rewrite the command-line buffer.
    std::wstring commandLine = L"\"" + exe + L"\"";
    STARTUPINFOW startup = {sizeof(startup)};
    PROCESS_INFORMATION process = {};
    // Left out, the priority class would be this application's when that is
    // below normal, and the host answers every application's keys.
    if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr,
                        FALSE, CREATE_NO_WINDOW | NORMAL_PRIORITY_CLASS,
                        nullptr, nullptr, &startup, &process)) {
        MACISHTYPE_FAULT() << "host spawn failed, error "
                           << GetLastError();
        // An application may be barred from starting any process, by a
        // policy or by its job; the task needs none started from here.
        RequestHostFromTask();
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    MACISHTYPE_NOTICE() << "spawned " << Narrow(exe) << " for text service "
                        << VersionFull() << ", protocol " << c_ProtocolVersion;
    return true;
}

// WaitNamedPipe returns at once when the name has no instance, whatever
// the timeout, and connects to nothing; a timeout means every instance is
// busy. A connection still held does not answer the question: its host may
// have exited since, which only the next call would find out, and direct
// input makes none. Any other error says nothing either way.
void PipeClient::RequestIfAbsent() {
    if (SpawnsHostDirectly()) {
        return;
    }
    std::wstring name = PipeName();
    if (name.empty()) {
        return;
    }
    DWORD error =
        WaitNamedPipeW(name.c_str(), 1) ? ERROR_SUCCESS : GetLastError();
    if (error == ERROR_SUCCESS || error == ERROR_SEM_TIMEOUT) {
        // A host is serving, so the last request was answered: a thread
        // that stays on direct input never connects, and without this its
        // wait would only ever grow. The shortest wait stays, so a host
        // that serves for a moment and then dies is not asked for at every
        // change of focus.
        _spawnCooldownMs = std::min(_spawnCooldownMs, c_SpawnCooldownMinMs);
    } else if (error == ERROR_FILE_NOT_FOUND) {
        SpawnHost();
    }
}

// A connection is trusted only once the serving process proves to be the
// host installed beside this DLL; a stranger holding the name, or a server
// that cannot be identified, is refused. The pid could be recycled after
// the query, but a live connection is taken as proof the server is still
// that process.
bool PipeClient::ServerIsInstalledHost() {
    if (_expectedHostPath.empty()) {
        _expectedHostPath = FileNtPath(HostExecutable());
    }
    PipeServerIdentity server = PipeServerOf(_pipe);
    if (!_expectedHostPath.empty() && !server.imagePath.empty() &&
        SameIgnoringCase(server.imagePath, _expectedHostPath)) {
        if (server.pid != _hostPid) {
            // The failures so far were another host's.
            _failureWeight = 0;
            _hostPid = server.pid;
        }
        return true;
    }
    // One line per stranger: every call tries again, and a persistent
    // squatter must not flood the event log.
    if (server.pid != _rejectedServerPid) {
        _rejectedServerPid = server.pid;
        MACISHTYPE_ERROR() << "unexpected pipe server: pid " << server.pid
                           << ", image " << Narrow(server.imagePath)
                           << ", expected " << Narrow(_expectedHostPath);
    }
    return false;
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
    if (!ServerIsInstalledHost()) {
        Disconnect();
        return false;
    }
    std::string hello = R"({"method":"hello","protocol":)" +
                        std::to_string(c_ProtocolVersion) +
                        R"(,"version":")" + VersionFull() + R"(","exe":")" +
                        ProcessFileName() + R"("})";
    bool connectionLost = false;
    auto reply = Transact(hello, c_HandshakeTimeoutMs, &connectionLost);
    JsonValue parsed;
    if (!reply || !ParseJson(*reply, &parsed) || !parsed.BoolField("ok")) {
        MACISHTYPE_ERROR() << "handshake failed";
        Disconnect();
        if (!reply && !connectionLost) {
            CountFailure(c_HandshakeFailure);
        }
        return false;
    }
    _hostInstance = parsed.Uint32Field("instance");
    _rejectedServerPid = 0;
    MACISHTYPE_INFO() << "connected to backend "
                      << parsed.StringField("version");
    return true;
}

void PipeClient::CountFailure(int weight) {
    _failureWeight += weight;
    if (_failureWeight >= c_BreakerThreshold) {
        _retryAfter = std::chrono::steady_clock::now() + c_BreakerCooldown;
        MACISHTYPE_NOTICE() << "circuit breaker open";
    }
}

std::optional<std::string> PipeClient::Call(const std::string &request,
                                            bool handForeground) {
    if (std::chrono::steady_clock::now() < _retryAfter) {
        return std::nullopt; // breaker open: fail fast
    }
    if (!EnsureConnected()) {
        return std::nullopt;
    }
    // A reconnect that follows reaches either the same host, which keeps
    // the right, or a new one, which has nothing open to act on.
    if (handForeground && !AllowSetForegroundWindow(_hostPid)) {
        MACISHTYPE_INFO() << "cannot let the host take the foreground, error "
                          << GetLastError();
    }
    bool connectionLost = false;
    auto reply = Transact(request, c_CallTimeoutMs, &connectionLost);
    if (!reply && connectionLost) {
        // A dead backend leaves a stale handle behind: one reconnect
        // (which may spawn a fresh host) lets the call that discovered
        // the corpse still land. Only a lost connection may replay —
        // anything else risks double-processing on a live backend.
        Disconnect();
        if (!EnsureConnected()) {
            return std::nullopt;
        }
        reply = Transact(request, c_CallTimeoutMs);
    }
    if (!reply) {
        Disconnect();
        CountFailure(c_CallFailure);
        return std::nullopt;
    }
    _failureWeight = 0;
    // Not at the handshake: a host can complete that and die on every
    // request.
    _spawnCooldownMs = 0;
    return reply;
}

} // namespace MacishType::Windows
