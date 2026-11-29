#pragma once

#include <MacishType/Log.h>
#include <windows.h>

#include <cstdio>
#include <string>

// The log facade plus what a Win32 log line needs on top of it.

namespace MacishType::Windows {

// Returns a string rather than leaving std::hex sticky on the stream for
// whatever the line appends after it.
inline std::string LogHex(unsigned long value) {
    char text[11];
    std::snprintf(text, sizeof(text), "0x%08lx", value);
    return text;
}

// HRESULT is long where DWORD is unsigned long; both reach the same output.
inline std::string LogHex(long value) {
    return LogHex(static_cast<unsigned long>(value));
}

inline std::string LogRect(const RECT &rect) {
    char text[64];
    std::snprintf(text, sizeof(text), "%ld,%ld,%ld,%ld", rect.left, rect.top,
                  rect.right, rect.bottom);
    return text;
}

} // namespace MacishType::Windows
