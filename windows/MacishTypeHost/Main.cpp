// MacishTypeHost: the per-user backend. Owns the engines and every
// session's state, and serves the TIP over the per-user pipe. Runs as a
// console process during development (Ctrl+C to quit).

#include <windows.h>

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>

#include "MacishType/AssociatedDictionary.h"
#include "MacishType/Intl.h"

#include "../Common/CrtReports.h"
#include "../Common/EtwLogSink.h"
#include "../Common/JsonReader.h"
#include "../Common/JsonWriter.h"
#include "../Common/Log.h"
#include "../Common/PipeProtocol.h"
#include "../Common/StringConvert.h"
#include "../Common/VersionStamp.h"
#include "AlertSound.h"
#include "CandidateWindow.h"
#include "DataTablePath.h"
#include "EngineCatalog.h"
#include "EngineSession.h"
#include "EngineWatcher.h"
#include "EventLoop.h"
#include "Flyouts/ContextMenuFlyout.h"
#include "Flyouts/FlyoutStrings.h"
#include "Flyouts/SwitcherFlyout.h"
#include "HostLocale.h"
#include "HostStrings.h"
#include "IcuProbe.h"
#include "JavaScriptEngine/EngineDiscovery.h"
#include "JavaScriptEngine/JsHostEventLoop.h"
#include "JavaScriptEngine/JsHostServices.h"
#include "MonitorDpi.h"
#include "PipeServer.h"
#include "SettingsStore.h"
#include "SettingsWatcher.h"
#include "UIThread.h"

namespace {

using namespace MacishType::Windows;

std::string KeyReplyJson(const EngineSession::KeyReply &reply) {
    std::string json;
    json.reserve(256);
    json += R"({"handled":)";
    json += reply.handled ? "true" : "false";
    json += R"(,"render":)";
    AppendRenderOpsJson(json, reply.render);
    json += "}";
    return json;
}

std::string RenderReplyJson(const std::vector<RenderOp> &render,
                            bool sessionEnded = false) {
    std::string json = R"({"ok":true,)";
    if (sessionEnded) {
        json += R"("sessionEnded":true,)";
    }
    json += R"("render":)";
    AppendRenderOpsJson(json, render);
    json += "}";
    return json;
}

// One session per TIP context; the pipe serializes requests onto the
// loop thread. Only the context that activated last drives the engine
// and the window, the rest keep their state and wait.
struct Client {
    uint32_t context = 0;
    HWND callbackHwnd = nullptr;
    DWORD pid = 0;
    // The engine this context was last on.
    std::string engineId;
    // Render ops produced outside a keyEvent call stack (mouse paths, or a
    // session the host ended). Declared first: the session's sink writes
    // into it.
    std::vector<RenderOp> pendingRender;
    // The doorbell due once the loop turn is over (RingDoorbell); declared
    // before the session for the same reason.
    EventLoop::Handle doorbell;
    std::unique_ptr<EngineSession> session;
    // The connection that last served this client — its TIP thread holds
    // one at a time — and when. The peer closing that connection takes
    // the client with it; the cap evicts by lastUsed.
    uint64_t connection = 0;
    ULONGLONG lastUsed = 0;
};

// Contexts the host keeps at most; only reached when every death signal
// failed for a process (one the host could not open a handle to).
constexpr size_t c_MaxClients = 64;

struct BackendState;
void ReapProcess(BackendState &state, DWORD pid);
void ForgetAllClients(BackendState &state);
void RefreshSettings(BackendState &state);
void EngineStatesChanged(BackendState &state);
void ReloadEngine(BackendState &state, std::wstring_view folder,
                  bool loadTried);
void ReloadStaleEngines(BackendState &state);
void EngineFolderChanged(BackendState &state, const std::wstring &folder,
                         EngineWatcher::Change change,
                         const std::set<std::string> &paths);
void EngineFetchRecovered(BackendState &state, const std::wstring &folder,
                          const std::string &path);
void RescanEngineFolders(BackendState &state);
void OnSwitcherEvent(BackendState &state, SwitcherEvent kind, int index);
void OnContextMenuEvent(BackendState &state, ContextMenuEvent kind,
                        const std::string &id);

// Heap-held for RegisterWaitForSingleObject; freed on the loop thread once
// the wait is unregistered.
struct WatchContext {
    EventLoop *loop;
    BackendState *state;
    DWORD pid;
};

// Thread-pool thread: copy out and marshal, nothing else — the context is
// freed after UnregisterWaitEx has waited for this to return.
void CALLBACK ProcessExited(void *parameter, BOOLEAN) {
    auto *context = static_cast<WatchContext *>(parameter);
    EventLoop *loop = context->loop;
    BackendState *state = context->state;
    DWORD pid = context->pid;
    loop->Post([state, pid]() { ReapProcess(*state, pid); });
}

struct BackendState {
    explicit BackendState(EventLoop *eventLoop)
        : loop(eventLoop), window(eventLoop, &uiThread),
          switcher(eventLoop, &uiThread,
                   [this](SwitcherEvent kind, int index) {
                       OnSwitcherEvent(*this, kind, index);
                   }),
          contextMenu(eventLoop, &uiThread,
                      [this](ContextMenuEvent kind, const std::string &id) {
                          OnContextMenuEvent(*this, kind, id);
                      }),
          instance(FreshInstance()) {}
    ~BackendState() {
        // Sessions go while the engines, the ICU cache, and the
        // dictionaries they point at are still alive, and no process wait
        // may fire into a dead state.
        ForgetAllClients(*this);
    }

