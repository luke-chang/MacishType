#include "HostLaunch.h"

#include <windows.h>

#include <atomic>

#include "../Common/AccessControl.h"
#include "../Common/Log.h"

namespace MacishType::Windows {

namespace {

// A scheduled task triggered by this exact text in the event log channel
// starts the host; each script that registers one holds its own copy of
// the string. Every sandbox a text service runs in can write to the
// channel.
constexpr char c_HostRequestMessage[] = "host requested";

// Every request starts a host of its own, and the task takes over a second
// to answer, so the threads of one process ask once between them.
constexpr ULONGLONG c_RequestIntervalMs = 5000;

// An administrator with UAC off, or the built-in Administrator, runs
// everything at high integrity, and that is their ordinary token: elevated
// is only the full half of a split token.
bool TokenIsOrdinary() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION_TYPE elevation = TokenElevationTypeFull;
    DWORD uiAccess = 1;
    DWORD size = 0;
    bool ordinary =
        !IsSandboxedToken(token) &&
        GetTokenInformation(token, TokenElevationType, &elevation,
                            sizeof(elevation), &size) &&
        elevation != TokenElevationTypeFull &&
        GetTokenInformation(token, TokenUIAccess, &uiAccess, sizeof(uiAccess),
                            &size) &&
        uiAccess == 0;
    CloseHandle(token);
    return ordinary;
}

} // namespace

bool SpawnsHostDirectly() {
    static const bool direct = TokenIsOrdinary();
    return direct;
}

void RequestHostFromTask() {
    static std::atomic<ULONGLONG> lastRequest{0};
    ULONGLONG now = GetTickCount64();
    ULONGLONG last = lastRequest.load();
    if ((last != 0 && now - last < c_RequestIntervalMs) ||
        !lastRequest.compare_exchange_strong(last, now)) {
        return;
    }
    MACISHTYPE_NOTICE() << c_HostRequestMessage;
}

} // namespace MacishType::Windows
