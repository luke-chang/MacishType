#include "Images.h"

#include <objbase.h>
#include <tlhelp32.h>

#include <vector>

#include "../Common/StringConvert.h"
#include "Holders.h"
#include "Shell.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_TipImage[] = L"MacishTypeTip.dll";
constexpr wchar_t c_TipX86Image[] = L"MacishTypeTip.x86.dll";
constexpr wchar_t c_HostImage[] = L"MacishTypeHost.exe";
constexpr const wchar_t *c_TextServiceImages[] = {c_TipImage, c_TipX86Image};
// The host comes first: the hosts still running are ended as soon as its
// image is the one to stay, so any host an application starts after that
// runs it. make.ps1's install and uninstall hold their own copy of the list
// and of how a copy moved aside is named and left to the next boot.
constexpr const wchar_t *c_Images[] = {
    c_HostImage,
    c_TipImage,
    c_TipX86Image,
    L"MacishTypeSettings.exe",
    L"MacishTypeLookup.exe",
};
constexpr wchar_t c_PayloadFolder[] = L"payload\\";
constexpr wchar_t c_AsideMarker[] = L".locked-";
constexpr DWORD c_HostExitWaitMs = 3000;

bool Exists(const std::wstring &path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool IsEmptyFile(const std::wstring &path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) &&
           data.nFileSizeHigh == 0 && data.nFileSizeLow == 0;
}

std::vector<char> ReadAll(const std::wstring &path) {
    std::vector<char> bytes;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return bytes;
    }
    LARGE_INTEGER size{};
    if (GetFileSizeEx(file, &size) && size.QuadPart > 0 &&
        size.QuadPart <= MAXDWORD) {
        bytes.resize(static_cast<size_t>(size.QuadPart));
        DWORD read = 0;
        if (!ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()),
                      &read, nullptr) ||
            read != bytes.size()) {
            bytes.clear();
        }
    }
    CloseHandle(file);
    return bytes;
}

// False as well when either cannot be read.
bool SameContent(const std::wstring &first, const std::wstring &second) {
    const std::vector<char> bytes = ReadAll(first);
    return !bytes.empty() && bytes == ReadAll(second);
}

std::wstring AsidePath(const std::wstring &directory, const wchar_t *image,
                       const std::wstring &token) {
    return directory + image + c_AsideMarker + token;
}

// Stands in for the copy moved aside where there was no image, so undoing
// the transaction knows to take the new one away.
bool LeaveEmptyAside(const std::wstring &path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(file);
    return true;
}

// Every copy of `image` moved aside, whichever transaction left it.
std::vector<std::wstring> AsidePaths(const std::wstring &directory,
                                     const wchar_t *image) {
    std::vector<std::wstring> paths;
    WIN32_FIND_DATAW found{};
    const std::wstring pattern = directory + image + c_AsideMarker + L"*";
    HANDLE search = FindFirstFileW(pattern.c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) {
        return paths;
    }
    do {
        paths.push_back(directory + found.cFileName);
    } while (FindNextFileW(search, &found));
    FindClose(search);
    return paths;
}

// A source in the list may carry flags ahead of its NT path, as in
// "*1\??\C:\...".
std::wstring_view WithoutFlags(std::wstring_view source) {
    if (!source.empty() && source.front() == L'*') {
        const size_t path = source.find(L'\\');
        if (path != std::wstring_view::npos) {
            return source.substr(path);
        }
    }
    return source;
}

