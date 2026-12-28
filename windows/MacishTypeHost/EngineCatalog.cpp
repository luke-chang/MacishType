#include "EngineCatalog.h"

#include <algorithm>
#include <optional>

#include "../Common/JsonWriter.h"
#include "../Common/Log.h"
#include "../Common/StringConvert.h"
#include "../Common/TextServiceSettings.h"
#include "EngineOrder.h"
#include "JavaScriptEngine/JavaScriptEngine.h"
#include "JavaScriptEngine/JsHostEventLoop.h"
#include "JavaScriptEngine/PreferredLanguages.h"
#include "SettingsStore.h"

namespace MacishType::Windows {

namespace {

// The engine in folder `folder` of `layer`, matched as the file system
// matches names.
template <typename Engines>
auto FindInFolder(Engines &engines, EngineLayer layer,
                  std::wstring_view folder) {
    return std::find_if(
        engines.begin(), engines.end(), [layer, folder](const auto &engine) {
            return engine->Layer() == layer &&
                   SameIgnoringCase(Widen(engine->Folder()), folder);
        });
}

InputEngine *FindById(const std::vector<InputEngine *> &engines,
                      const std::string &id) {
    for (InputEngine *engine : engines) {
        if (engine->Id() == id) {
            return engine;
        }
    }
    return nullptr;
}

// The folders of the engines of `layer` `predicate` holds for, in
// discovery order.
template <typename Predicate>
std::vector<std::wstring>
FoldersOf(const std::vector<std::unique_ptr<JavaScriptEngine>> &engines,
          EngineLayer layer, Predicate predicate) {
    std::vector<std::wstring> folders;
    for (const auto &engine : engines) {
        if (engine->Layer() == layer && predicate(*engine)) {
            folders.push_back(Widen(engine->Folder()));
        }
    }
    return folders;
}

} // namespace

EngineCatalog::EngineCatalog(JsHostEventLoop *jsHostLoop,
                             MacishType::IntlCache *intl,
                             FullwidthStore *fullwidth,
                             SimplifiedOutput *simplified,
                             std::function<void()> statusChanged,
                             StorageWatchHook watchStorage,
                             FetchRecoveryHook fetchRecovered,
                             EngineStatusHook engineStatusChanged)
    : _jsHostLoop(jsHostLoop), _intl(intl), _fullwidth(fullwidth),
      _simplified(simplified), _statusChanged(std::move(statusChanged)),
      _watchStorage(std::move(watchStorage)),
      _fetchRecovered(std::move(fetchRecovered)),
      _engineStatusChanged(std::move(engineStatusChanged)),
      _languages(PreferredLanguages()), _lastUsedId(ReadLastUsedEngine()),
      _publishedLastUsed(ReadLastUsedEngineState()) {}

EngineCatalog::~EngineCatalog() = default;

void EngineCatalog::LoadJsEngines(const SettingsSnapshot &settings) {
    for (const auto &engine : _jsEngines) {
        engine->StopStorageWatch();
    }
    _jsEngines.clear();
    for (JsEngineInfo &info : DiscoverJsEngines(_languages)) {
        _jsEngines.push_back(Admit(std::move(info), settings));
    }
    Relist(settings);
    _statusChanged();
}

InputEngine *EngineCatalog::FindJsEngine(EngineLayer layer,
                                         std::wstring_view folder) const {
    auto found = FindInFolder(_jsEngines, layer, folder);
    return found != _jsEngines.end() ? found->get() : nullptr;
}

EngineRefresh EngineCatalog::RefreshJsEngine(EngineLayer layer,
                                             std::wstring_view folder,
                                             bool loadTried,
                                             const SettingsSnapshot &settings) {
    using Kind = EngineFolderContent::Kind;
    using Change = EngineRefresh::Change;
    auto slot = FindInFolder(_jsEngines, layer, folder);
    EngineFolderContent content = ReadEngineFolder(layer, folder, _languages);
    // A folder of the user's surely gone takes their settings along,
    // whether its engine is listed or was dropped before for another
    // reason. A built-in engine's settings stay, as the native engine's do.
    if (layer == EngineLayer::User && content.kind == Kind::Missing &&
        EngineFolderGone(layer, folder)) {
        ForgetEngineSettings(Widen(JsEngineIdOf(layer, Narrow(folder))));
    }
    std::vector<std::string> before = RotationIds();
    EngineRefresh refresh;
    JavaScriptEngine *loading = nullptr;
    if (slot == _jsEngines.end()) {
        if (content.kind != Kind::Found) {
            LogSkippedEngineFolder(layer, folder, content);
            return refresh;
        }
        std::unique_ptr<JavaScriptEngine> engine =
            Admit(std::move(*content.info), settings);
        MACISHTYPE_INFO() << engine->Id() << ": engine taken in";
        refresh = {Change::Added, engine->Id(), engine->Name()};
        _jsEngines.push_back(std::move(engine));
    } else {
        JavaScriptEngine &current = **slot;
        refresh = {Change::Replaced, current.Id(), current.Name()};
        switch (content.kind) {
        case Kind::Unreadable:
        case Kind::BadManifest:
            MACISHTYPE_ERROR() << current.Id() << ": reload failed, "
                               << (content.kind == Kind::BadManifest
                                       ? "the manifest does not parse"
                                       : content.error);
            current.Unload(std::move(content.error));
            refresh.change = Change::Failed;
            return refresh;
        case Kind::Missing:
        case Kind::BadName:
            MACISHTYPE_NOTICE() << current.Id()
                                << " dropped, its folder is gone";
            refresh.change = Change::FolderGone;
            break;
        case Kind::OtherLanguage:
            MACISHTYPE_NOTICE() << current.Id() << " dropped, it now targets "
                                << content.info->manifest.intendedLanguage;
            refresh.change = Change::OtherLanguage;
            break;
        case Kind::Found:
            break;
        }
        bool tried =
            current.LoadStatus().state != EngineLoadStatus::State::NotTried;
        std::unique_ptr<JavaScriptEngine> replacement =
            content.kind == Kind::Found
                ? Admit(std::move(*content.info), settings)
                : nullptr;
        if (replacement && loadTried && tried) {
            loading = replacement.get();
        }
        current.StopStorageWatch();
        if (replacement) {
            *slot = std::move(replacement);
        } else {
            _jsEngines.erase(slot);
        }
    }
    Relist(settings);
    if (loading != nullptr) {
        loading->EnsureLoaded();
    }
    _statusChanged();
    refresh.rotationChanged = RotationIds() != before;
    return refresh;
}

std::optional<std::string>
EngineCatalog::ReloadTrigger(const InputEngine &engine,
                             const std::set<std::string> &changedPaths) {
    JavaScriptEngine *jsEngine = JsEngine(engine);
    if (jsEngine == nullptr) {
        return std::nullopt;
    }
    return jsEngine->ReloadTrigger(changedPaths);
}

void EngineCatalog::HandleStorageChanges(
    const InputEngine &engine, const std::set<std::string> &changedPaths) {
    if (JavaScriptEngine *jsEngine = JsEngine(engine)) {
        jsEngine->HandleStorageChanges(changedPaths);
    }
}

bool EngineCatalog::HasRuntime(const InputEngine &engine) const {
    JavaScriptEngine *jsEngine = JsEngine(engine);
    return jsEngine != nullptr && jsEngine->HasRuntime();
}

std::vector<std::wstring>
EngineCatalog::UntriedEngines(EngineLayer layer) const {
    return FoldersOf(_jsEngines, layer, [](const JavaScriptEngine &engine) {
        return engine.LoadStatus().state == EngineLoadStatus::State::NotTried;
    });
}

std::vector<std::wstring>
EngineCatalog::EngineFolders(EngineLayer layer) const {
    return FoldersOf(_jsEngines, layer,
                     [](const JavaScriptEngine &) { return true; });
}

bool EngineCatalog::ApplySettings(const SettingsSnapshot &settings) {
    _settingsApplied = true;
    for (InputEngine *engine : _engines) {
        engine->ApplyUserSettings(settings.Engine(Widen(engine->Id())));
    }
    std::vector<InputEngine *> previous = _rotation;
    RebuildRotation(settings);
    return _rotation != previous;
}

InputEngine *EngineCatalog::Find(const std::string &id) const {
    return FindById(_engines, id);
}

InputEngine *EngineCatalog::FindInRotation(const std::string &id) const {
    return FindById(_rotation, id);
}

bool EngineCatalog::InRotation(const InputEngine *engine) const {
    return std::find(_rotation.begin(), _rotation.end(), engine) !=
           _rotation.end();
}

// Matched exactly: RebuildRotation spells the id the way its engine does.
InputEngine *EngineCatalog::LastUsed() const {
    if (InputEngine *engine = FindInRotation(_lastUsedId)) {
        return engine;
    }
    return _rotation.empty() ? nullptr : _rotation.front();
}

// Every key an engine takes comes through here, so only a change is
// written; a failed write is tried again with the next key.
void EngineCatalog::Use(const InputEngine &engine) {
    if (_lastUsedStored && _lastUsedPublished && engine.Id() == _lastUsedId) {
        return;
    }
    if (!_lastUsedStored || engine.Id() != _lastUsedId) {
        _lastUsedId = engine.Id();
        _lastUsedStored = WriteLastUsedEngine(_lastUsedId);
    }
    PublishLastUsed();
}

// Waits for the user's settings: a rotation built before them can name an
// engine they turn off. With no engine on, it is emptied.
void EngineCatalog::PublishLastUsed() {
    if (!_settingsApplied) {
        return;
    }
    std::string state;
    if (const InputEngine *engine = LastUsed()) {
        state = "{";
        AppendEngineStateJson(state, engine, engine->FullwidthAvailable());
        state += '}';
    }
    if (state == _publishedLastUsed) {
        _lastUsedPublished = true;
        return;
    }
    _lastUsedPublished = WriteLastUsedEngineState(state);
    if (!_lastUsedPublished) {
        return;
    }
    _publishedLastUsed = std::move(state);
    // A thread that does not share reads it only as it starts on an engine.
    if (_sharing) {
        BroadcastTextServiceSettingsChanged();
    }
}

std::vector<InputEngine *> EngineCatalog::NativeEngines() {
#ifdef MACISHTYPE_NO_EXAMPLE_ENGINE
    return {};
#else
    return {&_example};
#endif
}

JavaScriptEngine *EngineCatalog::JsEngine(const InputEngine &engine) const {
    for (const auto &candidate : _jsEngines) {
        if (candidate.get() == &engine) {
            return candidate.get();
        }
    }
    return nullptr;
}

std::unique_ptr<JavaScriptEngine>
EngineCatalog::Admit(JsEngineInfo info, const SettingsSnapshot &settings) {
    std::wstring folder = Widen(info.folder);
    JavaScriptEngine::StorageWatchHook watch;
    if (!info.storageRoot.empty()) {
        watch = [this, folder](const std::filesystem::path &root) {
            _watchStorage(folder, root);
        };
    }
    // Only the user's engines have their folders watched, so only their
    // failed fetches are ever rechecked.
    JavaScriptEngine::FetchRecoveryHook recovered;
    if (info.layer == EngineLayer::User) {
        recovered = [this, folder](const std::string &path) {
            _fetchRecovered(folder, path);
        };
    }
    // The published state says whether the engine's full-width mode works,
    // which loading or failing turns over.
    auto statusChanged = [this](const JavaScriptEngine &engine) {
        PublishLastUsed();
        _statusChanged();
        _engineStatusChanged(engine);
    };
    auto engine = std::make_unique<JavaScriptEngine>(
        std::move(info), _jsHostLoop, _intl, _fullwidth, _simplified,
        _languages, std::move(statusChanged), std::move(watch),
        std::move(recovered));
    engine->ApplyUserSettings(settings.Engine(Widen(engine->Id())));
    return engine;
}

std::vector<std::string> EngineCatalog::RotationIds() const {
    std::vector<std::string> ids;
    for (const InputEngine *engine : _rotation) {
        ids.push_back(engine->Id());
    }
    return ids;
}

void EngineCatalog::Relist(const SettingsSnapshot &settings) {
    std::sort(_jsEngines.begin(), _jsEngines.end(),
              [](const auto &left, const auto &right) {
                  return DiscoveredBefore(left->Layer(), left->Folder(),
                                          right->Layer(), right->Folder());
              });
    _engines = NativeEngines();
    for (const auto &engine : _jsEngines) {
        _engines.push_back(engine.get());
    }
    RebuildRotation(settings);
}

void EngineCatalog::RebuildRotation(const SettingsSnapshot &settings) {
    _ordered = _engines;
    ArrangeByEngineOrder(_ordered, settings.engineOrder,
                         [](const InputEngine *engine) {
                             return Widen(engine->Id());
                         });
    _rotation.clear();
    for (InputEngine *engine : _ordered) {
        if (settings.EngineEnabled(Widen(engine->Id()))) {
            _rotation.push_back(engine);
        }
    }
    // The id read back from the registry names its engine as the registry
    // keys ids name do, whatever the case; spelled the engine's way, it
    // matches exactly from here on.
    std::wstring lastUsed = Widen(_lastUsedId);
    for (const InputEngine *engine : _rotation) {
        if (SameIgnoringCase(Widen(engine->Id()), lastUsed)) {
            _lastUsedId = engine->Id();
            break;
        }
    }
    // Every engine that starts off is out of a rotation built before the
    // user's settings.
    std::string_view emptyReason;
    if (_rotation.empty() && _settingsApplied) {
        emptyReason =
            _engines.empty() ? "no engine found" : "every engine is turned off";
    }
    if (!emptyReason.empty() && emptyReason != _emptyReason) {
        MACISHTYPE_NOTICE() << emptyReason << "; input is alphanumeric only";
    }
    _emptyReason = emptyReason;
    _sharing = settings.textService.shareInputMode;
    // The rotation's head stands in for an engine turned off, and a reload
    // may rename or relabel the engine.
    PublishLastUsed();
}

void AppendEngineStateJson(std::string &json, const InputEngine *engine,
                           bool fullwidthInput) {
    json += R"("engine":")";
    AppendJsonEscaped(json, engine->Id());
    json += R"(","label":")";
    AppendJsonEscaped(json, engine->Label());
    json += R"(","name":")";
    AppendJsonEscaped(json, engine->Name());
    json += R"(","fullwidthInput":)";
    json += fullwidthInput ? "true" : "false";
}

} // namespace MacishType::Windows
