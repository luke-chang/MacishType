#include "Shell.h"

#include <windows.h>

#include <tlhelp32.h>
#include <userenv.h>

#include <cwchar>
#include <vector>

namespace MacishType::Windows {

namespace {

// make.ps1's install holds its own copy of the shell's parts.
constexpr wchar_t c_Explorer[] = L"explorer.exe";
constexpr const wchar_t *c_ShellParts[] = {
    L"SearchHost.exe",
    L"StartMenuExperienceHost.exe",
    L"ShellExperienceHost.exe",
    L"TextInputHost.exe",
};
// The code Stop-Process ends a process with: Windows starts the shell
// again when it ends with this code, and not when it ends with 1.
constexpr UINT c_EndExitCode = 0xFFFFFFFF;
constexpr DWORD c_ExitWaitMs = 5000;
constexpr DWORD c_ComeBackWaitMs = 5000;
// For an Explorer Windows has started already but that has no shell window
// yet.
constexpr DWORD c_StartingWaitMs = 30000;
constexpr DWORD c_PollMs = 250;

std::wstring FileName(const std::wstring &path) {
    const size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

bool IsExplorer(const std::wstring &image) {
    return _wcsicmp(FileName(image).c_str(), c_Explorer) == 0;
}

std::wstring Describe(const Holder &holder) {
    return FileName(holder.image) + L" " +
           std::to_wstring(holder.process.dwProcessId);
}

void End(const InstallSession &session, const Holder &target) {
    const std::wstring name = Describe(target);
    HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE |
                                     PROCESS_QUERY_LIMITED_INFORMATION,
                                 FALSE, target.process.dwProcessId);
    if (process == nullptr) {
        const DWORD error = GetLastError();
        session.Log(error == ERROR_INVALID_PARAMETER
                        ? L"already gone: " + name
                        : L"could not open " + name + L": " + ErrorText(error));
        return;
    }
    // The process may have exited since, its identifier going to another.
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user) ||
        CompareFileTime(&created, &target.process.ProcessStartTime) != 0) {
        CloseHandle(process);
        session.Log(L"already gone: " + name);
        return;
    }
    const bool ended = TerminateProcess(process, c_EndExitCode) &&
                       WaitForSingleObject(process, c_ExitWaitMs) ==
                           WAIT_OBJECT_0;
    CloseHandle(process);
    session.Log((ended ? L"ended " : L"could not end ") + name);
}

// Whether Windows starts the shell again once it ended, which
// AutoRestartShell turns off when it is 0.
bool AutoRestartsShell() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    RegGetValueW(HKEY_LOCAL_MACHINE,
                 L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon",
                 L"AutoRestartShell", RRF_RT_REG_DWORD, nullptr, &value,
                 &size);
    return value != 0;
}

// Whether an Explorer of the user's in this session started after `since`.
bool ExplorerStartedSince(const FILETIME &since) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
    }
    bool found = false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found;
         more = Process32NextW(snapshot, &entry)) {
        if (!IsExplorer(entry.szExeFile)) {
            continue;
        }
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                                     entry.th32ProcessID);
        if (process == nullptr) {
            continue;
        }
        DWORD session = 0;
        FILETIME created{}, exited{}, kernel{}, user{};
        found = ProcessIdToSessionId(entry.th32ProcessID, &session) &&
                IsOurs(session, OwnerSid(process)) &&
                GetProcessTimes(process, &created, &exited, &kernel, &user) &&
                CompareFileTime(&created, &since) > 0;
        CloseHandle(process);
    }
    CloseHandle(snapshot);
    return found;
}

// After ending, at `ended`, an Explorer that may have been the shell.
// Windows starts again a shell its own user ended; failing that, it starts
// here as any shell would, from the user's own desktop, with the user's own
// environment rather than this process's. Another Explorer of the user's,
// for folder windows, is no shell.
void StartShellIfGone(const InstallSession &session, const FILETIME &ended) {
    const bool restarts = AutoRestartsShell();
    for (DWORD waited = 0; GetShellWindow() == nullptr; waited += c_PollMs) {
        // Past the usual wait, only an Explorer on its way is waited for.
        if (!restarts || waited >= c_StartingWaitMs ||
            (waited >= c_ComeBackWaitMs && !ExplorerStartedSince(ended))) {
            break;
        }
        Sleep(c_PollMs);
    }
    if (GetShellWindow() != nullptr) {
        return;
    }
    // A primary token has to allow duplicating, an impersonation token
    // impersonating.
    void *environment = nullptr;
    HANDLE token =
        OpenCallerToken(TOKEN_QUERY | TOKEN_DUPLICATE | TOKEN_IMPERSONATE);
    if (token == nullptr ||
        !CreateEnvironmentBlock(&environment, token, FALSE)) {
        session.Log(L"starting explorer with this process's environment: " +
                    ErrorText(GetLastError()));
        environment = nullptr;
    }
    if (token != nullptr) {
        CloseHandle(token);
    }
    wchar_t windows[MAX_PATH] = L"";
    GetSystemWindowsDirectoryW(windows, MAX_PATH);
    const std::wstring explorer = std::wstring(windows) + L"\\" + c_Explorer;
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION started{};
    if (CreateProcessW(explorer.c_str(), nullptr, nullptr, nullptr, FALSE,
                       CREATE_UNICODE_ENVIRONMENT, environment, windows,
                       &startup, &started)) {
        session.Log(L"started explorer " +
                    std::to_wstring(started.dwProcessId));
        CloseHandle(started.hThread);
        CloseHandle(started.hProcess);
    } else {
        session.Log(L"could not start explorer: " + ErrorText(GetLastError()));
    }
    if (environment != nullptr) {
        DestroyEnvironmentBlock(environment);
    }
}

} // namespace

bool RestartedWithShell(const Holder &holder) {
    auto isShell = [](const std::wstring &image) {
        if (!InWindowsDirectory(image)) {
            return false;
        }
        if (IsExplorer(image)) {
            return true;
        }
        const std::wstring name = FileName(image);
        for (const wchar_t *part : c_ShellParts) {
            if (_wcsicmp(name.c_str(), part) == 0) {
                return true;
            }
        }
        return false;
    };
    return isShell(holder.image) ||
           (!holder.webViewHost.empty() && isShell(holder.webViewHost));
}

bool CanRestartShell() {
    HANDLE token = OpenCallerToken(TOKEN_QUERY);
    if (token == nullptr) {
        return false;
    }
    TOKEN_ELEVATION_TYPE type = TokenElevationTypeDefault;
    DWORD size = 0;
    const bool known = GetTokenInformation(token, TokenElevationType, &type,
                                           sizeof(type), &size);
    CloseHandle(token);
    return known && type != TokenElevationTypeFull;
}

void RestartShell(const InstallSession &session,
                  const std::vector<Holder> &holders) {
    if (!CanRestartShell()) {
        session.Log(L"left the shell alone: it would come back elevated");
        return;
    }
    FILETIME ended{};
    GetSystemTimeAsFileTime(&ended);
    bool endedExplorer = false;
    for (const Holder &holder : holders) {
        End(session, holder);
        endedExplorer = endedExplorer || IsExplorer(holder.image);
    }
    if (endedExplorer) {
        StartShellIfGone(session, ended);
    }
}

} // namespace MacishType::Windows
