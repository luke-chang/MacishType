#pragma once

#include <windows.h>

#include <string>

#include "PipeProtocol.h"

namespace MacishType::Windows {

// Sends `request` over `pipe`, a client's end opened for overlapped I/O and
// in message read mode, and takes the whole reply, giving up after
// `timeoutMs` or once `stop`, when there is one, is set. `done` is an event
// for the calls to use, and `buffer` holds c_PipeBufferBytes, which nearly
// every reply fits.
//
// Returns ERROR_SUCCESS or what failed: ERROR_OPERATION_ABORTED for a call
// given up, ERROR_MORE_DATA for a reply over c_MaxReplyBytes. Whatever
// failed, the connection has to go: what comes next on it may still answer
// this request.
inline DWORD TransactPipe(HANDLE pipe, const std::string &request,
                          DWORD timeoutMs, HANDLE done, HANDLE stop,
                          char *buffer, std::string &reply) {
    OVERLAPPED overlapped;
    DWORD bytes = 0;
    auto perform = [&](auto issue) -> DWORD {
        ResetEvent(done);
        overlapped = {};
        overlapped.hEvent = done;
        if (!issue()) {
            if (DWORD error = GetLastError(); error != ERROR_IO_PENDING) {
                return error;
            }
            const HANDLE ends[] = {done, stop};
            if (WaitForMultipleObjects(stop != nullptr ? 2 : 1, ends, FALSE,
                                       timeoutMs) != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &overlapped);
            }
        }
        // Waits out a canceled call, which still writes its OVERLAPPED and
        // its buffer.
        return GetOverlappedResult(pipe, &overlapped, &bytes, TRUE)
                   ? ERROR_SUCCESS
                   : GetLastError();
    };
    DWORD error = perform([&] {
        return TransactNamedPipe(pipe, const_cast<char *>(request.data()),
                                 static_cast<DWORD>(request.size()), buffer,
                                 c_PipeBufferBytes, nullptr, &overlapped);
    });
    reply.clear();
    // The buffer took what it holds of a longer reply. The host writes each
    // in one go, so the rest is there to read without a wait.
    while (error == ERROR_MORE_DATA) {
        reply.append(buffer, c_PipeBufferBytes);
        if (reply.size() >= c_MaxReplyBytes) {
            return error;
        }
        error = perform([&] {
            return ReadFile(pipe, buffer, c_PipeBufferBytes, nullptr,
                            &overlapped);
        });
    }
    if (error == ERROR_SUCCESS) {
        reply.append(buffer, bytes);
    }
    return error;
}

} // namespace MacishType::Windows
