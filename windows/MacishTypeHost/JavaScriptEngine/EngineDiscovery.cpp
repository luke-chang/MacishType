#include "EngineDiscovery.h"

#include <windows.h>

#include <shlobj.h>

#include <system_error>

#include "../../Common/Log.h"
#include "../../Common/StringConvert.h"

namespace MacishType::Windows {

namespace {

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

// The engine in `folder`, a subfolder of EnginesDirectory(), when
// discovery takes it; the notice says why not.
std::optional<JsEngineInfo>
TakeFolder(const std::filesystem::path &folder,
           const std::vector<std::string> &languages) {
    if (!MacishType::isValidEngineId(Narrow(folder.filename().wstring()))) {
        MACISHTYPE_NOTICE()
            << "skipping engine folder with invalid name (want "
               "[A-Za-z0-9_-]): "
            << Narrow(folder.wstring());
        return std::nullopt;
    }
    std::optional<JsEngineInfo> info = ReadJsEngine(folder, languages);
    if (!info) {
        MACISHTYPE_NOTICE()
            << "skipping engine folder without a valid manifest.json: "
            << Narrow(folder.wstring());
    }
    return info;
}

// The subfolders of EnginesDirectory(). A listing that fails partway ends
// there rather than throwing.
std::vector<std::filesystem::path> EngineFolders() {
    std::vector<std::filesystem::path> folders;
    std::filesystem::path directory = EnginesDirectory();
    if (directory.empty()) {
        return folders;
    }
    std::error_code error;
    std::filesystem::directory_iterator entry(directory, error);
    for (; !error && entry != std::filesystem::directory_iterator();
         entry.increment(error)) {
        std::error_code typeError;
        if (entry->is_directory(typeError)) {
            folders.push_back(entry->path());
        }
    }
    return folders;
}

} // namespace

std::filesystem::path EnginesDirectory() {
    std::filesystem::path local = KnownFolder(FOLDERID_LocalAppData);
    if (local.empty()) {
        return {};
    }
    return local / L"MacishType" / L"engines";
}

std::vector<JsEngineInfo>
DiscoverJsEngines(const std::vector<std::string> &languages) {
    std::vector<JsEngineInfo> engines;
    for (const std::filesystem::path &folder : EngineFolders()) {
        if (std::optional<JsEngineInfo> info = TakeFolder(folder, languages)) {
            engines.push_back(std::move(*info));
        }
    }
    return engines;
}

std::optional<JsEngineInfo>
DiscoverJsEngine(std::wstring_view name,
                 const std::vector<std::string> &languages) {
    for (const std::filesystem::path &folder : EngineFolders()) {
        if (SameIgnoringCase(folder.filename().wstring(), name)) {
            return TakeFolder(folder, languages);
        }
    }
    MACISHTYPE_INFO() << "no engine folder named " << Narrow(name);
    return std::nullopt;
}

std::optional<JsEngineInfo>
ReadJsEngine(const std::filesystem::path &folder,
             const std::vector<std::string> &languages, std::string *error) {
    auto manifest =
        MacishType::parseManifest(folder / L"manifest.json", languages, error);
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
    info.manifest = std::move(*manifest);
    return info;
}

} // namespace MacishType::Windows
