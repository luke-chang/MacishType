#include "PipeServer.h"

#include <aclapi.h>
#include <sddl.h>

#include <condition_variable>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <optional>

#include "../Common/Log.h"
#include "../Common/PipePeer.h"
#include "../Common/PipeProtocol.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

// One reserved slot. lastActivity/serving/inRequest are read by the eviction
// scan on another thread while this instance's own thread writes them.
struct PipeInstance {
    HANDLE pipe = INVALID_HANDLE_VALUE;
    std::atomic<ULONGLONG> lastActivity{0};
    std::atomic<bool> serving{false};
    std::atomic<bool> inRequest{false};
    // Set by MaybeEvict before it breaks the connection, so the disconnect
    // that follows is reported as an eviction, not as the peer leaving.
    std::atomic<bool> evictedByHost{false};
    // The current connection's id: written on accept by the instance's own
    // thread, copied into the request and disconnect posts.
    uint64_t connection = 0;
};

namespace {

// The whole pool. Holding all of them is the security property; the count
// also caps concurrent hot connections (the LRU keeps typing working past
// it). Two slots are kept free so a new client does not race the eviction
// it triggers.
constexpr int c_PipeInstances = 32;
constexpr int c_FreeInstances = 2;

// Heap-held so an abandoned request (host stopping mid-call) cannot leave the
// loop thread writing into a serve thread's dead stack.
struct PendingReply {
    std::mutex mutex;
    std::condition_variable cv;
    std::string reply;
    bool ready = false;
};

// Whether the token is an AppContainer's, a restricted one, or below medium
// integrity: any of the sandboxes a TIP may be typing in.
bool IsSandboxedToken(HANDLE token) {
    DWORD appContainer = 1;
    DWORD size = 0;
    if (!GetTokenInformation(token, TokenIsAppContainer, &appContainer,
                             sizeof(appContainer), &size) ||
        appContainer != 0 || IsTokenRestricted(token)) {
        return true;
    }
    alignas(TOKEN_MANDATORY_LABEL)
        BYTE buffer[sizeof(TOKEN_MANDATORY_LABEL) + SECURITY_MAX_SID_SIZE];
    if (!GetTokenInformation(token, TokenIntegrityLevel, buffer,
                             sizeof(buffer), &size)) {
        return true;
    }
    PSID label = reinterpret_cast<TOKEN_MANDATORY_LABEL *>(buffer)->Label.Sid;
    DWORD integrity =
        *GetSidSubAuthority(label, *GetSidSubAuthorityCount(label) - 1);
    return integrity < SECURITY_MANDATORY_MEDIUM_RID;
}

// Judges the identity that wrote the message last read from `pipe`. A
// client that withholds its token (an anonymous connection) counts as
// sandboxed.
bool IsSandboxedClient(HANDLE pipe) {
    if (!ImpersonateNamedPipeClient(pipe)) {
        return true;
    }
    HANDLE token = nullptr;
    BOOL opened =
        OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token);
    if (!RevertToSelf()) {
        // The thread would go on serving as the client.
        MACISHTYPE_FAULT() << "pipe server: cannot stop impersonating, error "
                           << GetLastError();
        std::abort();
    }
    if (!opened) {
        return true;
    }
    bool sandboxed = IsSandboxedToken(token);
    CloseHandle(token);
    return sandboxed;
}

// Sandboxed TIPs (AppContainer, restricted tokens) verify this server by
// its image path, which takes PROCESS_QUERY_LIMITED_INFORMATION on the
// process; the default DACL grants a sandbox nothing.
void GrantSandboxedClientQueryAccess() {
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    DWORD error = GetSecurityInfo(GetCurrentProcess(), SE_KERNEL_OBJECT,
                                  DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                  &dacl, nullptr, &descriptor);
    if (error != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "pipe server: cannot read the process DACL, "
                              "error "
                           << error;
        return;
    }
    if (dacl == nullptr) {
        // A null DACL already grants everyone everything; merging into it
        // would instead lock the process down to the two entries below.
        LocalFree(descriptor);
        return;
    }
    BYTE packages[SECURITY_MAX_SID_SIZE];
    BYTE restricted[SECURITY_MAX_SID_SIZE];
    DWORD packagesSize = sizeof(packages);
    DWORD restrictedSize = sizeof(restricted);
    if (!CreateWellKnownSid(WinBuiltinAnyPackageSid, nullptr, packages,
                            &packagesSize) ||
        !CreateWellKnownSid(WinRestrictedCodeSid, nullptr, restricted,
                            &restrictedSize)) {
        MACISHTYPE_ERROR() << "pipe server: cannot build the sandbox SIDs, "
                              "error "
                           << GetLastError();
        LocalFree(descriptor);
        return;
    }
    EXPLICIT_ACCESS_W entries[2] = {};
    for (EXPLICIT_ACCESS_W &entry : entries) {
        entry.grfAccessPermissions = PROCESS_QUERY_LIMITED_INFORMATION;
        entry.grfAccessMode = GRANT_ACCESS;
        entry.grfInheritance = NO_INHERITANCE;
        entry.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        entry.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    }
    entries[0].Trustee.ptstrName = reinterpret_cast<LPWSTR>(packages);
    entries[1].Trustee.ptstrName = reinterpret_cast<LPWSTR>(restricted);
    PACL merged = nullptr;
    error = SetEntriesInAclW(2, entries, dacl, &merged);
    if (error == ERROR_SUCCESS) {
        error = SetSecurityInfo(GetCurrentProcess(), SE_KERNEL_OBJECT,
                                DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                merged, nullptr);
        LocalFree(merged);
    }
    LocalFree(descriptor);
    if (error != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "pipe server: cannot open the process to "
                              "sandboxed clients, error "
                           << error;
        return;
    }
    MACISHTYPE_INFO() << "pipe server: process opened to sandboxed clients";
}

