#include "EngineDiscovery.h"

#include <windows.h>

#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <system_error>

#include "../../Common/Log.h"
#include "../../Common/RegistryKey.h"
#include "../../Common/StringConvert.h"

namespace MacishType::Windows {

namespace {

constexpr char c_DefaultLanguageCode[] = "zh_TW";
// A longer name makes an id too long to name the engine's settings key.
constexpr size_t c_MaxFolderNameLength =
    RegistryKey::c_MaxKeyNameLength - (std::size(c_JsEngineIdPrefix) - 1);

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

// The badge vocabulary from a display name: the first CJK glyph, or the
// first two Latin letters (one when a CJK glyph follows).
std::string DeriveLabel(const std::string &name) {
    std::string label;
    for (size_t i = 0; i < name.size();) {
        unsigned char lead = static_cast<unsigned char>(name[i]);
        size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        if (i + length > name.size()) {
            break;
        }
        std::string glyph = name.substr(i, length);
        i += length;
        bool latin = length == 1 && std::isalpha(lead) != 0;
        if (!latin && length == 1) {
            continue;
        }
        if (label.empty()) {
            label = glyph;
            if (!latin) {
                return label;
            }
            continue;
        }
        if (latin) {
            label += glyph;
        }
        return label;
    }
    return label;
}

} // namespace

bool IsEngineFolderName(std::wstring_view name) {
    // A dot first is a hidden folder's (and "." and ".."); a dot or space
    // last is dropped from Win32 paths, which then name another folder.
    if (name.empty() || name.size() > c_MaxFolderNameLength ||
        name.front() == L'.' || name.back() == L'.' || name.back() == L' ') {
        return false;
    }
    // Ids also come from the registry: separators would leave the engines
    // folder, wildcards would match others.
    constexpr std::wstring_view c_Reserved = L"<>:\"/\\|?*";
    if (std::ranges::any_of(name, [&](wchar_t ch) {
            return ch < L' ' || c_Reserved.find(ch) != std::wstring_view::npos;
        })) {
        return false;
    }
    // The id is the name in UTF-8, which an unpaired surrogate does not
    // survive.
    return Widen(Narrow(name)) == name;
}

std::optional<std::wstring_view> JsEngineFolderName(std::wstring_view id) {
    const std::wstring prefix = Widen(c_JsEngineIdPrefix);
    if (id.size() <= prefix.size() ||
        !SameIgnoringCase(id.substr(0, prefix.size()), prefix) ||
        !IsEngineFolderName(id.substr(prefix.size()))) {
        return std::nullopt;
    }
    return id.substr(prefix.size());
}

std::string JsEngineId(const JsEngineInfo &info) {
    return c_JsEngineIdPrefix + info.folder;
}

std::string JsEngineName(const JsEngineInfo &info) {
    return !info.manifest.displayName.empty() ? info.manifest.displayName
                                              : info.folder;
}

std::string JsEngineLabel(const JsEngineInfo &info) {
    if (!info.manifest.label.empty()) {
        return info.manifest.label;
    }
    std::string label = DeriveLabel(info.manifest.displayName);
    if (label.empty()) {
        label = DeriveLabel(info.folder);
    }
    return label.empty() ? std::string("JS") : label;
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
    std::sort(engines.begin(), engines.end(),
              [](const JsEngineInfo &left, const JsEngineInfo &right) {
                  return DiscoveredBefore(left.folder, right.folder);
              });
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

bool EngineFolderGone(std::wstring_view name) {
    std::filesystem::path directory = EnginesDirectory();
    if (directory.empty()) {
        return false;
    }
    // Unlike EngineEntries, a directory that is not there proves nothing.
    std::error_code error;
    std::filesystem::directory_iterator entry(directory, error);
    for (; !error && entry != std::filesystem::directory_iterator();
         entry.increment(error)) {
        if (SameIgnoringCase(entry->path().filename().wstring(), name)) {
            return false;
        }
    }
    return !error;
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
                               "(want no dot first, no dot or space last, "
                               "valid Unicode, at most "
                            << c_MaxFolderNameLength
                            << " characters): " << Narrow(name);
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
