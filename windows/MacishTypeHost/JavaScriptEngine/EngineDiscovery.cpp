#include "EngineDiscovery.h"

#include <windows.h>

#include <shlobj.h>

#include <system_error>

#include "../../Common/Log.h"
#include "../../Common/StringConvert.h"

namespace MacishType::Windows {

namespace {

// The one language this host has a profile for.
constexpr char c_HostLanguage[] = "zh-Hant";
constexpr char c_DefaultLanguageCode[] = "zh_TW";

std::filesystem::path KnownFolder(const KNOWNFOLDERID &id) {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &path))) {
        return {};
    }
    std::filesystem::path result(path);
    CoTaskMemFree(path);
    return result;
}

// Everything in EnginesDirectory(). A listing that fails partway ends there
// rather than throwing; `complete` says whether it ran in full.
std::vector<std::filesystem::path> EngineEntries(bool *complete = nullptr) {
    std::vector<std::filesystem::path> entries;
    std::filesystem::path directory = EnginesDirectory();
    if (directory.empty()) {
        if (complete != nullptr) {
            *complete = false;
        }
        return entries;
    }
    std::error_code error;
    std::filesystem::directory_iterator entry(directory, error);
    for (; !error && entry != std::filesystem::directory_iterator();
         entry.increment(error)) {
        entries.push_back(entry->path());
    }
    if (complete != nullptr) {
        // A directory that is not there lists nothing, in full.
        std::error_code statusError;
        *complete =
            !error || std::filesystem::status(directory, statusError).type() ==
                          std::filesystem::file_type::not_found;
    }
    return entries;
}

// The engine in `folder`; nullopt, with `error` saying why, when its
// manifest does not parse.
std::optional<JsEngineInfo>
ReadJsEngine(const std::filesystem::path &folder,
             const std::vector<std::string> &languages, std::string *error) {
    auto manifest = MacishType::parseManifest(folder / c_ManifestFileName,
                                              languages, error);
    if (!manifest) {
        return std::nullopt;
    }
    if (manifest->intendedLanguage.empty()) {
        manifest->intendedLanguage = c_HostLanguage;
        manifest->languageCode = c_DefaultLanguageCode;
    }
    JsEngineInfo info;
    info.folder = Narrow(folder.filename().wstring());
    info.root = folder;
    std::error_code canonicalError;
    info.canonicalRoot = std::filesystem::canonical(folder, canonicalError);
    if (canonicalError) {
        info.canonicalRoot = folder;
    }
    info.manifest = std::move(*manifest);
    return info;
}

// Whether `folder` is a folder to read, a link's target included; when it
// is not, `content` says why: Missing, or Unreadable with the error.
bool FolderThere(const std::filesystem::path &folder,
                 EngineFolderContent &content) {
    std::error_code statusError;
    std::filesystem::file_status status =
        std::filesystem::status(folder, statusError);
    if (statusError) {
        if (status.type() != std::filesystem::file_type::not_found) {
            content.kind = EngineFolderContent::Kind::Unreadable;
            content.error = "Cannot read the engine folder, error " +
                            std::to_string(statusError.value());
        }
        return false;
    }
    return std::filesystem::is_directory(status);
}

EngineFolderContent ReadFolder(const std::filesystem::path &folder,
                               const std::vector<std::string> &languages) {
    using Kind = EngineFolderContent::Kind;
    EngineFolderContent content;
    if (!FolderThere(folder, content)) {
        return content;
    }
    if (!IsEngineFolderName(folder.filename().wstring())) {
        content.kind = Kind::BadName;
        return content;
    }
    content.info = ReadJsEngine(folder, languages, &content.error);
    if (!content.info) {
        content.kind = Kind::BadManifest;
    } else if (content.info->manifest.intendedLanguage != c_HostLanguage) {
        content.kind = Kind::OtherLanguage;
    } else {
        content.kind = Kind::Found;
    }
    return content;
}

} // namespace

bool IsEngineFolderName(std::wstring_view name) {
    return MacishType::isValidEngineId(Narrow(name));
}

std::optional<std::wstring_view> JsEngineFolderName(std::wstring_view id) {
    const std::wstring prefix = Widen(c_JsEngineIdPrefix);
    if (id.size() <= prefix.size() ||
        !SameIgnoringCase(id.substr(0, prefix.size()), prefix)) {
        return std::nullopt;
    }
    return id.substr(prefix.size());
}

