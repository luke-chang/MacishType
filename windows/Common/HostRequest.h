#pragma once

#include <windows.h>

#include <atomic>
#include <string_view>

#include "Log.h"

namespace MacishType::Windows {

// The line a program that cannot start the host itself writes to the event
// log channel: a text service in a sandbox or an elevated application, or
// the Find Input Code window, which may be elevated too. A scheduled task
// triggered by this exact text starts the host, with the user's ordinary
// token; every sandbox a text service runs in can write to the channel.
// The scripts that register such a task hold their own copy of the string.
inline constexpr char c_HostRequestMessage[] = "host requested";

// Writes it, unless this process did in the last `intervalMs`: each request
// starts a host of its own, and the task takes over a second to answer. The
// task matches the whole line, so who asks goes on another.
inline void RequestHost(std::string_view asker, ULONGLONG intervalMs) {
    static std::atomic<ULONGLONG> lastRequest{0};
    ULONGLONG now = GetTickCount64();
    ULONGLONG last = lastRequest.load();
    if ((last != 0 && now - last < intervalMs) ||
        !lastRequest.compare_exchange_strong(last, now)) {
        return;
    }
    MACISHTYPE_NOTICE() << asker << " asks the task for a host";
    MACISHTYPE_NOTICE() << c_HostRequestMessage;
}

} // namespace MacishType::Windows
