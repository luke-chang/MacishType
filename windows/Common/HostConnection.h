#pragma once

#include <windows.h>

#include <optional>
#include <string>
#include <vector>

#include "PipeProtocol.h"

namespace MacishType::Windows {

struct PipeServerIdentity;

// An app's questions to the host, asked off the UI thread one at a time,
// each over a pipe connection of its own. A reply comes as `answered` posted
// to the app's window, and the exit of the host that last answered as
// `gone`. A server other than the host installed beside this app counts as
// no host.
class HostConnection {
public:
    // `timeoutMs` is how long the host may take to answer.
    explicit HostConnection(DWORD timeoutMs = c_CallTimeoutMs)
        : _timeoutMs(timeoutMs) {}
    ~HostConnection();
    HostConnection(const HostConnection &) = delete;
    HostConnection &operator=(const HostConnection &) = delete;

    struct Reply {
        // As the question it answers was asked, and whether a newer one of
        // that kind already waited.
        int kind = 0;
        bool superseded = false;
        // Whether a host was there to ask; a busy one only if it answered
        // before.
        bool reached = false;
        // What it answered; nullopt when it did not.
        std::optional<std::string> json;
    };

    // `notice` is the message the host posts to `window` when one of the
    // questions may be answered differently.
    bool Start(HWND window, UINT notice, UINT answered, UINT gone);
    // Asks `request`, a method of PipeProtocol.h as JSON; while a question is
    // out, once it is answered, in place of one of the same `kind` still
    // waiting.
    void Ask(int kind, std::string request);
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
    // The reply to the question out on `pipe`; nullopt with `error` set when the
    // call fails.
    std::optional<std::string> Transact(HANDLE pipe, DWORD &error);
    // Watches the host's process for its exit.
    void Watch(DWORD pid);
    void StopWatching();
    bool IsInstalledHost(const PipeServerIdentity &server);

    struct Question {
        int kind = 0;
        std::string request;
    };

    const DWORD _timeoutMs;
    HWND _window = nullptr;
    UINT _answered = 0;
    UINT _gone = 0;
    PTP_WORK _work = nullptr;
    PTP_WAIT _exit = nullptr;
    // Set as this goes, so a call under way is not waited out.
    HANDLE _stop = nullptr;
    // The host watched, whose pid no other process takes while it is open.
    HANDLE _process = nullptr;
    // UI thread only.
    std::vector<Question> _waiting;
    // Written on the UI thread while the work, which reads it, is not
    // running.
    std::optional<Question> _out;
    // Written by the work, taken on the UI thread once it posts.
    SRWLOCK _lock = SRWLOCK_INIT;
    Answer _answer;
    // The server last refused or whose last call failed, 0 for none; the
    // work's alone, as one runs at a time.
    DWORD _failingPid = 0;
};

} // namespace MacishType::Windows
