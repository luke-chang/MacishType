#include "PipeServer.h"

#include <sddl.h>

#include <condition_variable>
#include <mutex>
#include <vector>

#include "../Common/Log.h"
#include "../Common/PipeProtocol.h"

namespace MacishType::Windows {

namespace {

// One pipe instance with the per-user DACL; `first` claims the name so a
// squatter fails loudly.
HANDLE CreatePipeInstance(bool first) {
    std::wstring name = PipeName();
    std::wstring sddl = PipeSecurityDescriptor();
    if (name.empty() || sddl.empty()) {
        MACISHTYPE_ERROR() << "pipe server: cannot resolve the user SID";
        return INVALID_HANDLE_VALUE;
    }
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
        MACISHTYPE_ERROR() << "pipe server: bad SDDL";
        return INVALID_HANDLE_VALUE;
    }
    SECURITY_ATTRIBUTES attributes = {sizeof(attributes), descriptor, FALSE};
    DWORD openMode = PIPE_ACCESS_DUPLEX;
    if (first) {
        openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
    }
    HANDLE pipe = CreateNamedPipeW(
        name.c_str(), openMode,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
        PIPE_UNLIMITED_INSTANCES, c_MaxMessageBytes, c_MaxMessageBytes, 0,
        &attributes);
    LocalFree(descriptor);
    if (pipe == INVALID_HANDLE_VALUE) {
        if (first && GetLastError() == ERROR_ACCESS_DENIED) {
            // FILE_FLAG_FIRST_PIPE_INSTANCE: a concurrent instance owns the
            // name — routine when several TIPs revive the backend at once.
            MACISHTYPE_INFO() << "pipe server: another instance owns the pipe";
        } else {
            MACISHTYPE_ERROR() << "pipe server: create failed, error "
                               << GetLastError();
        }
    }
    return pipe;
}

} // namespace

PipeServer::PipeServer(EventLoop *loop, Handler handler,
                       DisconnectHandler disconnected)
    : _loop(loop), _handler(std::move(handler)),
      _disconnected(std::move(disconnected)) {}

PipeServer::~PipeServer() { Stop(); }

bool PipeServer::Start() {
    // The first instance is created up front so a squatted name fails
    // Start() loudly instead of dying silently on the accept thread.
    HANDLE first = CreatePipeInstance(true);
    if (first == INVALID_HANDLE_VALUE) {
        return false;
    }
    _pendingPipe.store(first);
    _acceptThread = std::thread([this]() { AcceptLoop(); });
    return true;
}

void PipeServer::Stop() {
    if (_stopping.exchange(true)) {
        return;
    }
    HANDLE pending = _pendingPipe.exchange(INVALID_HANDLE_VALUE);
    if (pending != INVALID_HANDLE_VALUE) {
        // Breaks a parked ConnectNamedPipe.
        CloseHandle(pending);
    }
    if (_acceptThread.joinable()) {
        _acceptThread.join();
    }
}

void PipeServer::AcceptLoop() {
    while (!_stopping.load()) {
        HANDLE pipe = _pendingPipe.load();
        if (pipe == INVALID_HANDLE_VALUE) {
            pipe = CreatePipeInstance(false);
            if (pipe == INVALID_HANDLE_VALUE) {
                return;
            }
            _pendingPipe.store(pipe);
        }
        BOOL connected = ConnectNamedPipe(pipe, nullptr) ||
                         GetLastError() == ERROR_PIPE_CONNECTED;
        if (_stopping.load()) {
            if (_pendingPipe.exchange(INVALID_HANDLE_VALUE) !=
                INVALID_HANDLE_VALUE) {
                CloseHandle(pipe);
            }
            return;
        }
        _pendingPipe.store(INVALID_HANDLE_VALUE);
        if (!connected) {
            CloseHandle(pipe);
            continue;
        }
        ULONG clientPid = 0;
        GetNamedPipeClientProcessId(pipe, &clientPid);
        MACISHTYPE_INFO() << "pipe server: client connected, pid "
                          << clientPid;
        // Detached: bounded by the client's lifetime, and teardown only
        // happens after Stop() silenced the accept loop.
        std::thread(&PipeServer::ServeConnection, this, pipe,
                    static_cast<DWORD>(clientPid))
            .detach();
    }
}

void PipeServer::ServeConnection(HANDLE pipe, DWORD clientPid) {
    std::vector<char> buffer(c_MaxMessageBytes);
    for (;;) {
        DWORD bytes = 0;
        if (!ReadFile(pipe, buffer.data(), c_MaxMessageBytes, &bytes,
                      nullptr) ||
            bytes == 0) {
            break;
        }
        std::string request(buffer.data(), bytes);

        // Blocking this connection thread is the intended backpressure:
        // the protocol is synchronous RPC.
        std::mutex mutex;
        std::condition_variable done;
        std::string reply;
        bool ready = false;
        _loop->Post([&]() {
            std::string result = _handler(request);
            {
                std::lock_guard<std::mutex> lock(mutex);
                reply = std::move(result);
                ready = true;
            }
            done.notify_all();
        });
        {
            std::unique_lock<std::mutex> lock(mutex);
            done.wait(lock, [&]() { return ready; });
        }

        DWORD written = 0;
        if (!WriteFile(pipe, reply.data(), static_cast<DWORD>(reply.size()),
                       &written, nullptr)) {
            break;
        }
    }
    FlushFileBuffers(pipe);
    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
    MACISHTYPE_INFO() << "pipe server: client disconnected, pid "
                      << clientPid;
    if (_disconnected) {
        _loop->Post([handler = _disconnected, clientPid]() {
            handler(clientPid);
        });
    }
}

} // namespace MacishType::Windows
