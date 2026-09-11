#pragma once

#include <filesystem>
#include <string>
#include <system_error>

#include "../Common/ModulePath.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

// Per-language data table beside the executable; empty when there is none,
// and callers degrade rather than fault.
inline std::filesystem::path DataTablePath(const std::string &fileBase,
                                           const std::string &language) {
    if (language.empty()) {
        return {};
    }
    std::filesystem::path candidate =
        ModuleDirectory() / L"tables" /
        Widen(fileBase + "." + language + ".txt");
    std::error_code ignored;
    if (!std::filesystem::is_regular_file(candidate, ignored)) {
        return {};
    }
    return candidate;
}

} // namespace MacishType::Windows