// Whether the session manager's list of work for the next boot names `path`
// already. The list holds strings in pairs, a source as an NT path and a
// destination, empty for a deletion, so an empty string does not end it.
bool QueuedForBoot(const std::wstring &path) {
    constexpr wchar_t c_SessionManager[] =
        L"SYSTEM\\CurrentControlSet\\Control\\Session Manager";
    constexpr wchar_t c_PendingRenames[] = L"PendingFileRenameOperations";
    DWORD size = 0;
    if (RegGetValueW(HKEY_LOCAL_MACHINE, c_SessionManager, c_PendingRenames,
                     RRF_RT_REG_MULTI_SZ, nullptr, nullptr,
                     &size) != ERROR_SUCCESS) {
        return false;
    }
    std::wstring list(size / sizeof(wchar_t) + 1, L'\0');
    size = static_cast<DWORD>(list.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_LOCAL_MACHINE, c_SessionManager, c_PendingRenames,
                     RRF_RT_REG_MULTI_SZ, nullptr, list.data(),
                     &size) != ERROR_SUCCESS) {
        return false;
    }
    list.resize(size / sizeof(wchar_t));
    const std::wstring entry = L"\\??\\" + path;
    const std::wstring_view entries = list;
    for (size_t start = 0; start < entries.size();) {
        size_t end = entries.find(L'\0', start);
        if (end == std::wstring_view::npos) {
            end = entries.size();
        }
        if (SameIgnoringCase(WithoutFlags(entries.substr(start, end - start)),
                             entry)) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

void DeleteAtBoot(const InstallSession &session, const std::wstring &path) {
    if (QueuedForBoot(path)) {
        session.Log(L"already left to the next boot: " + path);
    } else if (MoveFileExW(path.c_str(), nullptr,
                           MOVEFILE_DELAY_UNTIL_REBOOT)) {
        session.Log(L"left to the next boot: " + path);
    } else {
        session.Log(L"could not leave to the next boot: " + path + L": " +
                    ErrorText(GetLastError()));
    }
}

// Deletes `path` now, or at the next boot while something holds it.
// Whether it is still there.
bool DeleteNowOrAtBoot(const InstallSession &session,
                       const std::wstring &path) {
    if (DeleteFileW(path.c_str())) {
        session.Log(L"deleted: " + path);
        return false;
    }
    DeleteAtBoot(session, path);
    return true;
}

// Takes away a live image MoveAside could not rename. One that something
// holds is renamed before it is left to the next boot: left under its own
// name, it would take a later installation's image with it. Whether a copy
// is still there.
bool RemoveLive(const InstallSession &session, const std::wstring &directory,
                const wchar_t *image) {
    const std::wstring live = directory + image;
    if (DeleteFileW(live.c_str())) {
        session.Log(L"deleted: " + live);
        return false;
    }
    const std::wstring aside = AsidePath(directory, image, NewToken());
    if (!MoveFileExW(live.c_str(), aside.c_str(), 0)) {
        session.Log(L"could not take away " + live + L": " +
                    ErrorText(GetLastError()));
        return true;
    }
    return DeleteNowOrAtBoot(session, aside);
}

// Sweep, keeping what `keptToken` moved aside.
void SweepAside(const InstallSession &session, const std::wstring &directory,
                const std::wstring &keptToken, bool removal) {
    const std::wstring kept = c_AsideMarker + keptToken;
    size_t held = 0;
    for (const wchar_t *image : c_Images) {
        for (const std::wstring &aside : AsidePaths(directory, image)) {
            if (!keptToken.empty() && aside.ends_with(kept)) {
                session.Log(L"kept: " + aside);
                continue;
            }
            held += DeleteNowOrAtBoot(session, aside);
        }
        // Windows Installer owns none of the live images: one MoveAside
        // could not rename is left for this.
        if (removal && Exists(directory + image)) {
            held += RemoveLive(session, directory, image);
        }
    }
    if (!removal && Exists(directory + c_HostImage)) {
        return;
    }
    // Windows Installer left the directory because of the copies moved
    // aside. It goes now when they are all gone, and after them otherwise;
    // anything else still in it is not for this to remove.
    std::wstring folder = directory;
    folder.pop_back();
    if (RemoveDirectoryW(folder.c_str())) {
        session.Log(L"removed: " + folder);
    } else if (held > 0) {
        DeleteAtBoot(session, folder);
    }
}

enum class DeployResult { Unchanged, Deployed, Failed };

DeployResult DeployImage(const InstallSession &session,
                         const std::wstring &directory, const wchar_t *image,
                         const std::wstring &token) {
    const std::wstring payload = directory + c_PayloadFolder + image;
    if (!Exists(payload)) {
        return DeployResult::Unchanged;
    }
    const std::wstring live = directory + image;
    const std::wstring aside = AsidePath(directory, image, token);
    if (Exists(live)) {
        // Left in place, a build installed over itself strands nothing.
        if (SameContent(live, payload)) {
            session.Log(L"unchanged: " + live);
            return DeployResult::Unchanged;
        }
        if (!MoveFileExW(live.c_str(), aside.c_str(), 0)) {
            session.Log(L"could not move aside " + live + L": " +
                        ErrorText(GetLastError()));
            return DeployResult::Failed;
        }
        session.Log(L"moved aside: " + aside);
    } else if (!LeaveEmptyAside(aside)) {
        session.Log(L"could not mark " + live + L" as new: " +
                    ErrorText(GetLastError()));
        return DeployResult::Failed;
    }
    if (!CopyFileW(payload.c_str(), live.c_str(), TRUE)) {
        session.Log(L"could not deploy " + live + L": " +
                    ErrorText(GetLastError()));
        return DeployResult::Failed;
    }
    session.Log(L"deployed: " + live);
    return DeployResult::Deployed;
}

// Whether `token` had moved the image aside.
bool RestoreImage(const InstallSession &session, const std::wstring &directory,
                  const wchar_t *image, const std::wstring &token) {
    const std::wstring aside = AsidePath(directory, image, token);
    if (!Exists(aside)) {
        return false;
    }
    const std::wstring live = directory + image;
    // An application that loaded the new image meanwhile holds it.
    if (Exists(live) && !DeleteFileW(live.c_str()) &&
        !MoveFileExW(live.c_str(),
                     AsidePath(directory, image, NewToken()).c_str(), 0)) {
        session.Log(L"could not take away " + live + L": " +
                    ErrorText(GetLastError()));
        return true;
    }
    if (IsEmptyFile(aside)) {
        DeleteFileW(aside.c_str());
        session.Log(L"taken away: " + live);
    } else if (MoveFileExW(aside.c_str(), live.c_str(), 0)) {
        session.Log(L"restored: " + live);
    } else {
        session.Log(L"could not restore " + live + L": " +
                    ErrorText(GetLastError()));
    }
    return true;
}

} // namespace

