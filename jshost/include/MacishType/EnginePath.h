#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <variant>

namespace MacishType {

// Why a path an engine gave for a file in its folder is refused, in words
// suitable for a thrown Error.
struct EnginePathError {
    std::string message;
};

// path::string(), or nothing for a name no UTF-8 text can spell: on Windows
// one can hold an unpaired surrogate, and string() throws for it.
std::optional<std::string> pathText(const std::filesystem::path &path);

// Textual normalization of "/"-separated segments; rejects escapes above
// the root. Empty result is allowed (caller decides).
std::optional<std::string> normalizeRelativePath(const std::string &path);

// `relative`, normalized, when its form alone allows it to name a file in the
// engine folder. Errors quote the path as `input`, here and below.
std::variant<std::string, EnginePathError>
checkEnginePath(const std::string &relative, const std::string &input);

// Resolves `target` on disk: a regular file whose real path is inside `root`,
// which must be canonical.
std::variant<std::filesystem::path, EnginePathError>
statEnginePath(const std::filesystem::path &root,
               const std::filesystem::path &target, const std::string &input);

} // namespace MacishType
