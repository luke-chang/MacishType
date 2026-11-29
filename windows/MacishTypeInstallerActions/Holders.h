#pragma once

#include <windows.h>

#include <restartmanager.h>

#include <string>
#include <vector>

namespace MacishType::Windows {

struct Holder {
    // The identifier and the start time.
    RM_UNIQUE_PROCESS process{};
    DWORD session = 0;
    std::wstring name;
    // Both empty when the process cannot be opened.
    std::wstring image;
    std::wstring owner;
    // For a WebView2 process, the image of the application it serves, whose
    // exit ends it; empty otherwise.
    std::wstring webViewHost;
};

struct Holders {
    // False when Restart Manager failed, or reported processes it could not
    // look into: another session's or another user's.
    bool complete = false;
    std::vector<Holder> processes;
};

// What Restart Manager finds holding any of `paths`. It goes by the file,
// so an image renamed while loaded is found under its new name.
Holders HoldersOf(const std::vector<std::wstring> &paths);

// Whether the full image path `image` lies under the Windows directory.
bool InWindowsDirectory(const std::wstring &image);

// A Windows Installer process: msiexec.exe from the Windows directory.
bool IsInstaller(const Holder &holder);

// The SID, as text, of the user `process` runs as; empty when unknown.
std::wstring OwnerSid(HANDLE process);

// The token the calling thread acts with, opened for `access`: its
// impersonation token, or else its process's. Null when neither opens; the
// caller closes it.
HANDLE OpenCallerToken(DWORD access);

// The SID, as text, of the user the calling thread acts as.
std::wstring CallerSid();

// Whether the process runs as the user the calling thread acts as, in that
// token's session.
bool IsOurs(DWORD session, const std::wstring &owner);

} // namespace MacishType::Windows
