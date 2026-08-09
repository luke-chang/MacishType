#pragma once

// TIP-side file log: %LOCALAPPDATA%\MacishType\tip.log, one line per event
// with time, PID, and host exe (the TIP lives in many processes at once).
// Opened per write — a TIP DLL has no exit point to flush at.

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <string>

#include "../Common/DataDirectory.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

inline const std::wstring &HostExeName() {
    static const std::wstring name = [] {
        wchar_t path[MAX_PATH] = L"";
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        std::wstring full(path);
        size_t slash = full.find_last_of(L'\\');
        return slash == std::wstring::npos ? full : full.substr(slash + 1);
    }();
    return name;
}

inline void Trace(const wchar_t *format, ...) {
    static const std::wstring file = [] {
        const std::filesystem::path &directory = DataDirectory();
        return directory.empty() ? std::wstring()
                                 : (directory / L"tip.log").wstring();
    }();
    if (file.empty()) {
        return;
    }

    wchar_t message[1024];
    va_list args;
    va_start(args, format);
    _vsnwprintf_s(message, _TRUNCATE, format, args);
    va_end(args);

    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t line[1200];
    _snwprintf_s(line, _TRUNCATE, L"%02u:%02u:%02u.%03u %5lu [%s] %s\r\n",
                 now.wHour, now.wMinute, now.wSecond, now.wMilliseconds,
                 GetCurrentProcessId(), HostExeName().c_str(), message);

    HANDLE handle =
        CreateFileW(file.c_str(), FILE_APPEND_DATA,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return;
    }
    std::string utf8 = Narrow(line);
    if (!utf8.empty()) {
        DWORD written = 0;
        WriteFile(handle, utf8.data(), static_cast<DWORD>(utf8.size()),
                  &written, nullptr);
    }
    CloseHandle(handle);
}

} // namespace MacishType::Windows
