#include "EngineDiscovery.h"

#include <windows.h>

#include <shlobj.h>

#include <algorithm>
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
    std::filesystem::path directory = EnginesDirectory();
    std::error_code error;
    if (directory.empty() ||
        !std::filesystem::is_directory(directory, error)) {
        return engines;
    }
    for (const auto &entry :
         std::filesystem::directory_iterator(directory, error)) {
        if (!entry.is_directory(error)) {
            continue;
        }
        std::string folder = Narrow(entry.path().filename().wstring());
        if (!MacishType::isValidEngineId(folder)) {
            MACISHTYPE_NOTICE()
                << "skipping engine folder with invalid name (want "
                   "[A-Za-z0-9_-]): "
                << Narrow(entry.path().wstring());
            continue;
        }
        auto manifest = MacishType::parseManifest(
            entry.path() / L"manifest.json", languages);
        if (!manifest) {
            MACISHTYPE_NOTICE()
                << "skipping engine folder without a valid manifest.json: "
                << Narrow(entry.path().wstring());
            continue;
        }
        if (manifest->intendedLanguage.empty()) {
            manifest->intendedLanguage = c_HostLanguage;
            manifest->languageCode = c_DefaultLanguageCode;
        }
        JsEngineInfo info;
        info.folder = std::move(folder);
        info.root = entry.path();
        info.manifest = std::move(*manifest);
        engines.push_back(std::move(info));
    }
    std::sort(engines.begin(), engines.end(),
              [](const JsEngineInfo &left, const JsEngineInfo &right) {
                  return left.folder < right.folder;
              });
    return engines;
}

} // namespace MacishType::Windows
