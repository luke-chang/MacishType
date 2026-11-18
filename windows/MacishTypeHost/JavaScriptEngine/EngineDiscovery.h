#pragma once

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "MacishType/Manifest.h"

#include "../../Common/HostLocale.h"

namespace MacishType::Windows {

struct JsEngineInfo {
    // The directory name, which the engine id is made from.
    std::string folder;
    std::filesystem::path root;
    // The form jshost uses for its own paths; `root` when it cannot be
    // resolved.
    std::filesystem::path canonicalRoot;
    MacishType::ManifestData manifest;
};

// What a subfolder of EnginesDirectory() holds when it is read.
struct EngineFolderContent {
    enum class Kind {
        // No such folder, or a link whose target is gone.
        Missing,
        // There, but its status cannot be read (denied to the host).
        Unreadable,
        // Its name is not an engine id.
        BadName,
        // Its manifest does not parse.
        BadManifest,
        // Its engine targets a language this host has no profile for.
        OtherLanguage,
        Found,
    };
    Kind kind = Kind::Missing;
    // Why, for Unreadable and BadManifest.
    std::string error;
    // Set for Found and OtherLanguage.
    std::optional<JsEngineInfo> info;
};

// What a JS engine's id puts before its folder name.
inline constexpr char c_JsEngineIdPrefix[] = "js:";

inline constexpr wchar_t c_ManifestFileName[] = L"manifest.json";
// The engine's own data, in its folder.
inline constexpr wchar_t c_StorageFolderName[] = L"_storage";

// Whether `name` can be an engine folder's: a file name that is not a
// hidden folder's, holds nothing Win32 paths drop or read as separators or
// wildcards, survives the trip to UTF-8 the id takes, and is short enough
// for the id to name the engine's settings key.
bool IsEngineFolderName(std::wstring_view name);

// The folder name JS engine id `id` names; nullopt for any other id.
std::optional<std::wstring_view> JsEngineFolderName(std::wstring_view id);

std::string JsEngineId(const JsEngineInfo &info);

// What the engine is called: the manifest's name, else its folder's.
std::string JsEngineName(const JsEngineInfo &info);

// The engine's badge: the manifest label, else one derived from the
// manifest name, else from the folder name; "JS" when neither gives one.
std::string JsEngineLabel(const JsEngineInfo &info);

// %LOCALAPPDATA%\MacishType\engines, one engine per subfolder. Empty when
// the known folder cannot be resolved.
std::filesystem::path EnginesDirectory();

// The names of the subfolders of EnginesDirectory() that are engine ids,
// links to folders included. A listing that fails partway ends there
// rather than throwing. `complete` says whether every folder is named:
// false when the listing failed, or an entry's status cannot be read.
std::vector<std::wstring> EngineFolderNames(bool *complete);

// The order discovery lists JS engines in, after the native engine and
// before engineOrder rearranges them: by folder name, bytewise, and so by
// id.
inline bool DiscoveredBefore(std::string_view leftFolder,
                             std::string_view rightFolder) {
    return leftFolder < rightFolder;
}

// Every engine folder with a valid name and manifest, in discovery order. A
// manifest without intendedLanguage reads as zh-Hant here: jshost keys the
// per-language tables on that field, and this host serves one language.
std::vector<JsEngineInfo>
DiscoverJsEngines(const std::vector<std::string> &languages);

// Reads the subfolder of EnginesDirectory() named `name`, matched as the
// file system matches names, as discovery reads each one. Logs nothing:
// what an outcome means depends on whether an engine had the folder.
EngineFolderContent ReadEngineFolder(std::wstring_view name,
                                     const std::vector<std::string> &languages);

// Whether the subfolder of EnginesDirectory() named `name` is there, a
// link's target included; true when that cannot be told: its status cannot
// be read, or EnginesDirectory() cannot be resolved.
bool EngineFolderPresent(std::wstring_view name);

// Whether `name` has surely left EnginesDirectory(): the folder is there
// and lists in full, with no entry by that name in any case. A link whose
// target is gone is still an entry.
bool EngineFolderGone(std::wstring_view name);

// The manifest of the subfolder of EnginesDirectory() named `name`, under
// the folder's canonical path; empty when that cannot be resolved.
std::filesystem::path EngineManifestPath(std::wstring_view name);

// The one of `paths` (UTF-8, as jshost spells them) that names `file`,
// matched as Windows matches file names: jshost and a reported change can
// spell one file differently.
std::optional<std::string> PathAmong(const std::filesystem::path &file,
                                     const std::set<std::string> &paths);

// Logs why folder `name` is not taken in, as `content` read it.
void LogSkippedEngineFolder(std::wstring_view name,
                            const EngineFolderContent &content);

} // namespace MacishType::Windows