    EventLoop *loop;
    AlertSound alertSound{loop};
    // Declared before the window: reverse destruction keeps the UI thread
    // alive to run the window's posted teardown.
    UIThread uiThread;
    CandidateWindow window;
    SwitcherFlyout switcher;
    ContextMenuFlyout contextMenu;
    std::map<uint32_t, Client> clients;
    Client *active = nullptr;
    // The TIP that opened the switcher or the menu, and the flyout it
    // opened, which is where its keys go; only one is up at a time. Its
    // events ring this doorbell rather than the active client's: opening a
    // flyout ended that client's session, so there is no active client by
    // the time the flyout has anything to say.
    struct MenuOwner {
        uint32_t context = 0;
        HWND callbackHwnd = nullptr;
        uint64_t connection = 0;
        Flyout *flyout = nullptr;
    };
    std::optional<MenuOwner> menuOwner;
    // Flyout events waiting for pullMenu, as JSON objects, by the callback
    // window of the TIP they were raised for: a TIP that lost its flyout to
    // another one still has its closed event to pull, and must not take the
    // other's. The window, unlike the context id, survives a host restart
    // and an activation, and no two TIPs share one.
    std::map<HWND, std::vector<std::string>> pendingMenuEvents;
    // The windows to ring for them once the loop turn is over.
    std::set<HWND> menuRings;
    EventLoop::Handle menuRing;
    // Context ids start at random, so one an earlier host issued is
    // unlikely to name a context of this host; 0 stays "none".
    uint32_t nextContext = FreshInstance();
    // Names this host process to the TIPs: a context id issued by an
    // earlier host must not pass for one of ours after a restart.
    uint32_t instance;
    // One death watch per client process, shared by its contexts. A
    // client evicted from the pipe pool that then exits produces no
    // disconnect, so the pipe alone cannot report it; the process handle
    // can, and is immune to pid reuse.
    struct ProcessWatch {
        HANDLE process = nullptr;
        HANDLE wait = nullptr;
        WatchContext *context = nullptr;
        int clients = 0;
    };
    std::map<DWORD, ProcessWatch> processes;
    // ICU handles for grapheme segmentation, shared by every session on
    // the loop thread.
    MacishType::IntlCache intl;
    // Per-language dictionary handles: the refcounted store drops the
    // parse when the last handle goes, so holding them here keeps one
    // parsed copy per language alive across session rebuilds and engine
    // switches.
    std::map<std::string, MacishType::AssociatedDictionary::Handle>
        associatedDictionaries;
    // Windows that asked to hear when the engine states change, by the
    // process that owns each: one per process, and the owner tells a window
    // that went from another that took its handle. Declared before the
    // engines, whose status changes ring them.
    std::map<DWORD, HWND> statesWatchers;
    EventLoop::Handle statesRing;
    JsHostEventLoop jsHostLoop{loop};
    // Declared after the ICU cache and the dictionaries the hosts point at,
    // so they are destroyed first.
    EngineCatalog engines{
        &jsHostLoop, &intl, [this] { EngineStatesChanged(*this); },
        [this](const std::wstring &folder, const std::string &path) {
            EngineFetchRecovered(*this, folder, path);
        }};
    // The reload counters served, which engineStates reports.
    ReloadRequests reloadRequests;
    uint32_t renderIdCounter = 0;
    // The snapshot last applied, which engines loaded later take theirs from.
    SettingsSnapshot settings;
    // The pass over the stale engines, due once a session ends.
    EventLoop::Handle staleReload;
    // After everything a folder change reaches.
    EngineWatcher engineWatcher{
        loop,
        [this](const std::wstring &folder, EngineWatcher::Change change,
               const std::set<std::string> &paths) {
            EngineFolderChanged(*this, folder, change, paths);
        },
        [this](const std::wstring &folder,
               const std::set<std::string> &paths) {
            if (InputEngine *engine = engines.FindJsEngineInFolder(folder)) {
                engines.HandleStorageChanges(*engine, paths);
            }
        },
        [this] { RescanEngineFolders(*this); }};
    // Last, so it is gone before anything a settings change reaches.
    SettingsWatcher settingsWatcher{loop, [this] { RefreshSettings(*this); }};

    static uint32_t FreshInstance() {
        uint32_t value = std::random_device{}();
        return value != 0 ? value : 1;
    }

    uint32_t IssueContext() {
        uint32_t issued = nextContext++;
        if (nextContext == 0) {
            nextContext = 1;
        }
        return issued;
    }

    Client *Find(uint32_t context) {
        auto found = clients.find(context);
        return found != clients.end() ? &found->second : nullptr;
    }

    void WatchProcess(DWORD pid) {
        auto found = processes.find(pid);
        if (found != processes.end()) {
            ++found->second.clients;
            return;
        }
        HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (process == nullptr) {
            // Elevated or protected: its contexts rely on the cap.
            MACISHTYPE_INFO() << "cannot watch pid " << pid << ", error "
                              << GetLastError();
            return;
        }
        auto *context = new WatchContext{loop, this, pid};
        HANDLE wait = nullptr;
        if (!RegisterWaitForSingleObject(&wait, process, ProcessExited,
                                         context, INFINITE,
                                         WT_EXECUTEONLYONCE)) {
            MACISHTYPE_ERROR() << "cannot wait on pid " << pid << ", error "
                               << GetLastError();
            CloseHandle(process);
            delete context;
            return;
        }
        processes.try_emplace(pid, ProcessWatch{process, wait, context, 1});
    }

    void UnwatchProcess(DWORD pid) {
        auto found = processes.find(pid);
        if (found == processes.end() || --found->second.clients > 0) {
            return;
        }
        // Blocks until a callback in flight has returned, so the context
        // is not freed under it.
        UnregisterWaitEx(found->second.wait, INVALID_HANDLE_VALUE);
        CloseHandle(found->second.process);
        delete found->second.context;
        processes.erase(found);
    }

