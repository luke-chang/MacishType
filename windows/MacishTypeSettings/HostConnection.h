#pragma once

#include <windows.h>

#include <optional>
#include <string>

namespace MacishType::Windows {

struct PipeServerIdentity;

// Asks the host for its engines' states off the UI thread, over a pipe
// connection of its own each time, which also has the host post
// EngineStatesMessage() to `window` when they change. The reply comes as
// `answered` posted to `window`, and the exit of the host that last
// answered as `gone`. A server other than the host installed beside this
// app counts as no host.
class HostConnection {
public:
    HostConnection() = default;
    ~HostConnection();
    HostConnection(const HostConnection &) = delete;
    HostConnection &operator=(const HostConnection &) = delete;

    struct Reply {
        // Whether a host was there to ask; a busy one only if it answered
        // before.
        bool reached = false;
        // What it answered; nullopt when it did not.
        std::optional<std::string> json;
    };

    bool Start(HWND window, UINT answered, UINT gone);
    // Asks again; while a question is out, once it is answered.
    void Query();
    // On `answered`.
    Reply TakeReply();

private:
    struct Answer {
        std::optional<std::string> reply;
        // The host's process; 0 when no host was reached.
        DWORD hostPid = 0;
        // A host there, but with no instance free.
        bool busy = false;
    };

    static void CALLBACK OnWork(PTP_CALLBACK_INSTANCE, void *context,
                                PTP_WORK);
    static void CALLBACK OnExited(PTP_CALLBACK_INSTANCE, void *context,
                                  PTP_WAIT, TP_WAIT_RESULT);
    // Watches the host's process for its exit.
    void Watch(DWORD pid);
    void StopWatching();
    bool IsInstalledHost(const PipeServerIdentity &server);

    HWND _window = nullptr;
    UINT _answered = 0;
    UINT _gone = 0;
    PTP_WORK _work = nullptr;
    PTP_WAIT _exit = nullptr;
    // The host watched, whose pid no other process takes while it is open.
    HANDLE _process = nullptr;
    // UI thread only.
    bool _asking = false;
    bool _askAgain = false;
    // Written by the work, taken on the UI thread once it posts.
    SRWLOCK _lock = SRWLOCK_INIT;
    Answer _answer;
    // The server last refused or whose last call failed, 0 for none; the
    // work's alone, as one runs at a time.
    DWORD _failingPid = 0;
};

} // namespace MacishType::Windows
