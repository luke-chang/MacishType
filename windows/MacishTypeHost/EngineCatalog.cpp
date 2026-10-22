#include "EngineCatalog.h"

#include <algorithm>

#include "../Common/Log.h"
#include "../Common/RegistryKey.h"
#include "../Common/StringConvert.h"
#include "JavaScriptEngine/JavaScriptEngine.h"
#include "JavaScriptEngine/JsHostEventLoop.h"
#include "JavaScriptEngine/JsHostServices.h"
#include "SettingsStore.h"

namespace MacishType::Windows {

EngineCatalog::EngineCatalog(JsHostEventLoop *jsHostLoop,
                             MacishType::IntlCache *intl,
                             std::function<void()> statusChanged)
    : _jsHostLoop(jsHostLoop), _intl(intl),
      _statusChanged(std::move(statusChanged)),
      _languages(PreferredLanguages()) {}

EngineCatalog::~EngineCatalog() = default;

void EngineCatalog::LoadJsEngines(const SettingsSnapshot &settings) {
    _engines.assign({&_example});
    _jsEngines.clear();
    for (JsEngineInfo &info : DiscoverJsEngines(_languages)) {
        if (info.manifest.intendedLanguage != c_HostLanguage) {
            MACISHTYPE_INFO() << "engine " << info.folder << " targets "
                              << info.manifest.intendedLanguage
                              << ", no profile for it";
            continue;
        }
        auto engine = std::make_unique<JavaScriptEngine>(
            std::move(info), _jsHostLoop, _intl, _languages, _statusChanged);
        std::wstring id = Widen(engine->Id());
        if (id.size() > RegistryKey::c_MaxKeyNameLength) {
            MACISHTYPE_NOTICE() << "engine " << engine->Id()
                                << " skipped: its id is too long to name "
                                   "its settings key";
            continue;
        }
        engine->ApplyUserSettings(settings.Engine(id));
        _engines.push_back(engine.get());
        _jsEngines.push_back(std::move(engine));
    }
    RebuildRotation(settings);
    _statusChanged();
}

bool EngineCatalog::ApplySettings(const SettingsSnapshot &settings) {
    for (InputEngine *engine : _engines) {
        engine->ApplyUserSettings(settings.Engine(Widen(engine->Id())));
    }
    std::vector<InputEngine *> previous = _rotation;
    RebuildRotation(settings);
    if (_rotation.empty() && !previous.empty()) {
        MACISHTYPE_NOTICE() << "every engine is turned off; input is "
                               "alphanumeric only";
    }
    return _rotation != previous;
}

InputEngine *EngineCatalog::FindInRotation(const std::string &id) const {
    for (InputEngine *engine : _rotation) {
        if (engine->Id() == id) {
            return engine;
        }
    }
    return nullptr;
}

bool EngineCatalog::InRotation(const InputEngine *engine) const {
    return std::find(_rotation.begin(), _rotation.end(), engine) !=
           _rotation.end();
}

InputEngine *EngineCatalog::LastUsed() const {
    if (InputEngine *engine = FindInRotation(_lastUsedId)) {
        return engine;
    }
    return _rotation.empty() ? nullptr : _rotation.front();
}

void EngineCatalog::RebuildRotation(const SettingsSnapshot &settings) {
    const std::vector<std::wstring> &order = settings.engineOrder;
    std::vector<std::pair<size_t, InputEngine *>> ranked;
    for (InputEngine *engine : _engines) {
        std::wstring id = Widen(engine->Id());
        if (!settings.Engine(id).enabled) {
            continue;
        }
        // Where the order first names it, or past the end.
        auto found = std::find_if(order.begin(), order.end(),
                                  [&id](const std::wstring &entry) {
                                      return SameIgnoringCase(entry, id);
                                  });
        ranked.emplace_back(static_cast<size_t>(found - order.begin()),
                            engine);
    }
    // Stable, so the engines the order leaves out keep discovery order.
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const auto &first, const auto &second) {
                         return first.first < second.first;
                     });
    _rotation.clear();
    for (const auto &entry : ranked) {
        _rotation.push_back(entry.second);
    }
}

} // namespace MacishType::Windows
