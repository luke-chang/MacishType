#include "EngineCatalog.h"

#include <algorithm>
#include <filesystem>
#include <optional>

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
    _jsEngines.clear();
    for (JsEngineInfo &info : DiscoverJsEngines(_languages)) {
        if (auto engine = Admit(std::move(info), settings)) {
            _jsEngines.push_back(std::move(engine));
        }
    }
    Relist(settings);
    _statusChanged();
}

InputEngine *EngineCatalog::FindJsEngine(std::wstring_view id) const {
    for (const auto &engine : _jsEngines) {
        if (SameIgnoringCase(Widen(engine->Id()), id)) {
            return engine.get();
        }
    }
    return nullptr;
}

void EngineCatalog::ReloadJsEngine(const InputEngine *engine,
                                   const SettingsSnapshot &settings) {
    auto slot = std::find_if(
        _jsEngines.begin(), _jsEngines.end(),
        [engine](const auto &candidate) { return candidate.get() == engine; });
    if (slot == _jsEngines.end()) {
        return;
    }
    JavaScriptEngine &current = **slot;
    bool tried =
        current.LoadStatus().state != EngineLoadStatus::State::NotTried;
    std::error_code folderError;
    std::filesystem::file_status folder =
        std::filesystem::status(current.Root(), folderError);
    // A folder that cannot be read (one being deleted, or denied to the
    // host) is not gone: its engine stays, failed.
    if (folderError &&
        folder.type() != std::filesystem::file_type::not_found) {
        std::string error = "Cannot read the engine folder, error " +
                            std::to_string(folderError.value());
        MACISHTYPE_ERROR() << current.Id() << ": reload failed, " << error;
        current.Unload(std::move(error));
        return;
    }
    std::optional<JsEngineInfo> info;
    if (std::filesystem::is_directory(folder)) {
        std::string error;
        info = ReadJsEngine(current.Root(), _languages, &error);
        if (!info) {
            MACISHTYPE_ERROR() << current.Id() << ": reload failed, the "
                                  "manifest does not parse";
            current.Unload(std::move(error));
            return;
        }
    } else {
        MACISHTYPE_NOTICE() << current.Id() << " dropped, its folder is gone";
    }
    std::unique_ptr<JavaScriptEngine> replacement =
        info ? Admit(std::move(*info), settings) : nullptr;
    JavaScriptEngine *loading = tried ? replacement.get() : nullptr;
    if (replacement) {
        *slot = std::move(replacement);
    } else {
        _jsEngines.erase(slot);
    }
    Relist(settings);
    if (loading != nullptr) {
        loading->EnsureLoaded();
    }
    _statusChanged();
}

bool EngineCatalog::AdmitJsEngine(std::wstring_view id,
                                  const SettingsSnapshot &settings) {
    const std::wstring prefix = Widen(c_JsEngineIdPrefix);
    if (id.size() <= prefix.size() ||
        !SameIgnoringCase(id.substr(0, prefix.size()), prefix)) {
        MACISHTYPE_INFO() << Narrow(id) << " names no JS engine";
        return false;
    }
    std::optional<JsEngineInfo> info =
        DiscoverJsEngine(id.substr(prefix.size()), _languages);
    if (!info) {
        return false;
    }
    std::unique_ptr<JavaScriptEngine> engine =
        Admit(std::move(*info), settings);
    if (!engine) {
        return false;
    }
    MACISHTYPE_INFO() << engine->Id() << ": engine taken in";
    _jsEngines.push_back(std::move(engine));
    Relist(settings);
    _statusChanged();
    return true;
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

std::unique_ptr<JavaScriptEngine>
EngineCatalog::Admit(JsEngineInfo info, const SettingsSnapshot &settings) {
    if (info.manifest.intendedLanguage != c_HostLanguage) {
        MACISHTYPE_INFO() << "engine " << info.folder << " targets "
                          << info.manifest.intendedLanguage
                          << ", no profile for it";
        return nullptr;
    }
    auto engine = std::make_unique<JavaScriptEngine>(
        std::move(info), _jsHostLoop, _intl, _languages, _statusChanged);
    std::wstring id = Widen(engine->Id());
    if (id.size() > RegistryKey::c_MaxKeyNameLength) {
        MACISHTYPE_NOTICE() << "engine " << engine->Id()
                            << " skipped: its id is too long to name its "
                               "settings key";
        return nullptr;
    }
    engine->ApplyUserSettings(settings.Engine(id));
    return engine;
}

void EngineCatalog::Relist(const SettingsSnapshot &settings) {
    // By folder name, which every JS id prefixes alike.
    std::sort(_jsEngines.begin(), _jsEngines.end(),
              [](const auto &left, const auto &right) {
                  return left->Id() < right->Id();
              });
    _engines.assign({&_example});
    for (const auto &engine : _jsEngines) {
        _engines.push_back(engine.get());
    }
    RebuildRotation(settings);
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