    const MacishType::AssociatedDictionary::Handle &
    AssociatedDictionaryFor(const std::string &language) {
        auto found = associatedDictionaries.find(language);
        if (found == associatedDictionaries.end()) {
            // Without ICU every lookup is empty, so skip the whole table.
            found = associatedDictionaries
                        .emplace(language,
                                 intl.icuUsable()
                                     ? MacishType::AssociatedDictionary::acquire(
                                           DataTablePath("AssociatedDictionary",
                                                         language))
                                     : MacishType::AssociatedDictionary::Handle())
                        .first;
        }
        return found->second;
    }
};

// Rings the client's TIP to pull once the loop turn is over, and only if
// there is still something to pull then: queued ops, or the news that its
// session ended. Ops a reply took along in the meantime ring nothing, and
// a turn's rings come as one.
void RingDoorbell(BackendState &state, Client &client) {
    client.doorbell = state.loop->PostDeferred([&client] {
        if (client.callbackHwnd != nullptr &&
            (!client.pendingRender.empty() || !client.session)) {
            PostMessageW(client.callbackHwnd, DoorbellMessage(), 0, 0);
        }
    });
}

// Queues ops for the client's TIP and rings it to pull them.
void QueueRender(BackendState &state, Client &client,
                 std::vector<RenderOp> ops) {
    for (RenderOp &op : ops) {
        client.pendingRender.push_back(std::move(op));
    }
    RingDoorbell(state, client);
}

std::vector<RenderOp> TakePendingRender(Client *client) {
    return client != nullptr ? std::exchange(client->pendingRender, {})
                             : std::vector<RenderOp>();
}

// Builds (or rebuilds) the client's session on `engine`; the caller
// activates it when the client is the active one.
void BuildSession(BackendState &state, Client &client, InputEngine *engine) {
    client.session = std::make_unique<EngineSession>(
        engine, &state.window, state.loop, &state.intl, &state.alertSound,
        [&state, &client](std::vector<RenderOp> ops) {
            QueueRender(state, client, std::move(ops));
        },
        [&state]() { return ++state.renderIdCounter; });
}

// Whether `client`'s session runs on `engine` with an instance the engine
// constructed.
bool SessionReady(const Client &client, const InputEngine &engine) {
    return client.session && client.session->Engine() == &engine &&
           client.session->HasInstance();
}

// A stale engine the session that just ended used may reload, on a later
// turn: the caller may still hold the engine.
void ReloadStaleEnginesLater(BackendState &state) {
    if (!state.engines.StaleEngines().empty()) {
        state.staleReload =
            state.loop->PostDeferred([&state] { ReloadStaleEngines(state); });
    }
}

// Ends the active client's session; no client is active after.
void DeactivateActive(BackendState &state) {
    if (state.active == nullptr) {
        return;
    }
    if (state.active->session) {
        state.active->session->Deactivate();
    }
    state.active = nullptr;
    ReloadStaleEnginesLater(state);
}

// Starts a fresh session on `client`: whoever was active is deactivated
// first (an activate of the active client itself restarts it).
void ActivateClient(BackendState &state, Client &client) {
    DeactivateActive(state);
    state.active = &client;
    InputEngine *engine = client.session->Engine();
    client.session->Activate(
        engine->AssociatedModeEnabled()
            ? &state.AssociatedDictionaryFor(engine->IntendedLanguage())
            : nullptr,
        state.settings.associatedModeSelectionKeys);
}

// The active client's composition ends, its closing ops queued for the TIP.
void TerminateIfActive(BackendState &state, Client &client) {
    if (state.active == &client) {
        client.session->Terminate();
        state.active = nullptr;
        ReloadStaleEnginesLater(state);
    }
}

// Ends the client's session, if it has one, and hands back every op its TIP
// still has to apply: whatever was queued for it, then the ops that
// finalize the composition (a commit of the staged prefix, or an end). They
// ride the reply, so they land before the TIP lets go of the context. Only
// the active client composes; another client's composition is long gone.
std::vector<RenderOp> EndClientSession(BackendState &state, Client &client) {
    if (client.session) {
        TerminateIfActive(state, client);
        client.session->Deactivate();
    }
    return std::exchange(client.pendingRender, {});
}

// Takes the client off its engine, for when the engine leaves. The doorbell
// brings its TIP to pull the closing ops and learn the session ended, so it
// activates again onto an engine still there.
void DropClientSession(BackendState &state, Client &client) {
    TerminateIfActive(state, client);
    client.session.reset();
    RingDoorbell(state, client);
}

// The text that survives the app ending the composition: what the queue
// still meant to commit, then the staged prefix. The app's own ending
// supersedes the queued ops.
std::string FocusOutStaged(Client &client) {
    std::string staged;
    for (const RenderOp &op : client.pendingRender) {
        if (op.kind == RenderOp::Kind::Commit) {
            staged += op.text;
        }
    }
    client.pendingRender.clear();
    if (client.session) {
        staged += client.session->FocusOut();
    }
    return staged;
}

// Returns the iterator after the erased client.
std::map<uint32_t, Client>::iterator
ForgetClient(BackendState &state, std::map<uint32_t, Client>::iterator it) {
    Client &client = it->second;
    if (state.active == &client) {
        DeactivateActive(state);
    }
    DWORD pid = client.pid;
    auto next = state.clients.erase(it);
    state.UnwatchProcess(pid);
    return next;
}

template <typename Predicate>
int DropClientsIf(BackendState &state, Predicate predicate) {
    int dropped = 0;
    for (auto it = state.clients.begin(); it != state.clients.end();) {
        if (predicate(it->second)) {
            it = ForgetClient(state, it);
            ++dropped;
        } else {
            ++it;
        }
    }
    return dropped;
}

// Takes the matching clients off their engines (DropClientSession); done
// before an engine goes, since ending a session runs the engine's hooks.
template <typename Predicate>
void DropSessionsIf(BackendState &state, Predicate predicate) {
    for (auto &entry : state.clients) {
        Client &client = entry.second;
        if (client.session && predicate(*client.session->Engine())) {
            DropClientSession(state, client);
        }
    }
}

void ForgetAllClients(BackendState &state) {
    DropClientsIf(state, [](const Client &) { return true; });
}

void ReapProcess(BackendState &state, DWORD pid) {
    int dropped = DropClientsIf(
        state, [pid](const Client &client) { return client.pid == pid; });
    if (dropped > 0) {
        MACISHTYPE_INFO() << "pid " << pid << " exited, dropped " << dropped
                          << " context(s)";
    }
}

// `keep` is the client the request just took the active role from.
void EvictIdleClient(BackendState &state, const Client *keep) {
    auto victim = state.clients.end();
    for (auto it = state.clients.begin(); it != state.clients.end(); ++it) {
        if (&it->second == keep) {
            continue;
        }
        if (victim == state.clients.end() ||
            it->second.lastUsed < victim->second.lastUsed) {
            victim = it;
        }
    }
    if (victim != state.clients.end()) {
        MACISHTYPE_NOTICE() << "context cap reached, dropping context "
                            << victim->first << " (pid "
                            << victim->second.pid << ")";
        ForgetClient(state, victim);
    }
}

void Touch(Client &client, uint64_t connection) {
    client.connection = connection;
    client.lastUsed = GetTickCount64();
}

void AppendEngineStateJson(std::string &json, const InputEngine *engine) {
    json += R"("engine":")";
    AppendJsonEscaped(json, engine->Id());
    json += R"(","label":")";
    AppendJsonEscaped(json, engine->Label());
    json += R"(","name":")";
    AppendJsonEscaped(json, engine->Name());
    json += '"';
}

// The engine a request names, else the one the client was on, else where a
// context the host has not seen starts; null when every engine is off.
InputEngine *EngineFor(const BackendState &state, const Client *client,
                       const std::string &requested) {
    if (InputEngine *engine = state.engines.FindInRotation(requested)) {
        return engine;
    }
    if (client != nullptr) {
        if (InputEngine *engine =
                state.engines.FindInRotation(client->engineId)) {
            return engine;
        }
    }
    return state.engines.LastUsed();
}

// Puts the client, if there is one, on `engine`, which new contexts then
// start on too.
void UseEngine(BackendState &state, Client *client, const InputEngine &engine) {
    if (client != nullptr) {
        client->engineId = engine.Id();
    }
    state.engines.Use(engine);
}

