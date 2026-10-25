#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "MacishType/Manifest.h"

namespace MacishType::Windows {

struct JsEngineInfo {
    // The directory name, which doubles as the engine id.
    std::string folder;
    std::filesystem::path root;
    MacishType::ManifestData manifest;
};

// The one language this host has a profile for.
inline constexpr char c_HostLanguage[] = "zh-Hant";

// What a JS engine's id puts before its folder name.
inline constexpr char c_JsEngineIdPrefix[] = "js:";

// %LOCALAPPDATA%\MacishType\engines, one engine per subfolder. Empty when
// the known folder cannot be resolved.
std::filesystem::path EnginesDirectory();

// Every engine folder with a valid name and manifest, in no set order. A
// manifest without intendedLanguage reads as zh-Hant here: jshost keys the
// per-language tables on that field, and this host serves one language.
std::vector<JsEngineInfo>
DiscoverJsEngines(const std::vector<std::string> &languages);

// The engine in the subfolder of EnginesDirectory() named `name`, matched as
// the file system matches names, when discovery would take it.
std::optional<JsEngineInfo>
DiscoverJsEngine(std::wstring_view name,
                 const std::vector<std::string> &languages);

// The engine in `folder`, whose name the caller has checked; nullopt, with
// `error` saying why, when its manifest does not parse.
std::optional<JsEngineInfo>
ReadJsEngine(const std::filesystem::path &folder,
             const std::vector<std::string> &languages,
             std::string *error = nullptr);

} // namespace MacishType::Windows
