#pragma once

#include <filesystem>
#include <string>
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
// That profile's locale (the TIP registers 0x0404): the switcher's
// language line is its display name, since GetLocaleInfoEx names the
// bare script tag differently from the region-qualified one.
inline constexpr wchar_t c_HostProfileLocale[] = L"zh-TW";

// %LOCALAPPDATA%\MacishType\engines, one engine per subfolder. Empty when
// the known folder cannot be resolved.
std::filesystem::path EnginesDirectory();

// Every engine folder with a valid name and manifest, by folder name. A
// manifest without intendedLanguage reads as zh-Hant here: jshost keys the
// per-language tables on that field, and this host serves one language.
std::vector<JsEngineInfo>
DiscoverJsEngines(const std::vector<std::string> &languages);

} // namespace MacishType::Windows
