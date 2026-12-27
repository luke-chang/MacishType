#pragma once

#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "MacishType/Manifest.h"

#include "../../Common/HostLocale.h"
#include "EngineId.h"

namespace MacishType::Windows {

struct JsEngineInfo {
    EngineLayer layer = EngineLayer::User;
    // The directory name, which the engine id is made from.
    std::string folder;
    std::filesystem::path root;
    // The form jshost uses for its own paths; `root` when it cannot be
    // resolved.
    std::filesystem::path canonicalRoot;
    // Where the engine keeps its storage when not in its folder's _storage:
    // %LOCALAPPDATA%\MacishType\storage\<folder> for a built-in engine,
    // whose directory is read-only. The directory above is in its canonical
    // form as far as it exists, and the folder as named, as a user engine's
    // _storage is, leaving a link there for jshost to judge. Empty for the
    // user's engines, and when the known folder cannot be resolved.
    std::filesystem::path storageRoot;
    MacishType::ManifestData manifest;

    bool operator==(const JsEngineInfo &) const = default;
};

// What a subfolder of an engine directory holds when it is read.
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

inline constexpr wchar_t c_ManifestFileName[] = L"manifest.json";
// The engine's own data, in its folder.
inline constexpr wchar_t c_StorageFolderName[] = L"_storage";

std::string JsEngineId(const JsEngineInfo &info);

// What the engine is called, on one line: the manifest's name, else its
// folder's.
std::string JsEngineName(const JsEngineInfo &info);

// The engine's badge: the manifest label, else one derived from the
// manifest name, else from the folder name; "JS" when neither gives one.
std::string JsEngineLabel(const JsEngineInfo &info);

// %LOCALAPPDATA%\MacishType, where the user's engines and the host's own
// files go; empty when the known folder cannot be resolved.
std::filesystem::path LocalDataFolder();

// The engine directory of `layer`, one engine per subfolder:
// %LOCALAPPDATA%\MacishType\engines for the user's, and `engines` beside
// the executable for the built-in ones. Empty when it cannot be resolved.
std::filesystem::path EnginesDirectory(EngineLayer layer);

// The names of the subfolders of EnginesDirectory(layer) that are engine
// ids, links to folders included. A listing that fails partway ends there
// rather than throwing. `complete` says whether every folder is named:
// false when the listing failed, or an entry's status cannot be read.
std::vector<std::wstring> EngineFolderNames(EngineLayer layer, bool *complete);

// Every engine folder in either engine directory with a valid name and
// manifest, in discovery order. A manifest without intendedLanguage reads
// as zh-Hant here: jshost keys the per-language tables on that field, and
// this host serves one language.
std::vector<JsEngineInfo>
DiscoverJsEngines(const std::vector<std::string> &languages);

// Reads the subfolder of EnginesDirectory(layer) named `name`, matched as
// the file system matches names, as discovery reads each one. Logs
// nothing: what an outcome means depends on whether an engine had the
// folder.
EngineFolderContent ReadEngineFolder(EngineLayer layer, std::wstring_view name,
                                     const std::vector<std::string> &languages);

// Whether the subfolder of EnginesDirectory(layer) named `name` is there, a
// link's target included; true when that cannot be told: its status cannot
// be read, or the directory cannot be resolved.
bool EngineFolderPresent(EngineLayer layer, std::wstring_view name);

// Whether `name` has surely left EnginesDirectory(layer): the directory is
// there and lists in full, with no entry by that name in any case. A link
// whose target is gone is still an entry.
bool EngineFolderGone(EngineLayer layer, std::wstring_view name);

// The manifest of the subfolder of EnginesDirectory(layer) named `name`,
// under the folder's canonical path; empty when that cannot be resolved.
std::filesystem::path EngineManifestPath(EngineLayer layer,
                                         std::wstring_view name);

// The one of `paths` (UTF-8, as jshost spells them) that names `file`,
// matched as Windows matches file names: jshost and a reported change can
// spell one file differently.
std::optional<std::string> PathAmong(const std::filesystem::path &file,
                                     const std::set<std::string> &paths);

// Logs why folder `name` of `layer` is not taken in, as `content` read it.
void LogSkippedEngineFolder(EngineLayer layer, std::wstring_view name,
                            const EngineFolderContent &content);

} // namespace MacishType::Windows