// Moves the client onto `engine` and echoes the result. rebuilt says
// whether the host had a session for the context and rebuilt it; render
// finalizes the previous session's composition.
std::string SwitchReply(BackendState &state, Client *client,
                        InputEngine *engine) {
    std::vector<RenderOp> render;
    bool rebuilt = client != nullptr && client->session != nullptr;
    UseEngine(state, client, *engine);
    std::string json = R"({"ok":true,"rebuilt":)";
    json += rebuilt ? "true" : "false";
    if (client != nullptr) {
        bool wasActive = state.active == client;
        render = EndClientSession(state, *client);
        if (rebuilt) {
            BuildSession(state, *client, engine);
            if (wasActive) {
                ActivateClient(state, *client);
            }
        }
    }
    json += ',';
    AppendEngineStateJson(json, engine);
    json += R"(,"render":)";
    AppendRenderOpsJson(json, render);
    json += "}";
    return json;
}

// For the current owner, who has to be there to hear it and have a window
// to ring: no other TIP may pull its events. Queues whose TIP is gone, its
// window with it, are dropped on the way. The doorbell comes once the loop
// turn is over, and only for events still waiting then.
void QueueMenuEvent(BackendState &state, std::string event) {
    if (!state.menuOwner || state.menuOwner->callbackHwnd == nullptr) {
        return;
    }
    std::erase_if(state.pendingMenuEvents,
                  [](const auto &entry) { return !IsWindow(entry.first); });
    HWND owner = state.menuOwner->callbackHwnd;
    state.pendingMenuEvents[owner].push_back(std::move(event));
    state.menuRings.insert(owner);
    state.menuRing = state.loop->PostDeferred([&state] {
        for (HWND window : std::exchange(state.menuRings, {})) {
            if (state.pendingMenuEvents.contains(window)) {
                PostMessageW(window, DoorbellMessage(), c_MenuDoorbell, 0);
            }
        }
    });
}

// The owner hears its flyout is gone and stops being the owner.
void ReleaseMenuOwner(BackendState &state) {
    QueueMenuEvent(state, R"({"event":"closed"})");
    state.menuOwner.reset();
}

// Takes the owner's flyout down; a dismissed flyout's own close never comes
// back. The owner hears about it here unless it is the one asking, or is
// gone.
void CloseMenu(BackendState &state, bool notifyOwner) {
    if (!state.menuOwner) {
        return;
    }
    Flyout *flyout = state.menuOwner->flyout;
    if (notifyOwner) {
        ReleaseMenuOwner(state);
    } else {
        state.menuOwner.reset();
    }
    flyout->Dismiss();
}

// The switcher's rows stand for the old rotation, and a session on an
// engine that left it ends.
void RotationChanged(BackendState &state) {
    if (state.menuOwner && state.menuOwner->flyout == &state.switcher) {
        CloseMenu(state, true);
    }
    DropSessionsIf(state, [&state](const InputEngine &engine) {
        return !state.engines.InRotation(&engine);
    });
}

// Parses the follow-up table of every engine with associated mode on, the
// engines turned off included, so that turning an engine or its associated
// mode on does not stall the next activate.
void PreloadAssociatedDictionaries(BackendState &state) {
    for (InputEngine *engine : state.engines.All()) {
        if (engine->AssociatedModeEnabled()) {
            state.AssociatedDictionaryFor(engine->IntendedLanguage());
        }
    }
}

// Applies a snapshot and keeps it to compare the next one against.
void ApplySettings(BackendState &state, SettingsSnapshot settings) {
    bool autoReloadTurnedOn = settings.autoReloadOnEngineModified &&
                              !state.settings.autoReloadOnEngineModified;
    state.alertSound.SetEnabled(settings.engineAlertSounds);
    if (state.engines.ApplySettings(settings)) {
        RotationChanged(state);
    }
    state.settings = std::move(settings);
    // What the engines missed while automatic reloads were off: a stale
    // engine reloads as it would have, and one never tried reads its folder
    // again.
    if (autoReloadTurnedOn) {
        for (const std::wstring &folder : state.engines.UntriedEngines()) {
            ReloadEngine(state, folder, false);
        }
        ReloadStaleEngines(state);
    }
}

// Whether a session is typing on `engine`: only the active one composes.
bool InUse(const BackendState &state, const InputEngine &engine) {
    return state.active != nullptr && SessionReady(*state.active, engine);
}

// Whether a reload of `engine` waits, the engine stale meanwhile: for the
// session typing on it to end, or, with automatic reloads off, for a
// request. Only an engine whose module loaded has a runtime to keep.
bool ReloadWaits(const BackendState &state, const InputEngine &engine) {
    return state.engines.HasRuntime(engine) &&
           (!state.settings.autoReloadOnEngineModified || InUse(state, engine));
}

// Reads engine folder `folder` again, ending the sessions on its engine
// first (their TIPs activate again onto what replaced it); loads what
// replaces it at once when `loadTried` and it had been tried. Runs from a
// posted task, never inside a call into the engine.
void ReloadEngine(BackendState &state, std::wstring_view folder,
                  bool loadTried) {
    if (InputEngine *engine = state.engines.FindJsEngineInFolder(folder)) {
        MACISHTYPE_INFO() << engine->Id() << ": reloading";
        DropSessionsIf(state, [engine](const InputEngine &candidate) {
            return &candidate == engine;
        });
    }
    if (state.engines.RefreshJsEngine(folder, loadTried, state.settings)) {
        RotationChanged(state);
    }
    // A new manifest may turn associated mode on.
    PreloadAssociatedDictionaries(state);
}

// Reloads each stale engine whose reload no longer waits.
void ReloadStaleEngines(BackendState &state) {
    // This pass covers any one still due.
    state.staleReload = {};
    for (const std::wstring &folder : state.engines.StaleEngines()) {
        InputEngine *engine = state.engines.FindJsEngineInFolder(folder);
        if (engine != nullptr && !ReloadWaits(state, *engine)) {
            ReloadEngine(state, folder, false);
        }
    }
}

