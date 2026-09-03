#pragma once

#include <windows.h>

#include <filesystem>
#include <string>
#include <string_view>

// Who is at the other end of a pipe. Both ends compare the peer's executable
// image against the one they expect, as NT device paths
// (\Device\HarddiskVolumeN\...) so that DOS device names, junctions, and
// case never make the same file look different.

namespace MacishType::Windows {

// NT device path of the image behind `pid`; empty when the process cannot
// be opened. PROCESS_QUERY_LIMITED_INFORMATION is enough, and unlike the
// psapi module queries this works across bitness (x86 caller, x64 target).
inline std::wstring ProcessImageNtPath(DWORD pid) {
    HANDLE process =
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return {};
    }
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD length = static_cast<DWORD>(path.size());
        if (QueryFullProcessImageNameW(process, PROCESS_NAME_NATIVE,
                                       path.data(), &length)) {
            path.resize(length);
            break;
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
            path.clear();
            break;
        }
        path.resize(path.size() * 2);
    }
    CloseHandle(process);
    return path;
}

// Normalized NT device path of an existing file; empty when it cannot be
// opened.
inline std::wstring FileNtPath(const std::filesystem::path &file) {
    HANDLE handle = CreateFileW(
        file.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return {};
    }
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        // Too small: the return value is the required size including the
        // terminator.
        DWORD length = GetFinalPathNameByHandleW(
            handle, path.data(), static_cast<DWORD>(path.size()),
            FILE_NAME_NORMALIZED | VOLUME_NAME_NT);
        if (length == 0) {
            path.clear();
            break;
        }
        if (length < path.size()) {
            path.resize(length);
            break;
        }
        path.resize(length);
    }
    CloseHandle(handle);
    return path;
}

struct PipeServerIdentity {
    DWORD pid = 0;
    std::wstring imagePath;
};

// The process serving a connected client handle. imagePath stays empty
// when the server cannot be identified; callers treat that as a stranger.
inline PipeServerIdentity PipeServerOf(HANDLE pipe) {
    PipeServerIdentity server;
    ULONG pid = 0;
    if (GetNamedPipeServerProcessId(pipe, &pid)) {
        server.pid = pid;
        server.imagePath = ProcessImageNtPath(pid);
    }
    return server;
}

// NTFS names compare case-insensitively.
inline bool SameNtPath(std::wstring_view left, std::wstring_view right) {
    return CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
                                right.data(), static_cast<int>(right.size()),
                                TRUE) == CSTR_EQUAL;
}

} // namespace MacishType::Windows