// One overlapped pipe instance with the per-user DACL; `first` claims the
// name. The pipe is local, so remote clients are refused. On failure the
// last error describes it and the caller emits the one log line.
HANDLE CreatePipeHandle(bool first) {
    std::wstring name = PipeName();
    std::wstring sddl = PipeSecurityDescriptor();
    if (name.empty() || sddl.empty()) {
        SetLastError(ERROR_INVALID_NAME);
        return INVALID_HANDLE_VALUE;
    }
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            sddl.c_str(), SDDL_REVISION_1, &descriptor, nullptr)) {
        return INVALID_HANDLE_VALUE; // last error set by the API
    }
    SECURITY_ATTRIBUTES attributes = {sizeof(attributes), descriptor, FALSE};
    DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
    if (first) {
        openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
    }
    HANDLE pipe = CreateNamedPipeW(
        name.c_str(), openMode,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT |
            PIPE_REJECT_REMOTE_CLIENTS,
        c_PipeInstances, c_MaxMessageBytes, c_MaxMessageBytes, 0, &attributes);
    DWORD error = pipe == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    LocalFree(descriptor);
    SetLastError(error);
    return pipe;
}

// Who holds the name when the first instance cannot be claimed: another copy
// of this host racing to start (routine), or something else that squatted it
// (worth a persistent record). Nothing is sent over the connection.
void ReportPipeOwner() {
    HANDLE pipe = CreateFileW(PipeName().c_str(), GENERIC_READ | GENERIC_WRITE,
                              0, nullptr, OPEN_EXISTING,
                              SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION |
                                  SECURITY_EFFECTIVE_ONLY,
                              nullptr);
    if (pipe == INVALID_HANDLE_VALUE) {
        MACISHTYPE_INFO() << "pipe server: another instance owns the pipe "
                             "(owner not reachable, error "
                          << GetLastError() << ")";
        return;
    }
    PipeServerIdentity owner = PipeServerOf(pipe);
    CloseHandle(pipe);
    std::wstring self = ProcessImageNtPath(GetCurrentProcessId());
    if (!owner.imagePath.empty() && !self.empty() &&
        SameIgnoringCase(owner.imagePath, self)) {
        MACISHTYPE_INFO() << "pipe server: another instance owns the pipe";
        return;
    }
    MACISHTYPE_NOTICE() << "pipe server: pipe name held by another program, "
                           "pid "
                        << owner.pid << ", image " << Narrow(owner.imagePath);
}

// Issues an overlapped pipe op and waits for it or the stop event. The
// OVERLAPPED lives here for the whole op, so a stop can never leave a pending
// op writing into a caller's dead stack; on stop the op is canceled and
// drained first. `issue(&ov)` runs the Win32 call; ConnectNamedPipe's
// synchronous "already connected" (ERROR_PIPE_CONNECTED) counts as success.
// Returns false on stop or failure alike — the caller reads _stopping to tell
// them apart. *bytes receives the transferred count when given.
template <typename Issue>
bool PerformOverlapped(HANDLE pipe, HANDLE ioEvent, HANDLE stopEvent,
                       Issue &&issue, DWORD *bytes = nullptr) {
    OVERLAPPED ov = {};
    ov.hEvent = ioEvent;
    ResetEvent(ioEvent);
    BOOL ok = issue(&ov);
    if (!ok) {
        DWORD error = GetLastError();
        if (error == ERROR_PIPE_CONNECTED) {
            return true; // connect: already connected, no I/O queued
        }
        if (error != ERROR_IO_PENDING) {
            return false; // synchronous failure
        }
        HANDLE handles[2] = {stopEvent, ioEvent};
        if (WaitForMultipleObjects(2, handles, FALSE, INFINITE) !=
            WAIT_OBJECT_0 + 1) {
            CancelIoEx(pipe, &ov);
            DWORD drained = 0;
            GetOverlappedResult(pipe, &ov, &drained, TRUE);
            return false;
        }
    }
    // Completed: synchronously (ok) or after the pending wait.
    DWORD transferred = 0;
    if (!GetOverlappedResult(pipe, &ov, &transferred, FALSE)) {
        return false;
    }
    if (bytes != nullptr) {
        *bytes = transferred;
    }
    return true;
}

} // namespace