// The watcher saw engine folder `folder` change. A folder that came or went
// is read again at once. A change in it reloads the engine when the change
// matters to the engine; a loaded engine goes stale instead while a session
// types on it, or while automatic reloads are off. With them off, an engine
// never tried is left alone, as it reads its manifest again when it loads,
// unless its folder is gone: all a link's watch reports when its target
// goes is that anything may have changed.
void EngineFolderChanged(BackendState &state, const std::wstring &folder,
                         EngineWatcher::Change change,
                         const std::set<std::string> &paths) {
    InputEngine *engine = state.engines.FindJsEngineInFolder(folder);
    // Only its manifest decides whether a folder no engine has is taken in.
    if (engine == nullptr && change == EngineWatcher::Change::Files &&
        !PathAmong(EngineManifestPath(folder), paths)) {
        return;
    }
    if (engine != nullptr && change != EngineWatcher::Change::Folder) {
        bool automatic = state.settings.autoReloadOnEngineModified;
        EngineLoadStatus::State loadState = engine->LoadStatus().state;
        if (!automatic && loadState == EngineLoadStatus::State::NotTried &&
            (change == EngineWatcher::Change::Files ||
             EngineFolderPresent(folder))) {
            MACISHTYPE_DEBUG() << engine->Id()
                               << ": ignoring changes, automatic reloads "
                                  "are off";
            return;
        }
        std::string what;
        if (change == EngineWatcher::Change::Everything) {
            what = "anything in its folder may have changed";
        } else if (std::optional<std::string> trigger =
                       state.engines.ReloadTrigger(*engine, paths)) {
            what = *trigger + " changed";
        } else {
            MACISHTYPE_DEBUG() << engine->Id()
                               << ": ignoring changes to files it never read";
            return;
        }
        if (ReloadWaits(state, *engine)) {
            MACISHTYPE_INFO() << engine->Id() << ": " << what
                              << (automatic
                                      ? "; reloading once no session uses it"
                                      : "; stale until a reload request");
            state.engines.MarkStale(*engine);
            return;
        }
        MACISHTYPE_INFO() << engine->Id() << ": " << what;
    }
    ReloadEngine(state, folder, false);
}

// Fetches that failed for the engine in folder `folder` resolve now, `path`
// the first of them (JavaScriptEngine's `fetchRecovered`): what the engine
// reads changed.
void EngineFetchRecovered(BackendState &state, const std::wstring &folder,
                          const std::string &path) {
    // A recovery does not wait for the folder to settle, as the watcher's
    // changes do. A folder gone for a moment would read as removed; anything
    // else caught midway, such as a manifest being replaced, fails this
    // reload only, and the change that completes it reloads again.
    if (!EngineFolderPresent(folder)) {
        return;
    }
    InputEngine *engine = state.engines.FindJsEngineInFolder(folder);
    if (engine == nullptr) {
        return;
    }
    std::string what = path + " now resolves";
    if (ReloadWaits(state, *engine)) {
        MACISHTYPE_INFO() << engine->Id() << ": " << what
                          << (state.settings.autoReloadOnEngineModified
                                  ? "; reloading once no session uses it"
                                  : "; stale until a reload request");
        state.engines.MarkStale(*engine);
        return;
    }
    MACISHTYPE_INFO() << engine->Id() << ": " << what;
    ReloadEngine(state, folder, false);
}

// The watch on the engine folders lost track of what changed: every engine
// whose folder is gone goes, and every folder there is read as if
// everything in it changed. So is the folder of an engine a failed listing
// leaves out, which may still be there.
void RescanEngineFolders(BackendState &state) {
    bool complete = false;
    std::vector<std::wstring> folders = EngineFolderNames(&complete);
    for (const std::wstring &folder : state.engines.JsEngineFolders()) {
        if (std::none_of(folders.begin(), folders.end(),
                         [&folder](const std::wstring &present) {
                             return SameIgnoringCase(present, folder);
                         })) {
            EngineFolderChanged(state, folder,
                                complete ? EngineWatcher::Change::Folder
                                         : EngineWatcher::Change::Everything,
                                {});
        }
    }
    for (const std::wstring &folder : folders) {
        EngineFolderChanged(state, folder, EngineWatcher::Change::Everything,
                            {});
    }
}

// Reloads each engine whose counter moved since the host last served it. A
// counter the read missed (the app writing while it listed, or deleting it)
// keeps the value served, so it cannot come back as a change.
void ServeReloadRequests(BackendState &state) {
    std::optional<ReloadRequests> requests = ReadReloadRequests();
    if (!requests) {
        return;
    }
    bool changed = false;
    for (const auto &[name, counter] : *requests) {
        uint64_t &served = state.reloadRequests[name];
        if (served == counter) {
            continue;
        }
        served = counter;
        if (std::optional<std::wstring_view> folder =
                JsEngineFolderName(name)) {
            ReloadEngine(state, *folder, true);
        } else {
            MACISHTYPE_INFO() << Narrow(name) << " names no JS engine";
        }
        changed = true;
    }
    if (!changed) {
        return;
    }
    // The counters are part of the engineStates reply, so the watchers hear
    // even when every state reads the same.
    EngineStatesChanged(state);
}

void RefreshSettings(BackendState &state) {
    std::optional<SettingsSnapshot> settings = ReadSettingsSnapshot();
    if (settings && *settings != state.settings) {
        MACISHTYPE_INFO() << "settings changed";
        ApplySettings(state, std::move(*settings));
        PreloadAssociatedDictionaries(state);
    }
    ServeReloadRequests(state);
}

// The process that owns `window`; 0 once the window is gone.
DWORD WindowProcess(HWND window) {
    DWORD pid = 0;
    return GetWindowThreadProcessId(window, &pid) != 0 ? pid : 0;
}

// Drops the watchers whose window is gone, or now belongs to another
// process that took its handle.
void PruneStatesWatchers(BackendState &state) {
    std::erase_if(state.statesWatchers, [](const auto &watcher) {
        return WindowProcess(watcher.second) != watcher.first;
    });
}

void WatchEngineStates(BackendState &state, DWORD pid, HWND window) {
    PruneStatesWatchers(state);
    if (state.statesWatchers.insert_or_assign(pid, window).second) {
        MACISHTYPE_INFO() << "engine states watched by pid " << pid;
    }
}

// Rings once the loop turn ends, so a burst of changes (every engine
// rediscovered) reaches each watcher once. A post that fails (a hung
// window's full queue) keeps the watcher.
void EngineStatesChanged(BackendState &state) {
    if (state.statesWatchers.empty()) {
        return;
    }
    state.statesRing = state.loop->PostDeferred([&state] {
        PruneStatesWatchers(state);
        for (const auto &[pid, window] : state.statesWatchers) {
            PostMessageW(window, EngineStatesMessage(), 0, 0);
        }
    });
}

// Keep the engineStates reply within one message; the log has each reason
// whole. Only a stray writer adds requests past their share.
constexpr size_t c_ReportedRequestsBudget = c_MaxMessageBytes / 4;
constexpr size_t c_MaxReportedErrorBytes = 2048;
constexpr size_t c_ReportedErrorsBudget = c_MaxMessageBytes / 2;

// `text` cut to at most `limit` bytes without splitting a character.
std::string_view Utf8Prefix(std::string_view text, size_t limit) {
    if (text.size() <= limit) {
        return text;
    }
    size_t end = limit;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
        --end;
    }
    return text.substr(0, end);
}

