#include "EngineCatalog.h"

#include <algorithm>
#include <optional>

#include "../Common/Log.h"
#include "../Common/StringConvert.h"
#include "EngineOrder.h"
#include "JavaScriptEngine/JavaScriptEngine.h"
#include "JavaScriptEngine/JsHostEventLoop.h"
#include "JavaScriptEngine/PreferredLanguages.h"
#include "SettingsStore.h"

namespace MacishType::Windows {

namespace {

// The engine in folder `folder`, matched as the file system matches names.
template <typename Engines>
auto FindInFolder(Engines &engines, std::wstring_view folder) {
    return std::find_if(engines.begin(), engines.end(),
                        [folder](const auto &engine) {
                            return SameIgnoringCase(Widen(engine->Folder()),
                                                    folder);
                        });
}

// The folders of the engines `predicate` holds for, in discovery order.
template <typename Predicate>
std::vector<std::wstring>
FoldersOf(const std::vector<std::unique_ptr<JavaScriptEngine>> &engines,
          Predicate predicate) {
    std::vector<std::wstring> folders;
    for (const auto &engine : engines) {
        if (predicate(*engine)) {
            folders.push_back(Widen(engine->Folder()));
        }
    }
    return folders;
}

} // namespace

EngineCatalog::EngineCatalog(JsHostEventLoop *jsHostLoop,
                             MacishType::IntlCache *intl,
                             std::function<void()> statusChanged,
                             FetchRecoveryHook fetchRecovered)
    : _jsHostLoop(jsHostLoop), _intl(intl),
      _statusChanged(std::move(statusChanged)),
      _fetchRecovered(std::move(fetchRecovered)),
      _languages(PreferredLanguages()) {}

EngineCatalog::~EngineCatalog() = default;

void EngineCatalog::LoadJsEngines(const SettingsSnapshot &settings) {
    _jsEngines.clear();
    for (JsEngineInfo &info : DiscoverJsEngines(_languages)) {
        _jsEngines.push_back(Admit(std::move(info), settings));
    }
    Relist(settings);
    _statusChanged();
}

InputEngine *EngineCatalog::FindJsEngineInFolder(
    std::wstring_view folder) const {
    auto found = FindInFolder(_jsEngines, folder);
    return found != _jsEngines.end() ? found->get() : nullptr;
}

bool EngineCatalog::RefreshJsEngine(std::wstring_view folder, bool loadTried,
                                    const SettingsSnapshot &settings) {
    using Kind = EngineFolderContent::Kind;
    auto slot = FindInFolder(_jsEngines, folder);
    EngineFolderContent content = ReadEngineFolder(folder, _languages);
    // A folder surely gone takes the user's settings along, whether its
    // engine is listed or was dropped before for another reason.
    if (content.kind == Kind::Missing && EngineFolderGone(folder)) {
        ForgetEngineSettings(Widen(c_JsEngineIdPrefix) + std::wstring(folder));
    }
    std::vector<std::string> before = RotationIds();
    JavaScriptEngine *loading = nullptr;
    if (slot == _jsEngines.end()) {
        if (content.kind != Kind::Found) {
            LogSkippedEngineFolder(folder, content);
            return false;
        }
        std::unique_ptr<JavaScriptEngine> engine =
            Admit(std::move(*content.info), settings);
        MACISHTYPE_INFO() << engine->Id() << ": engine taken in";
        _jsEngines.push_back(std::move(engine));
    } else {
        JavaScriptEngine &current = **slot;
        switch (content.kind) {
        case Kind::Unreadable:
            MACISHTYPE_ERROR() << current.Id() << ": reload failed, "
                               << content.error;
            current.Unload(std::move(content.error));
            return false;
        case Kind::BadManifest:
            MACISHTYPE_ERROR()
                << current.Id()
                << ": reload failed, the manifest does not parse";
            current.Unload(std::move(content.error));
            return false;
        case Kind::Missing:
        case Kind::BadName:
            MACISHTYPE_NOTICE() << current.Id()
                                << " dropped, its folder is gone";
            break;
        case Kind::OtherLanguage:
            MACISHTYPE_NOTICE() << current.Id() << " dropped, it now targets "
                                << content.info->manifest.intendedLanguage;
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
    return RotationIds() != before;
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

std::vector<std::wstring> EngineCatalog::UntriedEngines() const {
    return FoldersOf(_jsEngines, [](const JavaScriptEngine &engine) {
        return engine.LoadStatus().state == EngineLoadStatus::State::NotTried;
    });
}

std::vector<std::wstring> EngineCatalog::JsEngineFolders() const {
    return FoldersOf(_jsEngines, [](const JavaScriptEngine &) { return true; });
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
    JavaScriptEngine::FetchRecoveryHook recovered =
        [this, folder](const std::string &path) {
            _fetchRecovered(folder, path);
        };
    auto engine = std::make_unique<JavaScriptEngine>(
        std::move(info), _jsHostLoop, _intl, _languages, _statusChanged,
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
                  return DiscoveredBefore(left->Folder(), right->Folder());
              });
    _engines.assign({&_example});
    for (const auto &engine : _jsEngines) {
        _engines.push_back(engine.get());
    }
    RebuildRotation(settings);
}

void EngineCatalog::RebuildRotation(const SettingsSnapshot &settings) {
    _rotation.clear();
    for (InputEngine *engine : _engines) {
        if (settings.Engine(Widen(engine->Id())).enabled) {
            _rotation.push_back(engine);
        }
    }
    ArrangeByEngineOrder(_rotation, settings.engineOrder,
                         [](const InputEngine *engine) {
                             return Widen(engine->Id());
                         });
}

} // namespace MacishType::Windows