PipeServer::PipeServer(EventLoop *loop, Handler handler,
                       DisconnectHandler disconnected)
    : _loop(loop), _handler(std::move(handler)),
      _disconnected(std::move(disconnected)) {}

PipeServer::~PipeServer() { Stop(); }

bool PipeServer::Start() {
    GrantSandboxedClientQueryAccess();
    _stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (_stopEvent == nullptr) {
        MACISHTYPE_ERROR() << "pipe server: cannot create the stop event, "
                              "error "
                           << GetLastError();
        return false;
    }
    // Reserve every slot before serving: once this host holds all of them,
    // nMaxInstances stops anyone else from adding one. Losing the race for
    // any slot means another program already joined the name.
    for (int i = 0; i < c_PipeInstances; ++i) {
        HANDLE pipe = CreatePipeHandle(i == 0);
        if (pipe == INVALID_HANDLE_VALUE) {
            DWORD error = GetLastError();
            // A server already on the name denies the first instance, or
            // turns it away as busy once it holds every slot.
            if (i == 0 &&
                (error == ERROR_ACCESS_DENIED || error == ERROR_PIPE_BUSY)) {
                ReportPipeOwner();
            } else {
                MACISHTYPE_FAULT() << "pipe server: could not reserve instance "
                                   << i << " of " << c_PipeInstances
                                   << ", error " << error;
            }
            for (auto &inst : _instances) {
                CloseHandle(inst->pipe);
            }
            _instances.clear();
            CloseHandle(_stopEvent);
            _stopEvent = nullptr;
            return false;
        }
        auto inst = std::make_unique<PipeInstance>();
        inst->pipe = pipe;
        _instances.push_back(std::move(inst));
    }
    for (auto &inst : _instances) {
        PipeInstance *raw = inst.get();
        _threads.emplace_back([this, raw]() { InstanceLoop(raw); });
    }
    MACISHTYPE_INFO() << "pipe server: reserved " << c_PipeInstances
                      << " instances";
    return true;
}

void PipeServer::Stop() {
    if (_stopping.exchange(true)) {
        return;
    }
    if (_stopEvent != nullptr) {
        // Breaks the overlapped waits; serve threads waiting on a loop reply
        // notice _stopping on their next poll.
        SetEvent(_stopEvent);
    }
    for (auto &thread : _threads) {
        if (thread.joinable()) {
            thread.join();
        }
    }
    _threads.clear();
    for (auto &inst : _instances) {
        if (inst->pipe != INVALID_HANDLE_VALUE) {
            DisconnectNamedPipe(inst->pipe);
            CloseHandle(inst->pipe);
            inst->pipe = INVALID_HANDLE_VALUE;
        }
    }
    _instances.clear();
    if (_stopEvent != nullptr) {
        CloseHandle(_stopEvent);
        _stopEvent = nullptr;
    }
}

void PipeServer::InstanceLoop(PipeInstance *inst) {
    HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ioEvent == nullptr) {
        return;
    }
    while (!_stopping.load()) {
        if (!PerformOverlapped(
                inst->pipe, ioEvent, _stopEvent,
                [&](OVERLAPPED *ov) { return ConnectNamedPipe(inst->pipe, ov); })) {
            if (_stopping.load()) {
                break;
            }
            DisconnectNamedPipe(inst->pipe); // failed connect: recycle the slot
            continue;
        }

        // Requests are judged by the process behind them, so a client the
        // kernel cannot name is not served.
        DWORD clientPid = 0;
        if (!GetNamedPipeClientProcessId(inst->pipe, &clientPid)) {
            MACISHTYPE_ERROR() << "pipe server: client pid unknown, error "
                               << GetLastError();
            DisconnectNamedPipe(inst->pipe);
            continue;
        }
        inst->connection = _nextConnection.fetch_add(1);
        inst->evictedByHost.store(false);
        inst->lastActivity.store(GetTickCount64());
        inst->serving.store(true);
        _serving.fetch_add(1);
        MACISHTYPE_INFO() << "pipe server: client connected, pid " << clientPid;
        MaybeEvict(inst);

        ServeConnection(inst, ioEvent, clientPid);

        inst->inRequest.store(false);
        inst->serving.store(false);
        _serving.fetch_sub(1);
        FlushFileBuffers(inst->pipe);
        DisconnectNamedPipe(inst->pipe);
        bool evicted = inst->evictedByHost.load();
        MACISHTYPE_INFO() << "pipe server: client disconnected, pid "
                          << clientPid << (evicted ? " (evicted)" : "");
        if (_disconnected) {
            _loop->Post([handler = _disconnected,
                         connection = inst->connection, evicted]() {
                handler(connection, evicted);
            });
        }
    }
    CloseHandle(ioEvent);
}

