#include "EngineModel.h"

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

Engine NativeEngine(bool associatedAvailable) {
    Engine engine;
    engine.id = Widen(c_ExampleEngineId);
    engine.name = Widen(c_ExampleEngineName);
    engine.badge = Widen(c_ExampleEngineLabel);
    engine.native = true;
    const EngineUserSettings &stored = g_settings.Engine(engine.id);
    engine.enabled = stored.enabled;
    engine.associatedAvailable = associatedAvailable;
    engine.associatedMode = stored.enableAssociatedMode.value_or(
        c_ExampleEngineAssociatedModeDefault);
    return engine;
}

Engine JsEngine(JsEngineInfo info, bool associatedAvailable) {
    Engine engine;
    std::string id = JsEngineId(info);
    engine.id = Widen(id);
    engine.name = Widen(JsEngineName(info));
    engine.badge = Widen(JsEngineLabel(info));
    const EngineUserSettings &stored = g_settings.Engine(engine.id);
    engine.enabled = stored.enabled;
    engine.associatedAvailable = associatedAvailable;
    ResolvedEngineSettings resolved = ResolveEngineSettings(
        info.manifest, associatedAvailable, stored.enableAssociatedMode,
        stored.manifestSettingsJson, id);
    engine.associatedMode = resolved.associatedMode;
    engine.values = ValuesByKey(resolved.valuesJson);
    engine.js = std::move(info);
    return engine;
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
    engines.push_back(NativeEngine(associatedAvailable));
    for (JsEngineInfo &info : found) {
        engines.push_back(JsEngine(std::move(info), associatedAvailable));
    }
    ArrangeByEngineOrder(
        engines, g_settings.engineOrder,
        [](const Engine &engine) -> const std::wstring & { return engine.id; });
    Engines() = std::move(engines);
}

std::vector<Engine> &Engines() {
    static std::vector<Engine> engines;
    return engines;
}

const SettingsSnapshot &Settings() { return g_settings; }

} // namespace MacishType::Windows
