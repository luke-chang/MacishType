#pragma once

#include <string>

#include "ModulePath.h"
#include "StringConvert.h"

// The executable this module is loaded into, cached on first use. The TIP
// lives in whatever application has the input focus, so naming the process is
// the first thing both the pipe handshake and a log line need.

namespace MacishType::Windows {

// "msedge.exe" -- what the handshake reports to the backend.
inline const std::string &ProcessFileName() {
    static const std::string name = Narrow(ModulePath().filename().wstring());
    return name;
}

// "msedge" -- what a log line reads best as.
inline const std::wstring &ProcessName() {
    static const std::wstring name = ModulePath().stem().wstring();
    return name;
}

} // namespace MacishType::Windows
