#pragma once

#include <windows.h>

#include <string>

#include "StringConvert.h"

// The executable this module is loaded into, cached on first use. The TIP
// lives in whatever application has the input focus, so naming the process is
// the first thing both the pipe handshake and a log line need.

namespace MacishType::Windows {

namespace Detail {

inline std::wstring ExecutableBaseName() {
    wchar_t path[MAX_PATH] = L"";
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring full(path);
    size_t slash = full.find_last_of(L'\\');
    return slash == std::wstring::npos ? full : full.substr(slash + 1);
}

} // namespace Detail

// "msedge.exe" -- what the handshake reports to the backend.
inline const std::string &ProcessFileName() {
    static const std::string name = Narrow(Detail::ExecutableBaseName());
    return name;
}

// "msedge" -- what a log line reads best as.
inline const std::string &ProcessName() {
    static const std::string name = [] {
        std::wstring base = Detail::ExecutableBaseName();
        size_t dot = base.find_last_of(L'.');
        if (dot != std::wstring::npos) {
            base.resize(dot);
        }
        return Narrow(base);
    }();
    return name;
}

} // namespace MacishType::Windows
