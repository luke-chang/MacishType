#include "EngineReloads.h"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

#include "../Common/Log.h"
#include "../Common/StringConvert.h"
#include "EngineCatalog.h"
#include "JavaScriptEngine/EngineDiscovery.h"
#include "ReloadPolicy.h"

namespace MacishType::Windows {

namespace {

// For an engine of the user's whose folder went while no host was running
// to see it. A built-in engine's settings stay, as the native engine's do.
void ForgetEnginesWithoutFolders() {
    for (const std::wstring &id : EngineIdsInSettings()) {
        std::optional<JsEngineRef> engine = ParseJsEngineId(id);
        if (engine && engine->layer == EngineLayer::User &&
            EngineFolderGone(EngineLayer::User, engine->folder)) {
            ForgetEngineSettings(id);
        }
    }
}

} // namespace

EngineReloads::EngineReloads(EventLoop *loop, EngineCatalog *engines,
                             const SettingsSnapshot *settings, Hooks hooks)
    : _loop(loop), _engines(engines), _settings(settings),
      _hooks(std::move(hooks)) {}

void EngineReloads::Start() {
    _requests = ReadReloadRequests().value_or(ReloadRequests());
    ForgetEnginesWithoutFolders();
    Rediscover();
}

void EngineReloads::Rediscover() {
    for (const std::string &id : std::exchange(_stale, {})) {
        _hooks.staleCleared(id);
    }
    _engines->LoadJsEngines(*_settings);
}

void EngineReloads::FolderChanged(const std::wstring &folder,
                                  EngineFolderChange change,
                                  const std::set<std::string> &paths) {
    InputEngine *engine = _engines->FindJsEngine(EngineLayer::User, folder);
    FolderChangeFacts facts = Facts(engine, change);
    std::string what;
    std::string file;
    if (engine == nullptr) {
        facts.manifestChanged =
            change == EngineFolderChange::Files &&
            PathAmong(EngineManifestPath(EngineLayer::User, folder), paths)
                .has_value();
    } else if (change == EngineFolderChange::Everything) {
        what = "anything in its folder may have changed";
        facts.readChanged = true;
        facts.folderPresent = EngineFolderPresent(EngineLayer::User, folder);
    } else if (change == EngineFolderChange::Files) {
        if (std::optional<std::string> trigger =
                _engines->ReloadTrigger(*engine, paths)) {
            what = *trigger + " changed";
            file = *trigger;
            facts.readChanged = true;
        }
    }
    CarryOut(folder, engine, facts, what, file);
}

void EngineReloads::FetchRecovered(const std::wstring &folder,
                                   const std::string &path) {
    // A recovery does not wait for the folder to settle, as the watcher's
    // changes do. A folder gone for a moment would read as removed, its
    // settings forgotten; anything else caught midway, such as a manifest
    // being replaced, fails this reload only, and the change that completes
    // it reloads again.
    if (!EngineFolderPresent(EngineLayer::User, folder)) {
        return;
    }
    InputEngine *engine = _engines->FindJsEngine(EngineLayer::User, folder);
    FolderChangeFacts facts = Facts(engine, EngineFolderChange::Files);
    facts.readChanged = true;
    CarryOut(folder, engine, facts, path + " now resolves", path);
}

FolderChangeFacts EngineReloads::Facts(const InputEngine *engine,
                                       EngineFolderChange change) const {
    FolderChangeFacts facts{
        .change = change,
        .automatic = _settings->autoReloadOnEngineModified,
        .known = engine != nullptr,
    };
    if (engine != nullptr) {
        facts.tried = engine->LoadStatus().state !=
                      EngineLoadStatus::State::NotTried;
        facts.hasRuntime = _engines->HasRuntime(*engine);
        facts.inUse = _hooks.inUse(*engine);
    }
    return facts;
}

void EngineReloads::CarryOut(const std::wstring &folder,
                             const InputEngine *engine,
                             const FolderChangeFacts &facts,
                             const std::string &what,
                             const std::string &file) {
    switch (DecideFolderChange(facts)) {
    case ReloadVerdict::Ignore:
        return;
    case ReloadVerdict::IgnoreUntried:
        MACISHTYPE_DEBUG() << engine->Id()
                           << ": ignoring changes, automatic reloads are off";
        return;
    case ReloadVerdict::IgnoreUnread:
        MACISHTYPE_DEBUG() << engine->Id()
                           << ": ignoring changes to files it never read";
        return;
    case ReloadVerdict::Defer:
        MACISHTYPE_INFO() << engine->Id() << ": " << what
                          << (facts.automatic
                                  ? "; reloading once no session uses it"
                                  : "; stale until a reload request");
        if (_stale.insert(engine->Id()).second) {
            _hooks.statesChanged();
        }
        if (!file.empty()) {
            _hooks.edited(engine->Id(), engine->Name(), file,
                          !facts.automatic);
        }
        return;
    case ReloadVerdict::Reload: {
        if (!what.empty()) {
            MACISHTYPE_INFO() << engine->Id() << ": " << what;
        }
        EngineRefresh refresh = Reload(EngineLayer::User, folder, false);
        // A reload that failed or dropped the engine says so itself.
        if (!file.empty() &&
            refresh.change == EngineRefresh::Change::Replaced) {
            _hooks.edited(refresh.id, refresh.name, file, false);
        }
        return;
    }
    }
}

void EngineReloads::Rescan() {
    bool complete = false;
    std::vector<std::wstring> folders =
        EngineFolderNames(EngineLayer::User, &complete);
    for (const std::wstring &folder :
         _engines->EngineFolders(EngineLayer::User)) {
        if (std::none_of(folders.begin(), folders.end(),
                         [&folder](const std::wstring &present) {
                             return SameIgnoringCase(present, folder);
                         })) {
            FolderChanged(folder,
                          complete ? EngineFolderChange::Folder
                                   : EngineFolderChange::Everything,
                          {});
        }
    }
    for (const std::wstring &folder : folders) {
        FolderChanged(folder, EngineFolderChange::Everything, {});
    }
}

void EngineReloads::SessionLeft() {
    if (!_stale.empty()) {
        _pendingPass = _loop->PostDeferred([this] { ReloadPending(); });
    }
}

void EngineReloads::ReloadPending() {
    // This pass covers any one still due.
    _pendingPass = {};
    // A copy, as each reload takes its engine off. Only the user's engines
    // go stale, so by id is discovery order.
    for (const std::string &id : std::set<std::string>(_stale)) {
        std::wstring wideId = Widen(id);
        std::optional<JsEngineRef> stale = ParseJsEngineId(wideId);
        InputEngine *engine =
            stale ? _engines->FindJsEngine(stale->layer, stale->folder)
                  : nullptr;
        if (engine != nullptr && !Waits(*engine)) {
            Reload(stale->layer, stale->folder, false);
        }
    }
}

void EngineReloads::AutomaticTurnedOn() {
    for (const std::wstring &folder :
         _engines->UntriedEngines(EngineLayer::User)) {
        Reload(EngineLayer::User, folder, false);
    }
    ReloadPending();
}

void EngineReloads::ServeRequests() {
    std::optional<ReloadRequests> requests = ReadReloadRequests();
    if (!requests) {
        return;
    }
    bool changed = false;
    for (const auto &[name, counter] : *requests) {
        uint64_t &served = _requests[name];
        if (served == counter) {
            continue;
        }
        served = counter;
        if (std::optional<JsEngineRef> engine = ParseJsEngineId(name)) {
            Reload(engine->layer, engine->folder, true);
        } else {
            MACISHTYPE_INFO() << Narrow(name) << " names no JS engine";
        }
        changed = true;
    }
    if (changed) {
        // The counters are part of the engineStates reply, so the watchers
        // hear even when every state reads the same.
        _hooks.statesChanged();
    }
}

void EngineReloads::ReloadStale(const std::string &id) {
    if (!_stale.contains(id)) {
        MACISHTYPE_INFO() << id << " no longer waits for a reload";
        return;
    }
    std::wstring wideId = Widen(id);
    if (std::optional<JsEngineRef> engine = ParseJsEngineId(wideId)) {
        Reload(engine->layer, engine->folder, true);
    }
}

EngineRefresh EngineReloads::Reload(EngineLayer layer,
                                    std::wstring_view folder,
                                    bool loadTried) {
    bool wasStale = false;
    if (InputEngine *engine = _engines->FindJsEngine(layer, folder)) {
        MACISHTYPE_INFO() << engine->Id() << ": reloading";
        wasStale = _stale.erase(engine->Id()) > 0;
        _hooks.endSessions(*engine);
    }
    EngineRefresh refresh =
        _engines->RefreshJsEngine(layer, folder, loadTried, *_settings);
    if (refresh.rotationChanged) {
        _hooks.rotationChanged();
    }
    _hooks.folderRead();
    // The engine refreshed is the one found above, by the same folder.
    if (wasStale) {
        _hooks.staleCleared(refresh.id);
    }
    _hooks.refreshed(refresh);
    return refresh;
}

bool EngineReloads::Stale(const InputEngine &engine) const {
    return _stale.contains(engine.Id());
}

bool EngineReloads::Waits(const InputEngine &engine) const {
    return ReloadWaits(_engines->HasRuntime(engine), _hooks.inUse(engine),
                       _settings->autoReloadOnEngineModified);
}

} // namespace MacishType::Windows
