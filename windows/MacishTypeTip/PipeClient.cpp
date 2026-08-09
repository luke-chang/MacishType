#include "PipeClient.h"

#include "../Common/JsonReader.h"
#include "../Common/PipeProtocol.h"
#include "../Common/StringConvert.h"
#include "Trace.h"

namespace MacishType::Windows {

namespace {

constexpr auto c_BreakerCooldown = std::chrono::seconds(5);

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

std::optional<std::string> PipeClient::Transact(const std::string &request) {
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
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        DWORD wait = WaitForSingleObject(_transactEvent, c_CallTimeoutMs);
        if (wait != WAIT_OBJECT_0) {
            // The connection's request/reply pairing is now ambiguous —
            // cancel and drop it. The canceled call still writes its
            // OVERLAPPED and buffer, so wait for it before they go.
            CancelIoEx(_pipe, &overlapped);
            GetOverlappedResult(_pipe, &overlapped, &replyBytes, TRUE);
            Trace(L"pipe call timed out");
            return std::nullopt;
        }
        ok = GetOverlappedResult(_pipe, &overlapped, &replyBytes, FALSE);
    }
    if (!ok) {
        return std::nullopt;
    }
    return std::string(_reply.get(), replyBytes);
}

bool PipeClient::EnsureConnected() {
    if (_pipe != INVALID_HANDLE_VALUE) {
        return true;
    }
    std::wstring name = PipeName();
    if (name.empty()) {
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
    std::string hello = R"({"method":"hello","protocol":)" +
                        std::to_string(c_ProtocolVersion) + R"(,"pid":)" +
                        std::to_string(GetCurrentProcessId()) +
                        R"(,"exe":")" + Narrow(HostExeName()) + R"("})";
    auto reply = Transact(hello);
    JsonValue parsed;
    if (!reply || !ParseJson(*reply, &parsed) || !parsed.BoolField("ok")) {
        Trace(L"handshake failed");
        Disconnect();
        return false;
    }
    Trace(L"connected to backend");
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
    auto reply = Transact(request);
    if (!reply) {
        Disconnect();
        _consecutiveFailures++;
        if (_consecutiveFailures >= c_CircuitBreakerThreshold) {
            _retryAfter = now + c_BreakerCooldown;
            Trace(L"circuit breaker open (%d consecutive failures)",
                  _consecutiveFailures);
        }
        return std::nullopt;
    }
    _consecutiveFailures = 0;
    return reply;
}

} // namespace MacishType::Windows