std::wstring NewToken() {
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid))) {
        return std::to_wstring(GetCurrentProcessId()) + L"-" +
               std::to_wstring(GetTickCount64());
    }
    wchar_t text[40] = L"";
    StringFromGUID2(guid, text, ARRAYSIZE(text));
    // Without the braces.
    return std::wstring(text + 1, 36);
}

void EndHosts(const InstallSession &session, const std::wstring &directory) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        session.Log(L"could not list processes: " +
                    ErrorText(GetLastError()));
        return;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more;
         more = Process32NextW(snapshot, &entry)) {
        // The name a process started under; its image may have been moved
        // aside since.
        if (!SameIgnoringCase(entry.szExeFile, c_HostImage)) {
            continue;
        }
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION |
                                         PROCESS_TERMINATE | SYNCHRONIZE,
                                     FALSE, entry.th32ProcessID);
        if (process == nullptr) {
            session.Log(L"could not open host " +
                        std::to_wstring(entry.th32ProcessID) + L": " +
                        ErrorText(GetLastError()));
            continue;
        }
        wchar_t image[MAX_PATH * 2] = L"";
        DWORD length = ARRAYSIZE(image);
        if (QueryFullProcessImageNameW(process, 0, image, &length) &&
            length >= directory.size() &&
            SameIgnoringCase(std::wstring_view(image, directory.size()),
                             directory)) {
            DWORD sessionId = 0;
            ProcessIdToSessionId(entry.th32ProcessID, &sessionId);
            const BOOL ended = TerminateProcess(process, 0);
            WaitForSingleObject(process, c_HostExitWaitMs);
            session.Log((ended ? L"ended host " : L"could not end host ") +
                        std::to_wstring(entry.th32ProcessID) +
                        L" in session " + std::to_wstring(sessionId));
        }
        CloseHandle(process);
    }
    CloseHandle(snapshot);
}

