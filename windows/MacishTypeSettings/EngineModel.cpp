#include "EngineModel.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <utility>
#include <variant>

#include "../Common/JsonReader.h"
#include "../Common/StringConvert.h"
#include "../MacishTypeHost/DataTablePath.h"
#include "../MacishTypeHost/EngineOrder.h"
#include "../MacishTypeHost/ExampleEngine/ExampleEngineInfo.h"
#include "../MacishTypeHost/JavaScriptEngine/EngineSettingsValues.h"
#include "../MacishTypeHost/JavaScriptEngine/PreferredLanguages.h"
#include "SettingsWriter.h"

namespace MacishType::Windows {

namespace {

SettingsSnapshot g_settings;

// An engine folder as it stood when the engines were read: what tells that
// discovery would find something else.
struct FolderStamp {
    std::wstring name;
    // The manifest's; zero when it cannot be read.
    uint64_t written = 0;
    uint64_t size = 0;

    bool operator==(const FolderStamp &) const = default;
};
// Both engine directories', each on its own: the host does not watch the
// built-in one, but an install or a debug build changes it while the app
// may be open.
std::map<EngineLayer, std::vector<FolderStamp>> g_folders;

// nullopt when the folders of `layer` cannot be listed in full.
std::optional<std::vector<FolderStamp>> ReadFolderStamps(EngineLayer layer) {
    bool complete = false;
    std::vector<std::wstring> names = EngineFolderNames(layer, &complete);
    if (!complete) {
        return std::nullopt;
    }
    std::filesystem::path directory = EnginesDirectory(layer);
    std::vector<FolderStamp> stamps;
    for (std::wstring &name : names) {
        FolderStamp &stamp = stamps.emplace_back();
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (GetFileAttributesExW(
                (directory / name / c_ManifestFileName).c_str(),
                GetFileExInfoStandard, &data)) {
            stamp.written =
                (uint64_t{data.ftLastWriteTime.dwHighDateTime} << 32) |
                data.ftLastWriteTime.dwLowDateTime;
            stamp.size =
                (uint64_t{data.nFileSizeHigh} << 32) | data.nFileSizeLow;
        }
        stamp.name = std::move(name);
    }
    return stamps;
}


// The object SettingsValuesJson makes, by key.
std::map<std::string, MacishType::JsonValue>
ValuesByKey(const std::string &valuesJson) {
    JsonValue parsed;
    if (!ParseJson(valuesJson, &parsed) || !parsed.IsObject()) {
        return {};
    }
    using Fields = std::vector<std::pair<std::string, MacishType::JsonValue>>;
    Fields fields = std::get<Fields>(ComparableJson(parsed).data);
    return {std::make_move_iterator(fields.begin()),
            std::make_move_iterator(fields.end())};
}

// Gives `engine` what the settings hold for it.
void ApplySettings(Engine &engine) {
    const EngineUserSettings &stored = g_settings.Engine(engine.id);
    engine.enabled = g_settings.EngineEnabled(engine.id);
    engine.fontSize = stored.candidateWindowFontSize;
    if (engine.native) {
        engine.associatedMode =
            stored.enableAssociatedMode.value_or(engine.associatedDefault);
        return;
    }
    if (!engine.js) {
        return;
    }
    ResolvedEngineSettings resolved = ResolveEngineSettings(
        engine.js->manifest, engine.associatedAvailable,
        stored.enableAssociatedMode, stored.manifestSettingsJson,
        Narrow(engine.id));
    engine.associatedMode = resolved.associatedMode;
    engine.values = ValuesByKey(resolved.valuesJson);
}

// Puts the engines in the order the host lists them.
void Arrange(std::vector<Engine> &engines) {
    std::stable_sort(engines.begin(), engines.end(),
                     [](const Engine &left, const Engine &right) {
                         if (left.native != right.native) {
                             return left.native;
                         }
                         return left.js && right.js &&
                                DiscoveredBefore(
                                    left.js->layer, left.js->folder,
                                    right.js->layer, right.js->folder);
                     });
    ArrangeByEngineOrder(
        engines, g_settings.engineOrder,
        [](const Engine &engine) -> const std::wstring & { return engine.id; });
}

// The engines found, with the settings applied.
std::vector<Engine> ReadEngines() {
    // Discovery takes only engines in the host's language.
    bool associatedAvailable =
        !AssociatedDictionaryPath(c_HostLanguage).empty();
    std::vector<JsEngineInfo> found = DiscoverJsEngines(PreferredLanguages());
    std::vector<Engine> engines;
    engines.reserve(found.size() + (c_HasExampleEngine ? 1 : 0));
    if constexpr (c_HasExampleEngine) {
        Engine &native = engines.emplace_back();
        native.id = Widen(c_ExampleEngineId);
        native.name = Widen(c_ExampleEngineName);
        native.badge = Widen(c_ExampleEngineLabel);
        native.native = true;
        native.associatedDefault = c_ExampleEngineAssociatedModeDefault;
    }
    for (JsEngineInfo &info : found) {
        Engine &engine = engines.emplace_back();
        engine.id = Widen(JsEngineId(info));
        engine.name = Widen(JsEngineName(info));
        engine.badge = Widen(JsEngineLabel(info));
        engine.associatedDefault =
            ResolvedAssociatedMode(info.manifest, true, std::nullopt);
        engine.js = std::move(info);
    }
    for (Engine &engine : engines) {
        engine.associatedAvailable = associatedAvailable;
        ApplySettings(engine);
    }
    return engines;
}

} // namespace

const Engine *FindEngine(const std::vector<Engine> &engines,
                         const std::wstring &id) {
    auto found = std::ranges::find_if(engines, [&id](const Engine &engine) {
        return SameIgnoringCase(engine.id, id);
    });
    return found != engines.end() ? &*found : nullptr;
}

void LoadEngines() {
    g_settings = ReadSettingsSnapshot().value_or(SettingsSnapshot());
    for (EngineLayer layer : c_EngineLayers) {
        g_folders[layer] =
            ReadFolderStamps(layer).value_or(std::vector<FolderStamp>());
    }
    std::vector<Engine> engines = ReadEngines();
    Arrange(engines);
    Engines() = std::move(engines);
}

bool EngineFoldersChanged() {
    bool changed = false;
    for (EngineLayer layer : c_EngineLayers) {
        std::optional<std::vector<FolderStamp>> folders =
            ReadFolderStamps(layer);
        if (folders && *folders != g_folders[layer]) {
            g_folders[layer] = std::move(*folders);
            changed = true;
        }
    }
    return changed;
}

ShownChange RereadEngines(bool hostRunning) {
    std::vector<Engine> engines = ReadEngines();
    std::vector<std::string> languages = PreferredLanguages();
    for (const Engine &before : Engines()) {
        if (!hostRunning || !before.js ||
            FindEngine(engines, before.id) != nullptr) {
            continue;
        }
        // The host keeps an engine whose manifest stops parsing or whose
        // folder it cannot read, as it last read it, and reports it failed.
        using Kind = EngineFolderContent::Kind;
        Kind kind = ReadEngineFolder(before.js->layer, Widen(before.js->folder),
                                     languages)
                        .kind;
        if (kind == Kind::BadManifest || kind == Kind::Unreadable) {
            engines.push_back(before);
        }
    }
    ShownChange change;
    for (Engine &engine : engines) {
        if (const Engine *before = FindEngine(Engines(), engine.id)) {
            engine.load = before->load;
            engine.reloadRequest = before->reloadRequest;
            if (*before != engine) {
                change.pages.push_back(engine.id);
            }
        }
    }
    Arrange(engines);
    if (engines != Engines()) {
        change.pane = true;
        change.pages.insert(change.pages.end(), {L"general", L"about"});
        Engines() = std::move(engines);
    }
    return change;
}

ShownChange ReloadSettings() {
    ShownChange change;
    std::optional<SettingsSnapshot> read = ReadSettingsSnapshot();
    if (!read || *read == g_settings) {
        return change;
    }
    SettingsSnapshot before = std::exchange(g_settings, std::move(*read));
    // An engine's page names the keys that select its completions.
    const bool selectionKeys = before.associatedModeSelectionKeys !=
                               g_settings.associatedModeSelectionKeys;
    // An engine whose settings did not change is not resolved again, which
    // would log its damaged values again.
    for (Engine &engine : Engines()) {
        const bool own =
            before.Engine(engine.id) != g_settings.Engine(engine.id);
        if (own) {
            const bool enabled = engine.enabled;
            ApplySettings(engine);
            change.pane = change.pane || engine.enabled != enabled;
        }
        if (own || selectionKeys) {
            change.pages.push_back(engine.id);
        }
    }
    if (before.engineOrder != g_settings.engineOrder) {
        Arrange(Engines());
        change.pane = true;
    }
    // The general page lists the engines as the pane does, next to every
    // setting that is not one engine's.
    before.engines = g_settings.engines;
    if (change.pane || before != g_settings) {
        change.pages.push_back(L"general");
    }
    return change;
}

ShownChange ApplyHostStates(const HostStates &states) {
    ShownChange change;
    for (Engine &engine : Engines()) {
        bool changed = false;
        // A loaded engine looks like one not tried, so becoming one is no
        // change.
        EngineLoad load;
        if (auto found = states.engines.find(engine.id);
            found != states.engines.end() &&
            (found->second.state == LoadState::Failed ||
             found->second.state == LoadState::Stale)) {
            load = found->second;
        }
        // A reload is done once the host has served what was written or
        // later.
        if (auto served = states.requests.find(engine.id);
            engine.reloadRequest != 0 && served != states.requests.end() &&
            served->second >= engine.reloadRequest) {
            engine.reloadRequest = 0;
            changed = true;
        }
        if (engine.load != load) {
            change.pane = change.pane ||
                          (engine.load.state == LoadState::Failed) !=
                              (load.state == LoadState::Failed);
            engine.load = std::move(load);
            changed = true;
        }
        if (changed) {
            change.pages.push_back(engine.id);
        }
    }
    return change;
}

bool RequestReload(const std::wstring &id) {
    for (Engine &engine : Engines()) {
        if (SameIgnoringCase(engine.id, id)) {
            std::optional<uint64_t> written = WriteReloadRequest(engine.id);
            engine.reloadRequest = written.value_or(engine.reloadRequest);
            return written.has_value();
        }
    }
    return false;
}

std::vector<Engine> &Engines() {
    static std::vector<Engine> engines;
    return engines;
}

const SettingsSnapshot &Settings() { return g_settings; }

} // namespace MacishType::Windows
