#include "MacishType/EnginePath.h"

#include <algorithm>
#include <sstream>
#include <system_error>
#include <vector>

namespace MacishType {

namespace {

// Component-wise containment (path separators differ across platforms): the
// root must be a proper prefix of the path.
bool isInsideRoot(const std::filesystem::path &root,
                  const std::filesystem::path &path) {
    auto [rootMismatch, pathMismatch] =
        std::mismatch(root.begin(), root.end(), path.begin(), path.end());
    return rootMismatch == root.end() && pathMismatch != path.end();
}

} // namespace

std::optional<std::string> pathText(const std::filesystem::path &path) {
    try {
        return path.string();
    } catch (const std::system_error &) {
        return std::nullopt;
    }
}

std::optional<std::string> normalizeRelativePath(const std::string &path) {
    std::vector<std::string> segments;
    std::stringstream stream(path);
    std::string segment;
    while (std::getline(stream, segment, '/')) {
        if (segment.empty() || segment == ".") {
            continue;
        }
        if (segment == "..") {
            if (segments.empty()) {
                return std::nullopt;
            }
            segments.pop_back();
            continue;
        }
        segments.push_back(segment);
    }
    std::string result;
    for (const auto &part : segments) {
        if (!result.empty()) {
            result += "/";
        }
        result += part;
    }
    return result;
}

std::variant<std::string, EnginePathError>
checkEnginePath(const std::string &relative, const std::string &input) {
    if (relative.find_first_of("?#") != std::string::npos) {
        return EnginePathError{
            "query strings and fragments are not allowed: " + input};
    }
    // On Windows either can take a path to another drive or a network host,
    // which statEnginePath would reach before it could tell the target is
    // outside; refused everywhere, so a path means the same on every host.
    if (relative.find_first_of("\\:") != std::string::npos) {
        return EnginePathError{"backslashes and colons are not allowed: " +
                               input};
    }
    auto normalized = normalizeRelativePath(relative);
    if (!normalized || normalized->empty()) {
        return EnginePathError{"path escapes the engine folder: " + input};
    }
    return *std::move(normalized);
}

std::variant<std::filesystem::path, EnginePathError>
statEnginePath(const std::filesystem::path &root,
               const std::filesystem::path &target, const std::string &input) {
    std::error_code errorCode;
    auto fullPath = std::filesystem::canonical(target, errorCode);
    if (errorCode) {
        bool missing = errorCode == std::errc::no_such_file_or_directory ||
                       errorCode == std::errc::not_a_directory;
        return EnginePathError{missing ? "file not found: " + input
                                       : input + ": " + errorCode.message()};
    }
    if (!isInsideRoot(root, fullPath)) {
        return EnginePathError{"path escapes the engine folder: " + input};
    }
    if (!std::filesystem::is_regular_file(fullPath, errorCode)) {
        return EnginePathError{"not a regular file: " + input};
    }
    // A link or a short name can lead to a name with no UTF-8 form, and the
    // callers take the path as text.
    if (!pathText(fullPath)) {
        return EnginePathError{"the file's name is not valid Unicode: " +
                               input};
    }
    return fullPath;
}

} // namespace MacishType