std::string EngineStatesReplyJson(const EngineCatalog &engines,
                                  const ReloadRequests &requests) {
    std::string json = R"({"ok":true,"requests":{)";
    for (const auto &[name, counter] : requests) {
        size_t before = json.size();
        if (json.back() != '{') {
            json += ',';
        }
        json += '"';
        AppendJsonEscaped(json, Narrow(name));
        json += "\":";
        json += std::to_string(counter);
        if (json.size() > c_ReportedRequestsBudget) {
            json.resize(before);
            break;
        }
    }
    json += R"(},"engines":[)";
    for (const InputEngine *engine : engines.All()) {
        EngineLoadStatus status = engine->LoadStatus();
        if (status.state == EngineLoadStatus::State::NotTried) {
            continue;
        }
        if (json.back() != '[') {
            json += ',';
        }
        json += R"({"id":")";
        AppendJsonEscaped(json, engine->Id());
        if (status.state == EngineLoadStatus::State::Loaded) {
            json += engines.Stale(*engine) ? R"(","state":"stale"})"
                                           : R"(","state":"loaded"})";
            continue;
        }
        json += R"(","state":"failed")";
        size_t withoutError = json.size();
        json += R"(,"error":")";
        AppendJsonEscaped(json,
                          Utf8Prefix(status.error, c_MaxReportedErrorBytes));
        json += '"';
        if (status.error.empty() || json.size() > c_ReportedErrorsBudget) {
            json.resize(withoutError);
        }
        json += '}';
    }
    json += "]}";
    return json;
}

// The caller becomes the owner of `flyout`. One already up belongs to an
// earlier show, and its owner learns it lost the panel first; the other
// flyout goes down, while the same one takes the new content in place.
void TakeMenu(BackendState &state, Flyout &flyout, HWND callback,
              uint32_t context, uint64_t connection) {
    if (state.menuOwner) {
        Flyout *previous = state.menuOwner->flyout;
        ReleaseMenuOwner(state);
        if (previous != &flyout) {
            previous->Dismiss();
        }
    }
    state.menuOwner =
        BackendState::MenuOwner{context, callback, connection, &flyout};
}

// A TIP that lost its flyout to another one goes on forwarding keys and
// dismissals until it pulls its closed event; none of that may reach the new
// owner's flyout.
bool FromMenuOwner(const BackendState &state, HWND callback) {
    return state.menuOwner && callback != nullptr &&
           state.menuOwner->callbackHwnd == callback;
}

void OnSwitcherEvent(BackendState &state, SwitcherEvent kind, int index) {
    if (!state.menuOwner) {
        return;
    }
    switch (kind) {
    case SwitcherEvent::Picked: {
        // Row 0 is the TIP's own alphanumeric entry; the engines follow in
        // rotation order.
        if (index == 0) {
            QueueMenuEvent(state,
                           R"({"event":"picked","alphanumeric":true})");
            break;
        }
        const std::vector<InputEngine *> &rotation = state.engines.Rotation();
        if (index < 1 || static_cast<size_t>(index) > rotation.size()) {
            break;
        }
        std::string json = R"({"event":"picked","engine":")";
        AppendJsonEscaped(json, rotation[static_cast<size_t>(index) - 1]->Id());
        json += R"("})";
        QueueMenuEvent(state, std::move(json));
        break;
    }
    case SwitcherEvent::Closed:
        ReleaseMenuOwner(state);
        break;
    }
}

void OnContextMenuEvent(BackendState &state, ContextMenuEvent kind,
                        const std::string &id) {
    if (!state.menuOwner) {
        return;
    }
    switch (kind) {
    case ContextMenuEvent::Picked:
        // The rows are not wired to anything yet; each id's action goes here.
        MACISHTYPE_DEBUG() << "context menu picked " << id;
        break;
    case ContextMenuEvent::Closed:
        ReleaseMenuOwner(state);
        break;
    }
}

// The same string source the stock switcher draws its language lines from.
std::wstring LocaleDisplayName(const wchar_t *locale) {
    wchar_t name[128] = L"";
    int length = GetLocaleInfoEx(locale, LOCALE_SLOCALIZEDDISPLAYNAME, name,
                                 ARRAYSIZE(name));
    if (length <= 1) {
        return locale;
    }
    return std::wstring(name, static_cast<size_t>(length) - 1);
}

std::optional<FlyoutKey> FlyoutKeyFor(std::string_view key) {
    static constexpr std::pair<std::string_view, FlyoutKey> c_Keys[] = {
        {"up", FlyoutKey::Up},
        {"down", FlyoutKey::Down},
        {"left", FlyoutKey::Left},
        {"right", FlyoutKey::Right},
        {"tab", FlyoutKey::Tab},
        {"enter", FlyoutKey::Enter},
        {"escape", FlyoutKey::Escape},
        {"chordNext", FlyoutKey::ChordNext},
        {"chordReleased", FlyoutKey::ChordReleased},
    };
    for (const auto &[name, value] : c_Keys) {
        if (name == key) {
            return value;
        }
    }
    return std::nullopt;
}

// Opens the switcher for the caller: the alphanumeric entry it owns first,
// then every engine, with the caller's position marked. As the chord's HUD
// it leaves the session alone and starts one entry down, the chord that
// raised it being the first step.
std::string ShowSwitcherReply(BackendState &state, Client *client,
                              const JsonValue &request, HWND callback,
                              uint32_t context, uint64_t connection) {
    TakeMenu(state, state.switcher, callback, context, connection);
    bool hud = request.BoolField("hud");
    std::vector<RenderOp> render;
    if (!hud && client != nullptr) {
        render = EndClientSession(state, *client);
    }
    std::vector<SwitcherEntry> entries;
    // Alphanumeric types Latin through the US layout, so its line is en-US.
    entries.push_back({Widen(request.StringField("alphanumericLabel")),
                       LocaleDisplayName(L"en-US"),
                       Widen(request.StringField("alphanumericText"))});
    std::wstring language = LocaleDisplayName(c_HostLocale);
    const InputEngine *current =
        request.BoolField("active")
            ? nullptr
            : EngineFor(state, client, request.StringField("engine"));
    int selected = 0;
    for (const InputEngine *engine : state.engines.Rotation()) {
        if (engine == current) {
            selected = static_cast<int>(entries.size());
        }
        entries.push_back(
            {Widen(engine->Label()), language, Widen(engine->Name())});
    }
    if (hud) {
        selected = (selected + 1) % static_cast<int>(entries.size());
    }
    state.switcher.Show({
        .entries = std::move(entries),
        .selected = selected,
        .chordHint = request.BoolField("chord"),
        .anchor = POINT{request.IntField("x"), request.IntField("y")},
        .themeMode = state.window.ThemeOverride(),
        .hud = hud,
    });
    return RenderReplyJson(render);
}