std::filesystem::path EnginesDirectory() {
    std::filesystem::path local = KnownFolder(FOLDERID_LocalAppData);
    if (local.empty()) {
        return {};
    }
    return local / L"MacishType" / L"engines";
}

std::vector<std::wstring> EngineFolderNames(bool *complete) {
    std::vector<std::wstring> names;
    for (const std::filesystem::path &entry : EngineEntries(complete)) {
        std::wstring name = entry.filename().wstring();
        if (!IsEngineFolderName(name)) {
            continue;
        }
        EngineFolderContent content;
        if (FolderThere(entry, content)) {
            names.push_back(std::move(name));
        } else if (content.kind == EngineFolderContent::Kind::Unreadable) {
            *complete = false;
        }
    }
    return names;
}

std::vector<JsEngineInfo>
DiscoverJsEngines(const std::vector<std::string> &languages) {
    using Kind = EngineFolderContent::Kind;
    std::vector<JsEngineInfo> engines;
    for (const std::filesystem::path &entry : EngineEntries()) {
        EngineFolderContent content = ReadFolder(entry, languages);
        if (content.kind == Kind::Found) {
            engines.push_back(std::move(*content.info));
        } else if (content.kind != Kind::Missing) {
            LogSkippedEngineFolder(entry.filename().wstring(), content);
        }
    }
    return engines;
}

EngineFolderContent ReadEngineFolder(std::wstring_view name,
                                     const std::vector<std::string> &languages) {
    using Kind = EngineFolderContent::Kind;
    EngineFolderContent content;
    std::filesystem::path directory = EnginesDirectory();
    if (directory.empty()) {
        content.kind = Kind::Unreadable;
        content.error = "Cannot resolve the engines folder";
        return content;
    }
    // No other name is a folder discovery takes, and some would be
    // patterns to the search below.
    if (!IsEngineFolderName(name)) {
        return content;
    }
    // The folder's own spelling, without listing the others.
    WIN32_FIND_DATAW data;
    HANDLE search =
        FindFirstFileExW((directory / std::wstring(name)).c_str(),
                         FindExInfoBasic, &data, FindExSearchNameMatch,
                         nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            content.kind = Kind::Unreadable;
            content.error =
                "Cannot read the engine folder, error " + std::to_string(error);
        }
        return content;
    }
    FindClose(search);
    return ReadFolder(directory / data.cFileName, languages);
}

bool EngineFolderPresent(std::wstring_view name) {
    std::filesystem::path directory = EnginesDirectory();
    EngineFolderContent content;
    return directory.empty() ||
           FolderThere(directory / std::wstring(name), content) ||
           content.kind != EngineFolderContent::Kind::Missing;
}

std::filesystem::path EngineManifestPath(std::wstring_view name) {
    std::error_code error;
    std::filesystem::path folder = std::filesystem::canonical(
        EnginesDirectory() / std::wstring(name), error);
    return error ? std::filesystem::path() : folder / c_ManifestFileName;
}

std::optional<std::string> PathAmong(const std::filesystem::path &file,
                                     const std::set<std::string> &paths) {
    if (file.empty()) {
        return std::nullopt;
    }
    const std::wstring wanted = file.wstring();
    for (const std::string &path : paths) {
        if (SameIgnoringCase(Widen(path), wanted)) {
            return path;
        }
    }
    return std::nullopt;
}

void LogSkippedEngineFolder(std::wstring_view name,
                            const EngineFolderContent &content) {
    using Kind = EngineFolderContent::Kind;
    switch (content.kind) {
    case Kind::Missing:
        MACISHTYPE_INFO() << "no engine folder named " << Narrow(name);
        break;
    case Kind::Unreadable:
        MACISHTYPE_NOTICE() << "skipping engine folder " << Narrow(name)
                            << ": " << content.error;
        break;
    case Kind::BadName:
        MACISHTYPE_NOTICE() << "skipping engine folder with invalid name "
                               "(want [A-Za-z0-9_-]): "
                            << Narrow(name);
        break;
    case Kind::BadManifest:
        MACISHTYPE_NOTICE()
            << "skipping engine folder without a valid manifest.json: "
            << Narrow(name);
        break;
    case Kind::OtherLanguage:
        MACISHTYPE_INFO() << "engine " << content.info->folder << " targets "
                          << content.info->manifest.intendedLanguage
                          << ", no profile for it";
        break;
    case Kind::Found:
        break;
    }
}

} // namespace MacishType::Windows
