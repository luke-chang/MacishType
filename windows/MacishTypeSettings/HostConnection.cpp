#include "HostConnection.h"

#include <string>
#include <utility>

#include "../Common/Log.h"
#include "../Common/ModulePath.h"
#include "../Common/PipePeer.h"
#include "../Common/PipeProtocol.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

namespace {

// How long to wait for a free instance while the host evicts an idle one.
constexpr DWORD c_BusyWaitMs = 1000;

// Sets `busy` when a host is there with no instance free.
HANDLE OpenHostPipe(bool &busy) {
    std::wstring name = PipeName();
    if (name.empty()) {
        return INVALID_HANDLE_VALUE;
    }
    auto open = [&name] {
        // Identification only, as the TIP connects: the host reads the
        // client's token to tell a sandbox and needs no more.
        return CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                           nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT |
                               SECURITY_IDENTIFICATION |
                               SECURITY_EFFECTIVE_ONLY,
                           nullptr);
    };
    HANDLE pipe = open();
    if (pipe != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY) {
        return pipe;
    }
    if (!WaitNamedPipeW(name.c_str(), c_BusyWaitMs)) {
        // Short of timing out, the wait fails for a pipe gone since.
        busy = GetLastError() == ERROR_SEM_TIMEOUT;
        return INVALID_HANDLE_VALUE;
    }
    pipe = open();
    busy = pipe == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY;
    return pipe;
}

// One engineStates call on `pipe`, naming `window` for the host's notices;
// nullopt with `error` set when it fails.
std::optional<std::string> Transact(HANDLE pipe, HWND window, DWORD &error) {
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr)) {
        error = GetLastError();
        return std::nullopt;
    }
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (done == nullptr) {
        error = GetLastError();
        return std::nullopt;
    }
    std::string request = R"({"method":"engineStates","callback":)" +
                          std::to_string(HwndToWire(window)) + "}";
    std::string reply(c_MaxMessageBytes, '\0');
    OVERLAPPED overlapped{};
    overlapped.hEvent = done;
    DWORD bytes = 0;
    BOOL ok = TransactNamedPipe(pipe, request.data(),
                                static_cast<DWORD>(request.size()),
                                reply.data(), c_MaxMessageBytes, &bytes,
                                &overlapped);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(done, c_CallTimeoutMs) != WAIT_OBJECT_0) {
            CancelIoEx(pipe, &overlapped);
        }
        // Waits out a canceled call, which still writes into `reply`.
        ok = GetOverlappedResult(pipe, &overlapped, &bytes, TRUE);
    }
    error = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(done);
    if (!ok) {
        return std::nullopt;
    }
    reply.resize(bytes);
    return reply;
}

} // namespace

HostConnection::~HostConnection() {
    if (_work != nullptr) {
        WaitForThreadpoolWorkCallbacks(_work, FALSE);
        CloseThreadpoolWork(_work);
    }
    if (_exit != nullptr) {
        StopWatching();
        CloseThreadpoolWait(_exit);
    }
}

bool HostConnection::Start(HWND window, UINT answered, UINT gone) {
    _window = window;
    _answered = answered;
    _gone = gone;
    _work = CreateThreadpoolWork(OnWork, this, nullptr);
    _exit = CreateThreadpoolWait(OnExited, this, nullptr);
    if (_work == nullptr || _exit == nullptr) {
        MACISHTYPE_ERROR() << "settings: cannot ask the host, error "
                           << GetLastError();
        // Query then asks nothing.
        if (_work != nullptr) {
            CloseThreadpoolWork(std::exchange(_work, nullptr));
        }
        if (_exit != nullptr) {
            CloseThreadpoolWait(std::exchange(_exit, nullptr));
        }
        return false;
    }
    // An elevated app lets the host's notices through, as the TIP does its
    // doorbell.
    ChangeWindowMessageFilterEx(window, EngineStatesMessage(), MSGFLT_ALLOW,
                                nullptr);
    return true;
}

