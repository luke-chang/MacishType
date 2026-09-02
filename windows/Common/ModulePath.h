#pragma once

#include <windows.h>

#include <filesystem>
#include <string>

// The filesystem path of a loaded module, with the buffer grown to fit:
// a fixed MAX_PATH buffer silently truncates once long paths are opted
// into.

namespace MacishType::Windows {

// nullptr names the process executable. Empty on failure.
inline std::filesystem::path ModulePath(HMODULE module = nullptr) {
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        DWORD length = GetModuleFileNameW(module, buffer.data(),
                                          static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size()) {
            buffer.resize(length);
            return std::filesystem::path(std::move(buffer));
        }
        buffer.resize(buffer.size() * 2);
    }
}

inline std::filesystem::path ModuleDirectory(HMODULE module = nullptr) {
    return ModulePath(module).parent_path();
}

} // namespace MacishType::Windows
