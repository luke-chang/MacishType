#pragma once

#include <cstdlib>
#include <filesystem>

namespace MacishType::Windows {

// The per-user data directory (%LOCALAPPDATA%\MacishType): logs and the
// service dir. Empty when LOCALAPPDATA cannot be resolved.
inline const std::filesystem::path &DataDirectory() {
    static const std::filesystem::path directory = [] {
        wchar_t *value = nullptr;
        size_t length = 0;
        if (_wdupenv_s(&value, &length, L"LOCALAPPDATA") != 0 ||
            value == nullptr) {
            return std::filesystem::path();
        }
        std::filesystem::path result =
            std::filesystem::path(value) / "MacishType";
        free(value);
        return result;
    }();
    return directory;
}

} // namespace MacishType::Windows
