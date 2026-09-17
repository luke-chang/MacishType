#pragma once

#include <windows.h>

#include <algorithm>
#include <string>

namespace MacishType::Windows {

// Reads the string tables compiled into the host. Each carries one LANGUAGE
// block per shipped language; LoadStringW negotiates against the user's
// preferred-language fallback chain.
inline std::wstring LoadHostString(unsigned int id) {
    wchar_t buffer[128] = L"";
    int length = LoadStringW(GetModuleHandleW(nullptr), id, buffer, 128);
    return std::wstring(buffer, static_cast<size_t>(std::max(length, 0)));
}

} // namespace MacishType::Windows
