#include "EngineCatalog.h"

#include <algorithm>

#include "../Common/Log.h"
#include "../Common/RegistryKey.h"
#include "../Common/StringConvert.h"
#include "JavaScriptEngine/JavaScriptEngine.h"
#include "JavaScriptEngine/JsHostEventLoop.h"
#include "JavaScriptEngine/JsHostServices.h"

namespace MacishType::Windows {

EngineCatalog::EngineCatalog(JsHostEventLoop *jsHostLoop,
                             MacishType::IntlCache *intl)
    : _jsHostLoop(jsHostLoop), _intl(intl),
      _languages(PreferredLanguages()) {}

EngineCatalog::~EngineCatalog() = default;

void EngineCatalog::LoadJsEngines() {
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
            std::move(info), _jsHostLoop, _intl, _languages);
        if (Widen(engine->Id()).size() > RegistryKey::c_MaxKeyNameLength) {
            MACISHTYPE_NOTICE() << "engine " << engine->Id()
                                << " skipped: its id is too long to name "
                                   "its settings key";
            continue;
        }
        _engines.push_back(engine.get());
        _jsEngines.push_back(std::move(engine));
    }
    RebuildRotation();
}

bool EngineCatalog::SetRotationSettings(std::vector<std::wstring> order,
                                        std::vector<std::wstring> disabled) {
    _order = std::move(order);
    _disabled = std::move(disabled);
    std::vector<InputEngine *> previous = _rotation;
    RebuildRotation();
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

void EngineCatalog::RebuildRotation() {
    // Where `id` first sits in `list`, or the list's size.
    auto position = [](const std::vector<std::wstring> &list,
                       const std::wstring &id) {
        auto found = std::find_if(list.begin(), list.end(),
                                  [&id](const std::wstring &entry) {
                                      return SameIgnoringCase(entry, id);
                                  });
        return static_cast<size_t>(found - list.begin());
    };
    std::vector<std::pair<size_t, InputEngine *>> ranked;
    for (InputEngine *engine : _engines) {
        std::wstring id = Widen(engine->Id());
        if (position(_disabled, id) == _disabled.size()) {
            ranked.emplace_back(position(_order, id), engine);
        }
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
