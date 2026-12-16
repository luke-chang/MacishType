#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <MacishType/Manifest.h>

namespace MacishType::Fcitx5 {

// Which icon candidate a manifest icon base name resolved to. The kind is
// reported rather than re-derived from the resolved path: a plain `icon.svg`
// may itself be a symlink to some `…-symbolic.svg`, so the file name alone
// cannot say whether the engine asked for a recolorable variant.
enum class IconKind { None, SymbolicSvg, Svg, Png };

struct ResolvedIcon {
    // Absolute path inside the engine root; empty when nothing matched.
    std::string path;
    IconKind kind = IconKind::None;
};

enum class EngineType { JavaScript, Cin };

struct EngineInfo {
    // Folder name under the engines directory; [A-Za-z0-9_-] only.
    // Doubles as the stable identity: the input method unique name is
    // "macishtype-<id>" and per-engine data is keyed by it.
    std::string id;
    // Engine folder as discovered (may be a symlink; resolved lazily by the
    // JS host, which needs realpath containment anyway).
    std::filesystem::path root;
    // JavaScript when the folder has a manifest.json, else Cin.
    EngineType type = EngineType::JavaScript;
    // Parsed from manifest.json, or for a CIN engine made up from its table.
    ManifestData manifest;
    // Manifest icon resolved against the engine folder. Discovery only reads
    // from disk; installing it into the icon theme (and thus deciding what
    // panels are handed) belongs to the addon.
    ResolvedIcon icon;
    // What panels are served for this engine: an icon-theme name once the
    // addon has installed one, else `icon.path`; without an icon, the badge
    // of the engine's kind once the addon has applied the manifest.
    std::string iconName;
    // Engine-private persistence (localStorage). Empty for user-layer
    // engines: the host keeps `_storage/` inside the engine folder, so the
    // folder stays self-contained; system-layer engines live in read-only,
    // machine-shared /usr, so their storage goes to the per-user XDG state
    // directory instead.
    std::filesystem::path storageRoot;

    std::string displayName() const {
        return manifest.displayName.empty() ? id : manifest.displayName;
    }
};

// Candidate absolute paths an icon base name (empty = the default base
// "icon") may resolve to, in priority order — also the files whose changes
// should refresh the icon. Empty when the engine root cannot be resolved.
std::vector<std::string> iconCandidatePaths(const std::filesystem::path &root,
                                            const std::string &icon);

// Resolves the icon base name to the first existing candidate, reporting
// which one matched, and enforcing the same containment discipline as the
// engine:/// module loader: the file must resolve inside the engine folder.
// kind is None when nothing matches.
ResolvedIcon resolveIcon(const std::filesystem::path &root,
                         const std::string &icon);

// `relative` resolved inside the engine folder, symlinks followed; empty
// when that is no regular file inside it.
std::filesystem::path containedFile(const std::filesystem::path &root,
                                    const std::filesystem::path &relative);

// Whether `name`, a file right inside an engine folder, is a table the folder
// can be read by: a .cin file that is not hidden, which leaves out the
// AppleDouble `._` files macOS copies leave and editor locks such as `.#`.
bool isFolderTableName(const std::string &name);

// <pkgdata>/macishtype/engines in the user's own data directory: the layer
// that shadows every other.
std::filesystem::path userEnginesDirectory();

// Whether engine folder `root`, as discovery names it, lies in that layer.
bool inUserLayer(const std::filesystem::path &root);

// The engine one folder holds: the JS engine its parsable manifest.json
// describes, or without a manifest, the CIN engine of the single *.cin table
// in it. A CIN engine takes its name, language and settings from the table;
// a table that does not load leaves the engine listed, to fail when it loads.
// An engine that declares no language takes `defaultLanguage`. nullopt when
// the folder holds no engine.
std::optional<EngineInfo>
readEngineFolder(const std::string &id, const std::filesystem::path &root,
                 const std::vector<std::string> &languages,
                 const std::string &defaultLanguage);

// The engine's entry relative to its folder, read as the JS host reads it: a
// leading slash means nothing, and `..` is resolved by name.
std::filesystem::path entryPath(const EngineInfo &engine);

// Whether the engine's entry is there, and for a CIN engine loads: a folder
// still being copied, or a table that is empty or not UTF-8, reads as an
// engine before it can work as one.
bool engineIsWhole(const EngineInfo &engine);

// Scans <pkgdata>/macishtype/engines/* across XDG layers (user shadows
// system). A folder qualifies if its name is valid and it holds an engine
// (see readEngineFolder). Returns engines sorted by id for stable listing
// order. When `foldersWithoutEngine` is given, it receives every
// validly-named folder skipped for holding no engine (a new engine still
// being authored, or a broken one).
std::vector<EngineInfo>
discoverEngines(const std::vector<std::string> &languages,
                const std::string &defaultLanguage,
                std::vector<std::filesystem::path> *foldersWithoutEngine =
                    nullptr);

// Resolves one engine id to its winning XDG layer (same first-layer-wins
// order as discoverEngines) and rebuilds its EngineInfo from disk. nullopt
// when the winning directory holds no engine, or no layer has one.
std::optional<EngineInfo>
discoverEngine(const std::string &id,
               const std::vector<std::string> &languages,
               const std::string &defaultLanguage);

} // namespace MacishType::Fcitx5