// Opens the input method's menu for the caller, ending its session on the
// way in as the switcher does; the ops finalizing the composition ride the
// reply. Its rows are not wired to anything yet.
std::string ShowContextMenuReply(BackendState &state, Client *client,
                                 const JsonValue &request, HWND callback,
                                 uint32_t context, uint64_t connection) {
    TakeMenu(state, state.contextMenu, callback, context, connection);
    std::vector<RenderOp> render;
    if (client != nullptr) {
        render = EndClientSession(state, *client);
    }
    using Kind = ContextMenuItemKind;
    std::vector<ContextMenuItem> items = {
        {Kind::Toggle, "fullwidthInput", LoadHostString(IDS_MENU_FULLWIDTH)},
        {Kind::Toggle, "outputToSimplified",
         LoadHostString(IDS_MENU_SIMPLIFIED)},
        {Kind::Action, "reverseLookup",
         LoadHostString(IDS_MENU_FIND_INPUT_CODE)},
        {Kind::Separator},
        {Kind::Action, "settings", LoadHostString(IDS_MENU_SETTINGS)},
        {Kind::Action, "about", LoadHostString(IDS_MENU_ABOUT)},
    };
    // Centered on the button it came from, along whichever way the taskbar
    // runs. The tray reports the button with its origin in pixels but its
    // size in DIPs, so the size is scaled back by the monitor's DPI; a
    // rectangle that still misses the click is not trusted, and the click
    // itself stands in.
    POINT anchor = {request.IntField("x"), request.IntField("y")};
    RECT area = ParseAnchorRect(request);
    auto dpi = static_cast<int>(
        DpiForMonitor(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST)));
    RECT button = {area.left, area.top,
                   area.left + MulDiv(area.right - area.left, dpi, 96),
                   area.top + MulDiv(area.bottom - area.top, dpi, 96)};
    if (button.right > button.left && PtInRect(&button, anchor)) {
        anchor = {button.left + (button.right - button.left) / 2,
                  button.top + (button.bottom - button.top) / 2};
    }
    state.contextMenu.Show({
        .items = std::move(items),
        .anchor = anchor,
        .themeMode = state.window.ThemeOverride(),
    });
    return RenderReplyJson(render);
}

std::string Dispatch(BackendState &state, const std::string &request,
                     uint64_t connection, DWORD clientPid, bool sandboxed) {
    JsonValue parsed;
    if (!ParseJson(request, &parsed) || !parsed.IsObject()) {
        return R"({"ok":false,"error":"bad-json"})";
    }
    const std::string &method = parsed.StringField("method");
    // Every per-session method names its context; 0 = none issued yet.
    uint32_t context = parsed.Uint32Field("context");
    Client *client = state.Find(context);
    // A context answers only to the process it was issued to, and a
    // callback window has to be the caller's own: either is how one
    // application would reach into another's typing.
    if (client != nullptr && client->pid != clientPid) {
        MACISHTYPE_NOTICE() << "pid " << clientPid << " named context "
                            << context << " of pid " << client->pid;
        client = nullptr;
        context = 0;
    }
    HWND callback = HwndFromWire(parsed.Uint32Field("callback"));
    if (callback != nullptr && WindowProcess(callback) != clientPid) {
        MACISHTYPE_NOTICE() << "pid " << clientPid
                            << " named a callback window it does not own";
        return R"({"ok":false,"error":"denied"})";
    }
    if (client != nullptr) {
        Touch(*client, connection);
    }

    if (method == "hello") {
        if (parsed.IntField("protocol") != c_ProtocolVersion) {
            return R"({"ok":false,"error":"protocol-mismatch"})";
        }
        MACISHTYPE_INFO() << "hello from " << parsed.StringField("exe")
                          << " pid " << clientPid;
        return std::string(R"({"ok":true,"version":")") + VersionFull() +
               R"(","instance":)" + std::to_string(state.instance) + "}";
    }
    if (method == "activate") {
        // The session this one replaces ends first, so a stale engine it
        // leaves reloads, automatic reloads on, before this one picks its
        // engine, and an engine hands a new instance its latest settings
        // only while none of its sessions is running.
        const Client *previous = state.active;
        DeactivateActive(state);
        ReloadStaleEngines(state);
        // The TIP carries its thread's engine choice as it does the mode;
        // the client's id is the resolved mirror.
        InputEngine *engine =
            EngineFor(state, client, parsed.StringField("engine"));
        if (engine == nullptr) {
            // Every engine is turned off: the thread types alphanumeric.
            std::string json = R"({"ok":false,"error":"no-engine","render":)";
            AppendRenderOpsJson(json, TakePendingRender(client));
            json += "}";
            return json;
        }
        if (client == nullptr) {
            // A context this host never issued belongs to a previous
            // host; the TIP gets a fresh one either way.
            if (context != 0) {
                MACISHTYPE_INFO() << "activate names unknown context "
                                  << context << "; issuing a new one";
            }
            if (state.clients.size() >= c_MaxClients) {
                EvictIdleClient(state, previous);
            }
            uint32_t issued = state.IssueContext();
            client = &state.clients[issued];
            client->context = issued;
            client->pid = clientPid;
            state.WatchProcess(client->pid);
            Touch(*client, connection);
        }
        client->callbackHwnd = callback;
        // Queued for the previous session; what this one renders on its way
        // in follows through the doorbell.
        std::vector<RenderOp> queued = TakePendingRender(client);
        UseEngine(state, client, *engine);
        // A session whose instance failed to construct tries again.
        if (!SessionReady(*client, *engine)) {
            BuildSession(state, *client, engine);
        }
        ActivateClient(state, *client);
        std::string json = R"({"ok":true,"context":)" +
                           std::to_string(client->context) + ',';
        AppendEngineStateJson(json, engine);
        json += R"(,"render":)";
        AppendRenderOpsJson(json, queued);
        json += "}";
        return json;
    }
    if (method == "showSwitcher") {
        return ShowSwitcherReply(state, client, parsed, callback, context,
                                 connection);
    }
    if (method == "showContextMenu") {
        return ShowContextMenuReply(state, client, parsed, callback, context,
                                    connection);
    }
    if (method == "menuKey") {
        std::optional<FlyoutKey> key =
            FlyoutKeyFor(parsed.StringField("key"));
        if (!key) {
            return R"({"ok":false,"error":"unknown-key"})";
        }
        if (FromMenuOwner(state, callback)) {
            state.menuOwner->flyout->Key(*key);
        }
        return R"({"ok":true})";
    }
    if (method == "pullMenu") {
        std::string json = R"({"ok":true,"events":[)";
        auto pending = state.pendingMenuEvents.find(callback);
        if (pending != state.pendingMenuEvents.end()) {
            for (size_t i = 0; i < pending->second.size(); ++i) {
                if (i > 0) {
                    json += ',';
                }
                json += pending->second[i];
            }
            state.pendingMenuEvents.erase(pending);
        }
        json += "]}";
        return json;
    }
    if (method == "dismissMenu") {
        if (FromMenuOwner(state, callback)) {
            CloseMenu(state, false);
        }
        return R"({"ok":true})";
    }
    if (method == "menuSelect") {
        InputEngine *engine =
            state.engines.FindInRotation(parsed.StringField("engine"));
        if (engine == nullptr) {
            return R"({"ok":false,"error":"unknown-engine"})";
        }
        return SwitchReply(state, client, engine);
    }
    if (method == "deactivate") {
        std::vector<RenderOp> render;
        if (client != nullptr) {
            render = EndClientSession(state, *client);
            if (parsed.BoolField("release")) {
                ForgetClient(state, state.clients.find(context));
            }
        }
        return RenderReplyJson(render);
    }
    if (method == "keyEvent") {
        if (client == nullptr || client != state.active || !client->session) {
            return R"({"handled":false,"inactive":true,"render":[]})";
        }
        const JsonValue *eventValue = parsed.Field("event");
        if (eventValue == nullptr || !eventValue->IsObject()) {
            return R"({"handled":false,"render":[]})";
        }
        EngineSession::KeyReply reply =
            client->session->HandleKey(ParseWebKeyEvent(*eventValue));
        // Undelivered mouse ops ride the next reply the TIP will apply;
        // an unhandled reply is discarded by the TIP, so those keep
        // waiting for the doorbell's pullRender instead.
        if (reply.handled && !client->pendingRender.empty()) {
            reply.render.insert(
                reply.render.begin(),
                std::make_move_iterator(client->pendingRender.begin()),
                std::make_move_iterator(client->pendingRender.end()));
            client->pendingRender.clear();
        }
        return KeyReplyJson(reply);
    }
    if (method == "candidates") {
        // It names no context: only the active one's process may move the
        // window.
        if (state.active == nullptr || state.active->pid != clientPid) {
            return R"({"ok":true})";
        }
        uint32_t renderId = parsed.Uint32Field("renderId");
        if (parsed.BoolField("visible")) {
            state.window.ShowAt(renderId, ParseAnchorRect(parsed),
                                ParseCompositionExtent(parsed));
        } else {
            state.window.HideAt(renderId);
        }
        return R"({"ok":true})";
    }
    if (method == "pullRender") {
        return RenderReplyJson(TakePendingRender(client),
                               client != nullptr && !client->session);
    }
    if (method == "focusOut") {
        std::string json = R"({"ok":true,"staged":")";
        if (client != nullptr) {
            AppendJsonEscaped(json, FocusOutStaged(*client));
        }
        json += R"("})";
        return json;
    }
    // Past the TIP's verbs, none is a sandbox's to call: the states'
    // reasons can carry local paths, and a reload ends every application's
    // composition.
    if (sandboxed) {
        return R"({"ok":false,"error":"denied"})";
    }
    if (method == "engineStates") {
        if (callback != nullptr) {
            WatchEngineStates(state, clientPid, callback);
        }
        return EngineStatesReplyJson(state.engines, state.reloadRequests);
    }
    if (method == "reload") {
        CloseMenu(state, true);
        DropSessionsIf(state, [](const InputEngine &) { return true; });
        state.engines.LoadJsEngines(state.settings);
        PreloadAssociatedDictionaries(state);
        return R"({"ok":true})";
    }
    return R"({"ok":false,"error":"unknown-method"})";
}

} // namespace