void HostConnection::Query() {
    if (_work == nullptr) {
        return;
    }
    if (_asking) {
        _askAgain = true;
        return;
    }
    _asking = true;
    SubmitThreadpoolWork(_work);
}

HostConnection::Reply HostConnection::TakeReply() {
    AcquireSRWLockExclusive(&_lock);
    Answer answer = std::exchange(_answer, Answer());
    ReleaseSRWLockExclusive(&_lock);
    _asking = false;
    if (answer.hostPid != 0 && answer.hostPid != GetProcessId(_process)) {
        Watch(answer.hostPid);
    }
    if (_askAgain) {
        _askAgain = false;
        Query();
    }
    // A busy pipe is the host watched only while that one runs; another
    // has said nothing yet.
    bool busy = answer.busy && _process != nullptr &&
                WaitForSingleObject(_process, 0) == WAIT_TIMEOUT;
    return {answer.hostPid != 0 || busy, std::move(answer.reply)};
}

void HostConnection::Watch(DWORD pid) {
    StopWatching();
    _process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                           FALSE, pid);
    if (_process == nullptr) {
        DWORD error = GetLastError();
        // A host already gone is told as one going.
        if (error == ERROR_INVALID_PARAMETER) {
            PostMessageW(_window, _gone, 0, 0);
            return;
        }
        MACISHTYPE_ERROR() << "settings: cannot watch the host's process, "
                              "error "
                           << error;
        return;
    }
    SetThreadpoolWait(_exit, _process, nullptr);
}

void HostConnection::StopWatching() {
    SetThreadpoolWait(_exit, nullptr, nullptr);
    WaitForThreadpoolWaitCallbacks(_exit, TRUE);
    if (_process != nullptr) {
        CloseHandle(_process);
        _process = nullptr;
    }
}

bool HostConnection::IsInstalledHost(const PipeServerIdentity &server) {
    std::filesystem::path directory = ModuleDirectory();
    std::wstring installed = directory.empty()
                                 ? std::wstring()
                                 : FileNtPath(directory / L"MacishTypeHost.exe");
    if (!installed.empty() && SameIgnoringCase(server.imagePath, installed)) {
        return true;
    }
    // Once for each: a stranger is asked again every few seconds.
    if (server.pid != _failingPid) {
        _failingPid = server.pid;
        MACISHTYPE_ERROR() << "settings: unexpected pipe server: pid "
                           << server.pid << ", image "
                           << Narrow(server.imagePath) << ", expected "
                           << Narrow(installed);
    }
    return false;
}

void CALLBACK HostConnection::OnWork(PTP_CALLBACK_INSTANCE, void *context,
                                     PTP_WORK) {
    auto *connection = static_cast<HostConnection *>(context);
    Answer answer;
    HANDLE pipe = OpenHostPipe(answer.busy);
    if (pipe != INVALID_HANDLE_VALUE) {
        // The connection names the server, as long as it stays open. Only
        // the installed host is told this window's handle.
        PipeServerIdentity server = PipeServerOf(pipe);
        if (connection->IsInstalledHost(server)) {
            answer.hostPid = server.pid;
            DWORD error = ERROR_SUCCESS;
            answer.reply = Transact(pipe, connection->_window, error);
            // Logged once for each host that keeps failing.
            if (!answer.reply && connection->_failingPid != answer.hostPid) {
                MACISHTYPE_ERROR() << "settings: engineStates failed, error "
                                   << error;
            }
            connection->_failingPid = answer.reply ? 0 : answer.hostPid;
        }
        CloseHandle(pipe);
    }
    AcquireSRWLockExclusive(&connection->_lock);
    connection->_answer = std::move(answer);
    ReleaseSRWLockExclusive(&connection->_lock);
    PostMessageW(connection->_window, connection->_answered, 0, 0);
}

void CALLBACK HostConnection::OnExited(PTP_CALLBACK_INSTANCE, void *context,
                                       PTP_WAIT, TP_WAIT_RESULT) {
    auto *connection = static_cast<HostConnection *>(context);
    PostMessageW(connection->_window, connection->_gone, 0, 0);
}

} // namespace MacishType::Windows
