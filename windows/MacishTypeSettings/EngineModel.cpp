#include "EngineModel.h"

#include <algorithm>
#include <utility>
#include <variant>

#include "../Common/JsonReader.h"
#include "../Common/StringConvert.h"
#include "../MacishTypeHost/DataTablePath.h"
#include "../MacishTypeHost/EngineOrder.h"
#include "../MacishTypeHost/ExampleEngine/ExampleEngineInfo.h"
#include "../MacishTypeHost/JavaScriptEngine/EngineSettingsValues.h"
#include "../MacishTypeHost/JavaScriptEngine/PreferredLanguages.h"

namespace MacishType::Windows {

namespace {

SettingsSnapshot g_settings;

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
    engine.enabled = stored.enabled;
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
                                DiscoveredBefore(left.js->folder,
                                                 right.js->folder);
                     });
    ArrangeByEngineOrder(
        engines, g_settings.engineOrder,
        [](const Engine &engine) -> const std::wstring & { return engine.id; });
}

} // namespace

void LoadEngines() {
    g_settings = ReadSettingsSnapshot().value_or(SettingsSnapshot());
    // Discovery takes only engines in the host's language.
    bool associatedAvailable =
        !AssociatedDictionaryPath(c_HostLanguage).empty();
    std::vector<JsEngineInfo> found = DiscoverJsEngines(PreferredLanguages());
    std::vector<Engine> engines;
    engines.reserve(found.size() + 1);
    Engine &native = engines.emplace_back();
    native.id = Widen(c_ExampleEngineId);
    native.name = Widen(c_ExampleEngineName);
    native.badge = Widen(c_ExampleEngineLabel);
    native.native = true;
    native.associatedDefault = c_ExampleEngineAssociatedModeDefault;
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
    Arrange(engines);
    Engines() = std::move(engines);
}

bool ReloadSettings() {
    std::optional<SettingsSnapshot> read = ReadSettingsSnapshot();
    if (!read || *read == g_settings) {
        return false;
    }
    SettingsSnapshot before = std::exchange(g_settings, std::move(*read));
    // An engine whose settings did not change is not resolved again, which
    // would log its damaged values again.
    for (Engine &engine : Engines()) {
        if (before.Engine(engine.id) != g_settings.Engine(engine.id)) {
            ApplySettings(engine);
        }
    }
    if (before.engineOrder != g_settings.engineOrder) {
        Arrange(Engines());
    }
    return true;
}

std::vector<Engine> &Engines() {
    static std::vector<Engine> engines;
    return engines;
}

const SettingsSnapshot &Settings() { return g_settings; }

} // namespace MacishType::Windows