int wmain() {
    InstallEtwLogSink();
    RouteCrtReportsToLog();
    InstallJsHostServices();

    MACISHTYPE_INFO() << "MacishTypeHost " << VersionFull()
                      << " starting";

    EventLoop loop;
    BackendState state(&loop);

    // Also warms the segmenter, so the first keystroke pays no ICU data
    // load.
    if (ProbeIcu(state.intl)) {
        MACISHTYPE_INFO() << "grapheme segmenter ready";
    } else {
        MACISHTYPE_NOTICE() << "system ICU unavailable; character indices "
                               "degrade to code points";
    }
    // Watched before anything is read, so a change landing in between still
    // counts.
    if (!state.settingsWatcher.Start()) {
        MACISHTYPE_NOTICE() << "settings changes apply after a restart";
    }
    if (!state.engineWatcher.Start()) {
        MACISHTYPE_NOTICE() << "engine folder changes apply after a reload "
                               "request or a restart";
    }
    // The requests made so far are served by the discovery that follows. A
    // read that fails leaves none served: the next one then reloads every
    // engine with a counter, a reload too many rather than one reported
    // done that never ran.
    state.reloadRequests = ReadReloadRequests().value_or(ReloadRequests());
    state.engines.LoadJsEngines(state.settings);
    if (std::optional<SettingsSnapshot> settings = ReadSettingsSnapshot()) {
        ApplySettings(state, std::move(*settings));
    }
    PipeServer server(
        &loop,
        [&](const std::string &request, uint64_t connection, DWORD clientPid,
            bool sandboxed) {
            return Dispatch(state, request, connection, clientPid, sandboxed);
        },
        [&state](uint64_t connection, bool evictedByHost) {
            // An eviction is this host's doing: the client is alive and
            // reconnects on its next call. The peer closing means its TIP
            // thread is gone (one connection per thread), and with it
            // every context it served — the window included, when that
            // thread was the one typing.
            if (evictedByHost) {
                return;
            }
            // The flyout's owner went with its thread; nobody is left to
            // pull the closed event.
            if (state.menuOwner) {
                Client *owner = state.Find(state.menuOwner->context);
                if (state.menuOwner->connection == connection ||
                    (owner != nullptr && owner->connection == connection)) {
                    CloseMenu(state, false);
                }
            }
            int dropped =
                DropClientsIf(state, [connection](const Client &client) {
                    return client.connection == connection;
                });
            if (dropped > 0) {
                MACISHTYPE_INFO() << "connection " << connection
                                  << " closed, dropped " << dropped
                                  << " context(s)";
            }
        });
    if (!server.Start()) {
        return 1;
    }
    std::string engineIds;
    for (InputEngine *engine : state.engines.Rotation()) {
        engineIds += engineIds.empty() ? "" : " ";
        engineIds += engine->Id();
    }
    MACISHTYPE_INFO() << "pipe server up, engines: " << engineIds;

    // The follow-up tables are parsed here, off every user-visible path;
    // left to the first activate they stall that thread's focus change.
    // The pipe is already listening, so a TIP that just spawned this host
    // finds it in time and only its handshake waits for the parse.
    PreloadAssociatedDictionaries(state);
    // The host runs until it is terminated: a Windows-subsystem process has
    // no console to stop it from, and nothing asks it to wind down.
    for (;;) {
        loop.RunOnce(std::chrono::hours(1));
    }
}