void MoveAside(const InstallSession &session, const std::wstring &directory,
               const std::wstring &token) {
    for (const wchar_t *image : c_Images) {
        const std::wstring live = directory + image;
        if (!Exists(live)) {
            continue;
        }
        const std::wstring aside = AsidePath(directory, image, token);
        if (MoveFileExW(live.c_str(), aside.c_str(), 0)) {
            session.Log(L"moved aside: " + aside);
        } else {
            session.Log(L"could not move aside " + live + L": " +
                        ErrorText(GetLastError()));
        }
        if (image == c_HostImage) {
            EndHosts(session, directory);
        }
    }
}

bool Deploy(const InstallSession &session, const std::wstring &directory,
            const std::wstring &token, bool repair) {
    bool deployed = true;
    for (const wchar_t *image : c_Images) {
        const DeployResult result =
            DeployImage(session, directory, image, token);
        deployed = deployed && result != DeployResult::Failed;
        if (image == c_HostImage &&
            (!repair || result == DeployResult::Deployed)) {
            EndHosts(session, directory);
        }
    }
    return deployed;
}

void Restore(const InstallSession &session, const std::wstring &directory,
             const std::wstring &token) {
    for (const wchar_t *image : c_Images) {
        if (RestoreImage(session, directory, image, token) &&
            image == c_HostImage) {
            EndHosts(session, directory);
        }
    }
    // A copy this could not put back is the only one of the image it holds.
    SweepAside(session, directory, token, false);
}

void Sweep(const InstallSession &session, const std::wstring &directory,
           bool removal) {
    SweepAside(session, directory, {}, removal);
}

bool TextServiceHeld(const InstallSession &session,
                     const std::wstring &directory, bool shellRestarts) {
    std::vector<std::wstring> asides;
    for (const wchar_t *image : c_TextServiceImages) {
        for (std::wstring &aside : AsidePaths(directory, image)) {
            session.Log(L"still there: " + aside);
            asides.push_back(std::move(aside));
        }
    }
    if (asides.empty()) {
        return false;
    }
    const Holders holders = HoldersOf(asides);
    bool held = !holders.complete;
    if (!holders.complete) {
        session.Log(L"Restart Manager cannot tell every holder");
    }
    for (const Holder &holder : holders.processes) {
        // A setup window, this installation's or another's, holds it while
        // the input method is the one in use, and lets go when it closes.
        const bool letsGo =
            IsInstaller(holder) ||
            (shellRestarts && RestartedWithShell(holder) &&
             IsOurs(holder.session, holder.owner));
        held = held || !letsGo;
        session.Log((letsGo ? L"held until it ends: " : L"held by ") +
                    holder.name + L" " +
                    std::to_wstring(holder.process.dwProcessId));
    }
    return held;
}

std::vector<Holder> ShellHolders(const std::wstring &directory,
                                 bool inPlace) {
    std::vector<std::wstring> paths;
    for (const wchar_t *image : c_TextServiceImages) {
        if (inPlace) {
            paths.push_back(directory + image);
        }
        for (std::wstring &aside : AsidePaths(directory, image)) {
            paths.push_back(std::move(aside));
        }
    }
    std::vector<Holder> found;
    if (paths.empty()) {
        return found;
    }
    // Another user's shell is not this user's to restart.
    Holders holders = HoldersOf(paths);
    for (Holder &holder : holders.processes) {
        if (RestartedWithShell(holder) &&
            IsOurs(holder.session, holder.owner)) {
            found.push_back(std::move(holder));
        }
    }
    return found;
}

} // namespace MacishType::Windows
