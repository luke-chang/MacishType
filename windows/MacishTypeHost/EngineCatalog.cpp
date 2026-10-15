#include "EngineCatalog.h"

#include "../Common/Log.h"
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
        _jsEngines.push_back(std::make_unique<JavaScriptEngine>(
            std::move(info), _jsHostLoop, _intl, _languages));
        _engines.push_back(_jsEngines.back().get());
    }
    RebuildRotation();
}

InputEngine *EngineCatalog::FindInRotation(const std::string &id) const {
    for (InputEngine *engine : _rotation) {
        if (engine->Id() == id) {
            return engine;
        }
    }
    return nullptr;
}

InputEngine *EngineCatalog::LastUsed() const {
    InputEngine *engine = FindInRotation(_lastUsedId);
    return engine != nullptr ? engine : _rotation.front();
}

void EngineCatalog::RebuildRotation() { _rotation = _engines; }

} // namespace MacishType::Windows