void PipeServer::ServeConnection(PipeInstance *inst, HANDLE ioEvent,
                                 DWORD clientPid) {
    // Held only while a client is connected, so the idle instances waiting
    // for one do not each pin a message-sized buffer.
    std::vector<char> buffer(c_MaxMessageBytes);
    // Judged at the first request, the earliest a client's token can be
    // read: impersonation takes the identity of a message read.
    std::optional<bool> sandboxed;
    for (;;) {
        if (_stopping.load()) {
            break;
        }
        DWORD bytes = 0;
        // A false here can mean stop, the client disconnecting, or eviction
        // (MaybeEvict on another thread breaking this read).
        if (!PerformOverlapped(
                inst->pipe, ioEvent, _stopEvent,
                [&](OVERLAPPED *ov) {
                    return ReadFile(inst->pipe, buffer.data(),
                                    c_MaxMessageBytes, nullptr, ov);
                },
                &bytes)) {
            break;
        }
        if (bytes == 0) {
            break;
        }

        inst->lastActivity.store(GetTickCount64());
        inst->inRequest.store(true);
        if (!sandboxed) {
            sandboxed = IsSandboxedClient(inst->pipe);
            if (*sandboxed) {
                MACISHTYPE_INFO() << "pipe server: pid " << clientPid
                                  << " is sandboxed";
            }
        }
        auto pending = std::make_shared<PendingReply>();
        std::string request(buffer.data(), bytes);
        _loop->Post([pending, request = std::move(request),
                     handler = _handler, connection = inst->connection,
                     clientPid, sandboxed = *sandboxed]() {
            std::string result =
                handler(request, connection, clientPid, sandboxed);
            {
                std::lock_guard<std::mutex> lock(pending->mutex);
                pending->reply = std::move(result);
                pending->ready = true;
            }
            pending->cv.notify_all();
        });
        std::string reply;
        {
            std::unique_lock<std::mutex> lock(pending->mutex);
            while (!pending->ready && !_stopping.load()) {
                pending->cv.wait_for(lock, std::chrono::milliseconds(50));
            }
            if (!pending->ready) {
                break; // stopping; abandon the reply
            }
            reply = std::move(pending->reply);
        }

        if (!PerformOverlapped(inst->pipe, ioEvent, _stopEvent,
                               [&](OVERLAPPED *ov) {
                                   return WriteFile(
                                       inst->pipe, reply.data(),
                                       static_cast<DWORD>(reply.size()),
                                       nullptr, ov);
                               })) {
            break;
        }
        // Idle again: eligible for eviction until the next request.
        inst->inRequest.store(false);
    }
}

void PipeServer::MaybeEvict(PipeInstance *justConnected) {
    if (_serving.load() <= c_PipeInstances - c_FreeInstances) {
        return;
    }
    std::lock_guard<std::mutex> lock(_evictMutex);
    // The least-recently-used idle connection. The focus application is the
    // one typing, so its activity is the most recent and it is never chosen.
    // inRequest is checked to avoid disconnecting mid-reply, but it is set
    // without this lock, so a victim that begins a request in the same
    // instant still loses its reply; the client replays on the broken pipe
    // (Call's connectionLost path), which is safe because an evicted client
    // is by definition not the one typing.
    PipeInstance *victim = nullptr;
    ULONGLONG oldest = (std::numeric_limits<ULONGLONG>::max)();
    for (auto &inst : _instances) {
        PipeInstance *raw = inst.get();
        if (raw == justConnected || !raw->serving.load() ||
            raw->inRequest.load()) {
            continue;
        }
        ULONGLONG activity = raw->lastActivity.load();
        if (activity < oldest) {
            oldest = activity;
            victim = raw;
        }
    }
    if (victim != nullptr) {
        MACISHTYPE_INFO() << "pipe server: evicting an idle client to free a "
                             "slot";
        // Breaks the victim's parked ReadFile; its thread recycles the slot.
        victim->evictedByHost.store(true);
        DisconnectNamedPipe(victim->pipe);
    }
}

} // namespace MacishType::Windows
