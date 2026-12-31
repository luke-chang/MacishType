#include "EngineDiscovery.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <system_error>

#include <fcitx-utils/standardpaths.h>

#include <MacishType/CinTable.h>
#include <MacishType/JsonUtil.h>
#include <MacishType/LanguageTag.h>
#include <MacishType/Utf8.h>

#include "CinEngine.h"
#include "Log.h"

namespace MacishType::Fcitx5 {

namespace {

constexpr char kEnginesSubdir[] = "macishtype/engines";

std::filesystem::path xdgStateHome() {
    if (const char *stateHome = std::getenv("XDG_STATE_HOME");
        stateHome != nullptr && stateHome[0] != '\0') {
        return stateHome;
    }
    const char *home = std::getenv("HOME");
    return std::filesystem::path(home != nullptr ? home : "") /
           ".local/state";
}

// The manifest declares an extensionless base name; each host appends its
// platform's suffixes. First match wins, so a recolorable symbolic variant
// beats plain ones when an engine ships several. Kind travels with the suffix
// so the two can never drift apart.
struct IconSuffix {
    const char *suffix;
    IconKind kind;
};
constexpr IconSuffix kIconSuffixes[] = {
    {"-symbolic.svg", IconKind::SymbolicSvg},
    {".svg", IconKind::Svg},
    {".png", IconKind::Png},
};

} // namespace

std::vector<std::string>
iconCandidatePaths(const std::filesystem::path &root,
                   const std::string &icon) {
    std::error_code errorCode;
    auto canonicalRoot = std::filesystem::canonical(root, errorCode);
    if (errorCode) {
        return {};
    }
    const std::string base = icon.empty() ? "icon" : icon;
    std::vector<std::string> candidates;
    for (const auto &candidate : kIconSuffixes) {
        candidates.push_back(
            (canonicalRoot / (base + candidate.suffix)).string());
    }
    return candidates;
}

ResolvedIcon resolveIcon(const std::filesystem::path &root,
                         const std::string &icon) {
    // On Windows these are a separator and a drive or stream; the contract
    // refuses them on every platform.
    if (icon.find_first_of("\\:") != std::string::npos) {
        MACISHTYPE_NOTICE()
            << "Manifest icon may not hold a backslash or a colon: "
            << loggableValue(icon);
        return {};
    }
    std::error_code errorCode;
    auto canonicalRoot = std::filesystem::canonical(root, errorCode);
    if (errorCode) {
        return {};
    }
    auto rootPrefix = canonicalRoot.string() + "/";
    const std::string base = icon.empty() ? "icon" : icon;
    for (const auto &candidate : kIconSuffixes) {
        auto path = std::filesystem::canonical(
            canonicalRoot / (base + candidate.suffix), errorCode);
        if (errorCode || !std::filesystem::is_regular_file(path, errorCode)) {
            continue;
        }
        // Candidates sit inside the root by construction, but a symlinked
        // file may still point elsewhere.
        if (path.string().rfind(rootPrefix, 0) != 0) {
            MACISHTYPE_NOTICE() << "Manifest icon escapes the engine folder: "
                                << path;
            continue;
        }
        return {path.string(), candidate.kind};
    }
    // Silence is correct for the probe of the implicit default; only a
    // base the manifest asked for deserves a warning.
    if (!icon.empty()) {
        MACISHTYPE_NOTICE() << "Manifest icon matches no file: " << root / icon
                            << "{-symbolic.svg,.svg,.png}";
    }
    return {};
}

bool isFolderTableName(const std::string &name) {
    return !name.starts_with('.') && asciiLowered(name).ends_with(".cin");
}

std::filesystem::path containedFile(const std::filesystem::path &root,
                                    const std::filesystem::path &relative) {
    std::error_code errorCode;
    auto canonicalRoot = std::filesystem::canonical(root, errorCode);
    if (errorCode) {
        return {};
    }
    auto path = std::filesystem::canonical(canonicalRoot / relative, errorCode);
    if (errorCode || !std::filesystem::is_regular_file(path, errorCode) ||
        path.string().rfind(canonicalRoot.string() + "/", 0) != 0) {
        return {};
    }
    return path;
}

namespace {

// What discovery takes from a table, kept per file so that rescans, and the
// re-read before every load, parse only a table that changed. One that did
// not load is read again each time: a chmod can make it load and leaves its
// time and size alone.
struct TableSummary {
    std::filesystem::file_time_type modified;
    std::uintmax_t size = 0;
    bool loads = false;
    std::string name;
    std::string intendedLanguage;
    bool previewable = false;
};

const TableSummary &summarizeTable(const std::filesystem::path &path) {
    static std::map<std::filesystem::path, TableSummary> summaries;
    std::error_code errorCode;
    TableSummary summary;
    summary.modified = std::filesystem::last_write_time(path, errorCode);
    summary.size = std::filesystem::file_size(path, errorCode);
    if (auto found = summaries.find(path);
        !errorCode && found != summaries.end() && found->second.loads &&
        found->second.modified == summary.modified &&
        found->second.size == summary.size) {
        return found->second;
    }
    std::string error;
    if (auto table = CinTable::load(path, &error)) {
        summary.loads = true;
        summary.name = table->cname().empty() ? table->ename() : table->cname();
        summary.intendedLanguage = table->intendedLanguage();
        summary.previewable = table->isPreviewable();
        if (!summary.intendedLanguage.empty() &&
            !isLanguageWithOptionalScript(summary.intendedLanguage)) {
            MACISHTYPE_NOTICE()
                << "%intended_language \""
                << loggableValue(summary.intendedLanguage)
                << "\" is not in the language or language-script form (such "
                   "as zh-Hant) that hosts match exactly: "
                << path;
        }
    } else {
        MACISHTYPE_NOTICE() << "CIN table does not load, so the engine fails "
                               "when it loads: "
                            << path << ": " << error;
    }
    return summaries.insert_or_assign(path, std::move(summary)).first->second;
}

// The manifest of a folder without manifest.json, made up from its one *.cin
// table; nullopt, with a notice, when the folder has no table or several.
std::optional<ManifestData>
tableFolderManifest(const std::filesystem::path &root) {
    std::vector<std::pair<std::string, std::filesystem::path>> tables;
    std::error_code errorCode;
    std::filesystem::directory_iterator entry(root, errorCode);
    for (; !errorCode && entry != std::filesystem::directory_iterator();
         entry.increment(errorCode)) {
        std::string name = entry->path().filename().string();
        if (!isFolderTableName(name)) {
            continue;
        }
        if (auto path = containedFile(root, name); !path.empty()) {
            tables.emplace_back(std::move(name), std::move(path));
        }
    }
    // A listing cut short could hide a second table.
    if (errorCode) {
        MACISHTYPE_NOTICE() << "Skipping engine folder that could not be "
                               "listed: "
                            << root << ": " << errorCode.message();
        return std::nullopt;
    }
    if (tables.size() != 1) {
        MACISHTYPE_NOTICE()
            << (tables.empty() ? "Skipping engine folder with neither a "
                                 "manifest.json nor a .cin table: "
                               : "Skipping engine folder with several .cin "
                                 "tables: ")
            << root;
        return std::nullopt;
    }
    auto &[name, path] = tables.front();
    const TableSummary &table = summarizeTable(path);
    ManifestData manifest;
    manifest.entry = std::move(name);
    manifest.displayName = table.name;
    manifest.intendedLanguage = table.intendedLanguage;
    manifest.fullwidthInput = true;
    manifest.reverseLookup = true;
    manifest.settingsSections = cinSettingsSections(table.previewable);
    return manifest;
}

} // namespace

std::filesystem::path userEnginesDirectory() {
    return fcitx::StandardPaths::global().userDirectory(
               fcitx::StandardPathsType::PkgData) /
           kEnginesSubdir;
}

bool inUserLayer(const std::filesystem::path &root) {
    return root.string().rfind(userEnginesDirectory().string() + "/", 0) == 0;
}

std::optional<EngineInfo>
readEngineFolder(const std::string &id, const std::filesystem::path &root,
                 const std::vector<std::string> &languages,
                 const std::string &defaultLanguage) {
    const auto manifestPath = root / "manifest.json";
    // Any manifest.json makes the folder a JS engine's, as on every host:
    // one that is a dangling link or cannot be read too, to be skipped.
    std::error_code errorCode;
    const bool hasManifest =
        std::filesystem::symlink_status(manifestPath, errorCode).type() !=
        std::filesystem::file_type::not_found;
    auto manifest = hasManifest ? parseManifest(manifestPath, languages)
                                : tableFolderManifest(root);
    if (!manifest) {
        if (hasManifest) {
            MACISHTYPE_NOTICE() << "Skipping engine folder without a valid "
                                   "manifest.json: "
                                << root;
        }
        return std::nullopt;
    }
    if (manifest->intendedLanguage.empty()) {
        manifest->intendedLanguage = defaultLanguage;
    }
    manifest->languageCode = fcitxLanguageCode(manifest->intendedLanguage);
    // Assigned field by field: positional aggregate init would silently
    // misalign the moment EngineInfo gains or reorders a member.
    EngineInfo engine;
    engine.id = id;
    engine.root = root;
    engine.type = hasManifest ? EngineType::JavaScript : EngineType::Cin;
    engine.manifest = std::move(*manifest);
    engine.icon = resolveIcon(engine.root, engine.manifest.icon);
    // Discovery serves the resolved path; the addon overwrites this with an
    // icon-theme name once it has installed one.
    engine.iconName = engine.icon.path;
    engine.storageRoot = inUserLayer(root)
                             ? std::filesystem::path()
                             : xdgStateHome() / "fcitx5/macishtype" / id;
    return engine;
}

std::filesystem::path entryPath(const EngineInfo &engine) {
    return std::filesystem::path("./" + engine.manifest.entry)
        .lexically_normal();
}

bool engineIsWhole(const EngineInfo &engine) {
    auto entry = containedFile(engine.root, entryPath(engine));
    return !entry.empty() && (engine.type != EngineType::Cin ||
                              summarizeTable(entry).loads);
}

std::vector<EngineInfo>
discoverEngines(const std::vector<std::string> &languages,
                const std::string &defaultLanguage,
                std::vector<std::filesystem::path> *foldersWithoutEngine) {
    if (foldersWithoutEngine != nullptr) {
        foldersWithoutEngine->clear();
    }
    const auto &paths = fcitx::StandardPaths::global();
    auto folders = paths.locate(
        fcitx::StandardPathsType::PkgData, kEnginesSubdir,
        [](const std::filesystem::path &path) {
            std::error_code errorCode;
            return std::filesystem::is_directory(path, errorCode);
        });

    std::vector<EngineInfo> engines;
    for (const auto &[name, fullPath] : folders) {
        const auto u8id = name.u8string();
        std::string id(u8id.begin(), u8id.end());
        if (!isValidEngineId(id)) {
            MACISHTYPE_NOTICE()
                << "Skipping engine folder with invalid name (want "
                   "[A-Za-z0-9_-]): "
                << fullPath;
            continue;
        }
        if (auto engine =
                readEngineFolder(id, fullPath, languages, defaultLanguage)) {
            engines.push_back(std::move(*engine));
        } else if (foldersWithoutEngine != nullptr) {
            // A validly-named folder holding no engine: a new one
            // mid-authoring, whose manifest does not parse or which has no
            // table or several. The caller keeps its update affordance live
            // so the next pull re-scans once the folder holds an engine.
            foldersWithoutEngine->push_back(fullPath);
        }
    }

    std::sort(engines.begin(), engines.end(),
              [](const EngineInfo &lhs, const EngineInfo &rhs) {
                  return lhs.id < rhs.id;
              });
    return engines;
}

std::optional<EngineInfo>
discoverEngine(const std::string &id,
               const std::vector<std::string> &languages,
               const std::string &defaultLanguage) {
    if (!isValidEngineId(id)) {
        return std::nullopt;
    }
    // First is_directory hit wins, matching discoverEngines' map locate
    // (both enumerate layers in StandardPaths priority order).
    auto candidates = fcitx::StandardPaths::global().locateAll(
        fcitx::StandardPathsType::PkgData,
        std::filesystem::path(kEnginesSubdir) / id);
    for (const auto &candidate : candidates) {
        std::error_code errorCode;
        if (!std::filesystem::is_directory(candidate, errorCode)) {
            continue;
        }
        return readEngineFolder(id, candidate, languages, defaultLanguage);
    }
    return std::nullopt;
}

} // namespace MacishType::Fcitx5
