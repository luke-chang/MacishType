// MacishTypeHost: the per-user backend. Owns the engines and every
// session's state, and serves the TIP over the per-user pipe. Runs as a
// console process during development (Ctrl+C to quit).

#include <winrt/base.h>

#include <windows.h>

#include <algorithm>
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
#include "../Common/HostLocale.h"
#include "../Common/JsonReader.h"
#include "../Common/JsonWriter.h"
#include "../Common/Log.h"
#include "../Common/ModulePath.h"
#include "../Common/PipeProtocol.h"
#include "../Common/StringConvert.h"
#include "../Common/VersionStamp.h"
#include "../MacishTypeUI/Platform/MonitorDpi.h"
#include "../MacishTypeUI/Platform/ResourceStrings.h"
#include "AlertSound.h"
#include "AppLauncher.h"
#include "CandidateWindow.h"
#include "ContextMenuRows.h"
#include "DataTablePath.h"
#include "EngineCatalog.h"
#include "EngineNotices.h"
#include "EngineReloads.h"
#include "EngineSession.h"
#include "EngineWatcher.h"
#include "EventLoop.h"
#include "Flyouts/ContextMenuFlyout.h"
#include "Flyouts/FlyoutStrings.h"
#include "Flyouts/SwitcherFlyout.h"
#include "FontCoverage.h"
#include "FullwidthStore.h"
#include "IcuProbe.h"
#include "JavaScriptEngine/JsHostEventLoop.h"
#include "JavaScriptEngine/JsHostServices.h"
#include "LookupService.h"
#include "PipeServer.h"
#include "SettingsStore.h"
#include "SettingsWatcher.h"
#include "SimplifiedOutput.h"
#include "StartupGate.h"
#include "UIThread.h"
#include "WindowWatchers.h"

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
bool InUse(const BackendState &state, const InputEngine &engine);
bool HasSession(const BackendState &state, const InputEngine &engine,
                const std::set<DWORD> &besides);
void DropEngineSessions(BackendState &state, const InputEngine &engine);
void RotationChanged(BackendState &state);
void PreloadAssociatedDictionaries(BackendState &state);
void EngineLoadStatusChanged(BackendState &state, const InputEngine &engine);
void EngineRefreshed(BackendState &state, const EngineRefresh &refresh);
void EnableFromNotice(BackendState &state, const std::string &id);
void OpenFromNotice(BackendState &state, const std::string &id);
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
    // The engine the open context menu acts on: its settings row opens the
    // engine's page, its full-width and Simplified output rows turn the
    // engine's choices over, its Find Input Code row opens that window on
    // the engine, and the engine's own rows turn its items over.
    // Empty when the caller was alphanumeric or no engine is turned on.
    std::string contextMenuEngine;
    bool contextMenuAlphanumeric = false;
    // Whether the full-width and Simplified output rows showed checked, and
    // the engine's own items as they showed: a pick sets the value the other
    // way, whatever the engine wrote while the menu was up.
    bool contextMenuFullwidth = false;
    bool contextMenuSimplified = false;
    std::vector<EngineMenuItem> contextMenuItems;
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
    // One death watch per client process, shared by its contexts and its
    // lookups. A client evicted from the pipe pool that then exits produces
    // no disconnect, so the pipe alone cannot report it; the process handle
    // can, and is immune to pid reuse.
    struct ProcessWatch {
        HANDLE process = nullptr;
        HANDLE wait = nullptr;
        WatchContext *context = nullptr;
        int holds = 0;
    };
    std::map<DWORD, ProcessWatch> processes;
    // Client processes already logged as running a TIP of another build.
    // Never pruned: only processes that loaded the TIP before it was
    // replaced qualify, replacing it ends this host too, and a pid reused
    // later belongs to a process that loads the current TIP.
    std::set<DWORD> mismatchedPids;
    // ICU handles for grapheme segmentation, shared by every session on
    // the loop thread.
    MacishType::IntlCache intl;
    // Per-language dictionary handles: the refcounted store drops the
    // parse when the last handle goes, so holding them here keeps one
    // parsed copy per language alive across session rebuilds and engine
    // switches.
    std::map<std::string, MacishType::AssociatedDictionary::Handle>
        associatedDictionaries;
    // Who asked to hear when the engine states change. Declared before the
    // engines, whose status changes ring them.
    WindowWatchers statesWatchers{loop, EngineStatesMessage()};
    // Declared before the engines, which read it as they load.
    FontCoverage fontCoverage{
        loop, [this](const FontCoverageSnapshot &scan, bool bitmapChanged) {
            // The window first: a fontcoveragechange listener may publish
            // candidates that need the new fonts.
            window.SetFontSupplement(scan.supplement);
            if (bitmapChanged) {
                NotifyFontCoverageChanged();
            }
        }};
    JsHostEventLoop jsHostLoop{loop};
    // Declared before the engines, which read and write them.
    FullwidthStore fullwidth;
    SimplifiedOutput simplified{intl};
    // Declared after the ICU cache and the dictionaries the hosts point at,
    // so they are destroyed first.
    EngineCatalog engines{
        &jsHostLoop, &intl, &fullwidth, &simplified,
        [this] { statesWatchers.Ring(); },
        [this](const std::wstring &folder, const std::filesystem::path &root) {
            engineWatcher.WatchBuiltInStorage(folder, root);
        },
        [this](const std::wstring &folder, const std::string &path) {
            reloads.FetchRecovered(folder, path);
        },
        [this](const InputEngine &engine) {
            EngineLoadStatusChanged(*this, engine);
        }};
    uint32_t renderIdCounter = 0;
    // The snapshot last applied, which engines loaded later take theirs from.
    SettingsSnapshot settings;
    EngineNotices notices{
        loop, &settings,
        EngineNotices::Hooks{
            .enable =
                [this](const std::string &id) { EnableFromNotice(*this, id); },
            .reload =
                [this](const std::string &id) { reloads.ReloadStale(id); },
            .open =
                [this](const std::string &id) { OpenFromNotice(*this, id); },
        }};
    // After the engines it holds, so it lets go of them first.
    LookupService lookups{
        loop, &engines, &intl,
        LookupService::Hooks{
            .hasSession =
                [this](const InputEngine &engine,
                       const std::set<DWORD> &besides) {
                    return HasSession(*this, engine, besides);
                },
            .watchProcess = [this](DWORD pid) { WatchProcess(pid); },
            .unwatchProcess = [this](DWORD pid) { UnwatchProcess(pid); },
            // One left stale waits no longer, with nothing loaded to keep.
            .unloaded = [this] { reloads.SessionLeft(); },
        }};
    EngineReloads reloads{
        loop, &engines, &settings,
        EngineReloads::Hooks{
            .inUse =
                [this](const InputEngine &engine) {
                    return InUse(*this, engine);
                },
            .endSessions =
                [this](const InputEngine &engine) {
                    // First, while it can tell whose sessions there were.
                    lookups.EngineGoes(engine);
                    DropEngineSessions(*this, engine);
                },
            .rotationChanged = [this] { RotationChanged(*this); },
            .folderRead = [this] { PreloadAssociatedDictionaries(*this); },
            .statesChanged = [this] { statesWatchers.Ring(); },
            .refreshed =
                [this](const EngineRefresh &refresh) {
                    EngineRefreshed(*this, refresh);
                },
            .edited =
                [this](const std::string &id, const std::string &name,
                       const std::string &file, bool waits) {
                    notices.Updated(id, name, file, waits);
                },
            .staleCleared =
                [this](const std::string &id) { notices.StaleCleared(id); },
        }};
    // After everything a folder change reaches.
    EngineWatcher engineWatcher{
        loop,
        [this](const std::wstring &folder, EngineFolderChange change,
               const std::set<std::string> &paths) {
            reloads.FolderChanged(folder, change, paths);
        },
        [this](EngineLayer layer, const std::wstring &folder,
               const std::set<std::string> &paths) {
            if (InputEngine *engine = engines.FindJsEngine(layer, folder)) {
                engines.HandleStorageChanges(*engine, paths);
            }
        },
        [this] { reloads.Rescan(); }};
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
            ++found->second.holds;
            return;
        }
        HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (process == nullptr) {
            // Elevated or protected: its contexts rely on the cap, its
            // lookups on its window.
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
        if (found == processes.end() || --found->second.holds > 0) {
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
                                           AssociatedDictionaryPath(language))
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
        &state.simplified,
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

// Whether `engine` types for `client`, and so whether the modes it offers
// work: a session of its own on the engine that holds an instance does; any
// other is built anew (InputEngine::WouldType).
bool EngineWorksFor(const Client *client, const InputEngine &engine) {
    return (client != nullptr && SessionReady(*client, engine)) ||
           engine.WouldType();
}

bool FullwidthAvailableFor(const Client *client, const InputEngine &engine) {
    return engine.FullwidthInput() && EngineWorksFor(client, engine);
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
    state.reloads.SessionLeft();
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
        state.settings.associatedModeSelectionKeys,
        state.settings.Engine(Widen(engine->Id())).candidateWindowFontSize);
}

// The active client's composition ends, its closing ops queued for the TIP.
void TerminateIfActive(BackendState &state, Client &client) {
    if (state.active == &client) {
        client.session->Terminate();
        state.active = nullptr;
        state.reloads.SessionLeft();
    }
}

// Ends the client's session; the ops that finalize the composition (a
// commit of the staged prefix, or an end) are queued for its TIP. Only the
// active client composes; another client's composition is long gone.
void EndSession(BackendState &state, Client &client) {
    TerminateIfActive(state, client);
    client.session->Deactivate();
}

// Ends the client's session, if it has one, and hands back every op its TIP
// still has to apply: whatever was queued for it, then the closing ones.
// They ride the reply, so they land before the TIP lets go of the context.
std::vector<RenderOp> EndClientSession(BackendState &state, Client &client) {
    if (client.session) {
        EndSession(state, client);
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

void DropEngineSessions(BackendState &state, const InputEngine &engine) {
    DropSessionsIf(state, [&engine](const InputEngine &candidate) {
        return &candidate == &engine;
    });
}

void ForgetAllClients(BackendState &state) {
    DropClientsIf(state, [](const Client &) { return true; });
}

void ReapProcess(BackendState &state, DWORD pid) {
    int dropped = DropClientsIf(
        state, [pid](const Client &client) { return client.pid == pid; });
    // After its sessions, one of which would keep an engine it looked up.
    state.lookups.ProcessExited(pid);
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

// The engine a request names, else the one the client was on, else where a
// context the host has not seen starts; null when no engine is turned on.
// A TIP sharing its input mode across applications (shared) runs the engine
// last used whatever it names.
InputEngine *EngineFor(const BackendState &state, const Client *client,
                       const JsonValue &request) {
    if (request.BoolField("shared")) {
        return state.engines.LastUsed();
    }
    if (InputEngine *engine =
            state.engines.FindInRotation(request.StringField("engine"))) {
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

// Moves the client onto `engine`, which the user picked, so new contexts
// start on it too, and echoes the result. rebuilt says whether the host had
// a session for the context and has it on the engine now; kept, that the
// session ran the engine already and stays as it was, its composition
// included. render finalizes the previous session's composition.
std::string SwitchReply(BackendState &state, Client *client,
                        InputEngine *engine) {
    std::vector<RenderOp> render;
    bool rebuilt = client != nullptr && client->session != nullptr;
    bool kept = client != nullptr && SessionReady(*client, *engine);
    state.engines.Use(*engine);
    std::string json = R"({"ok":true,"rebuilt":)";
    json += rebuilt ? "true" : "false";
    if (kept) {
        json += R"(,"kept":true)";
    }
    if (client != nullptr && !kept) {
        client->engineId = engine->Id();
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
    AppendEngineStateJson(json, engine, FullwidthAvailableFor(client, *engine));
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
    if (autoReloadTurnedOn) {
        state.reloads.AutomaticTurnedOn();
    }
    state.notices.SettingsApplied();
    state.lookups.NotifyCallers();
}

void EngineLoadStatusChanged(BackendState &state, const InputEngine &engine) {
    if (engine.LoadStatus().state == EngineLoadStatus::State::Failed) {
        state.notices.LoadFailed(engine.Id(), engine.Name());
    } else {
        state.notices.Loaded(engine.Id());
    }
}

void EngineRefreshed(BackendState &state, const EngineRefresh &refresh) {
    using Change = EngineRefresh::Change;
    state.lookups.EngineRefreshed(refresh.id);
    state.lookups.NotifyCallers();
    switch (refresh.change) {
    case Change::Added:
        state.notices.Added(refresh.id, refresh.name);
        break;
    case Change::FolderGone:
    case Change::OtherLanguage:
        state.notices.Removed(refresh.id, refresh.name,
                              refresh.change == Change::OtherLanguage);
        break;
    // A failure is heard from the engine's status.
    case Change::None:
    case Change::Replaced:
    case Change::Failed:
        break;
    }
}

// The engine of the user's that id `id` names, if it is still listed.
const InputEngine *NoticedEngine(const BackendState &state,
                                 const std::string &id) {
    std::wstring wideId = Widen(id);
    std::optional<JsEngineRef> engine = ParseJsEngineId(wideId);
    return engine ? state.engines.FindJsEngine(engine->layer, engine->folder)
                  : nullptr;
}

// A notification's Enable. The settings watch then puts the engine in the
// rotation, as when the settings app turns it on.
void EnableFromNotice(BackendState &state, const std::string &id) {
    if (NoticedEngine(state, id) == nullptr) {
        MACISHTYPE_INFO() << id << " is gone, nothing to turn on";
        return;
    }
    std::wstring wideId = Widen(id);
    if (!state.settings.EngineEnabled(wideId) &&
        WriteEngineEnabled(wideId, true)) {
        MACISHTYPE_INFO() << id << " turned on from its notification";
    }
}

void OpenFromNotice(BackendState &state, const std::string &id) {
    OpenSettingsApp(NoticedEngine(state, id) != nullptr ? Widen(id)
                                                        : L"general");
}

// Whether a session is typing on `engine`: only the active one composes.
bool InUse(const BackendState &state, const InputEngine &engine) {
    return state.active != nullptr && SessionReady(*state.active, engine);
}

// Whether a context of a process other than `besides` has a session on
// `engine`, running or not.
bool HasSession(const BackendState &state, const InputEngine &engine,
                const std::set<DWORD> &besides) {
    return std::ranges::any_of(state.clients, [&](const auto &entry) {
        const Client &client = entry.second;
        return client.session && client.session->Engine() == &engine &&
               !besides.contains(client.pid);
    });
}

void RefreshSettings(BackendState &state) {
    state.fullwidth.Reload();
    std::optional<SettingsSnapshot> settings = ReadSettingsSnapshot();
    // It walks the same engine keys: when the snapshot cannot read them, it
    // could not either, and would only log the same errors again.
    if (settings) {
        state.simplified.Reload();
    }
    if (settings && *settings != state.settings) {
        MACISHTYPE_INFO() << "settings changed";
        ApplySettings(state, std::move(*settings));
        PreloadAssociatedDictionaries(state);
    }
    state.reloads.ServeRequests();
}

// Bound the engineStates reply, whatever the engines report; the log has
// each reason whole. Only a stray writer adds requests past their share.
constexpr size_t c_ReportedRequestsBudget = c_PipeBufferBytes / 4;
constexpr size_t c_MaxReportedErrorBytes = 2048;
constexpr size_t c_ReportedErrorsBudget = c_PipeBufferBytes / 2;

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
                                  const EngineReloads &reloads) {
    std::string json = R"({"ok":true,"requests":{)";
    for (const auto &[name, counter] : reloads.Requests()) {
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
            json += reloads.Stale(*engine) ? R"(","state":"stale"})"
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

// Neither handler needs an owner: events for one that is gone go nowhere.
void OnSwitcherEvent(BackendState &state, SwitcherEvent kind, int index) {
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
    case SwitcherEvent::SettingsChosen:
        OpenSettingsApp(L"general");
        break;
    case SwitcherEvent::Closed:
        ReleaseMenuOwner(state);
        break;
    }
}

// The user sets the `engine` toggle that `store` holds, its manifest.toggle
// `key`, from the host side; the engine hears when that changes it. Whether
// it was stored.
template <typename Store>
bool SetToggleFromHost(Store &store, InputEngine &engine, const char *key,
                       bool on) {
    bool changes = store.On(engine) != on;
    if (!store.Set(engine, on)) {
        return false;
    }
    // Last: the engine's listener may write the toggle again.
    if (changes) {
        engine.ToggleChanged(key);
    }
    return true;
}

// The menu's Find Input Code row.
constexpr char c_LookupRow[] = "lookup";

void OnContextMenuEvent(BackendState &state, ContextMenuEvent kind,
                        const std::string &id) {
    switch (kind) {
    case ContextMenuEvent::Picked:
        if (id == InputEngine::c_FullwidthToggleKey) {
            if (state.contextMenuAlphanumeric) {
                state.fullwidth.ToggleAlphanumeric();
            } else if (InputEngine *engine = state.engines.FindInRotation(
                           state.contextMenuEngine)) {
                // The engine may have left while the menu was up.
                SetToggleFromHost(state.fullwidth, *engine,
                                  InputEngine::c_FullwidthToggleKey,
                                  !state.contextMenuFullwidth);
            }
        } else if (id == InputEngine::c_OutputToSimplifiedToggleKey) {
            if (InputEngine *engine =
                    state.engines.FindInRotation(state.contextMenuEngine)) {
                SetToggleFromHost(state.simplified, *engine,
                                  InputEngine::c_OutputToSimplifiedToggleKey,
                                  !state.contextMenuSimplified);
            }
        } else if (id == c_LookupRow) {
            // The text to look up is the application's, so its TIP reads it.
            QueueMenuEvent(state, R"({"event":"lookup"})");
            state.lookups.OpenWindow(state.contextMenuEngine,
                                     state.menuOwner
                                         ? state.menuOwner->callbackHwnd
                                         : nullptr);
        } else if (id == "settings") {
            OpenSettingsApp(state.contextMenuEngine.empty()
                                ? L"general"
                                : Widen(state.contextMenuEngine));
        } else if (id == "about") {
            OpenSettingsApp(L"about");
        } else if (std::optional<std::string> key = EngineMenuKey(id)) {
            auto shown = std::ranges::find(state.contextMenuItems, *key,
                                           &EngineMenuItem::key);
            InputEngine *engine =
                state.engines.FindInRotation(state.contextMenuEngine);
            // Loaded again: a reload while the menu was up leaves the engine
            // unloaded.
            if (engine != nullptr && shown != state.contextMenuItems.end() &&
                engine->EnsureLoaded()) {
                engine->SetMenuItem(*key, !shown->on);
            }
        } else {
            MACISHTYPE_DEBUG() << "context menu picked " << id;
        }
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
// then every engine, with the caller's position marked; a caller whose
// keyboard is off gets the engines disabled. As the chord's HUD it leaves
// the session alone and starts one entry down, the chord that raised it
// being the first step.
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
    const InputEngine *current = request.BoolField("active")
                                     ? nullptr
                                     : EngineFor(state, client, request);
    bool keyboardOff = request.BoolField("keyboardOff");
    int selected = 0;
    for (const InputEngine *engine : state.engines.Rotation()) {
        if (engine == current) {
            selected = static_cast<int>(entries.size());
        }
        entries.push_back({Widen(engine->Label()), language,
                           Widen(engine->Name()), !keyboardOff});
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
// reply.
std::string ShowContextMenuReply(BackendState &state, Client *client,
                                 const JsonValue &request, HWND callback,
                                 uint32_t context, uint64_t connection) {
    TakeMenu(state, state.contextMenu, callback, context, connection);
    std::vector<RenderOp> render;
    if (client != nullptr) {
        render = EndClientSession(state, *client);
    }
    // Alphanumeric, the caller's keyboard being off included, types on no
    // engine: full-width is alphanumeric's own, shown disabled where the
    // keyboard is off, and settings opens on the general page, as it does
    // when no engine is turned on. Otherwise both act on the caller's
    // engine, as an activate would pick it, the engine's own rows and the
    // full-width, Simplified output and Find Input Code rows only where that
    // engine works.
    bool alphanumeric = request.BoolField("alphanumeric");
    state.contextMenuAlphanumeric = alphanumeric;
    InputEngine *engine =
        alphanumeric ? nullptr : EngineFor(state, client, request);
    state.contextMenuEngine = engine != nullptr ? engine->Id() : std::string();
    // Loaded here, as the first key would load it, so a load that fails
    // takes away every row that acts on the engine. The session just
    // ended, so the settings the user has changed since can reach the
    // engine for the conditions of its own rows.
    if (engine != nullptr && engine->EnsureLoaded()) {
        engine->ApplySettingsWhileIdle();
    }
    bool engineWorks = engine != nullptr && EngineWorksFor(client, *engine);
    bool fullwidthRow =
        alphanumeric ||
        (engine != nullptr && FullwidthAvailableFor(client, *engine));
    bool fullwidthEnabled = fullwidthRow && !request.BoolField("keyboardOff");
    state.contextMenuFullwidth =
        fullwidthEnabled && (alphanumeric ? state.fullwidth.AlphanumericOn()
                                          : state.fullwidth.On(*engine));
    bool simplifiedRow = engineWorks && state.simplified.Offered(*engine);
    state.contextMenuSimplified =
        simplifiedRow && state.simplified.On(*engine);
    state.contextMenuItems =
        engineWorks ? engine->MenuItems() : std::vector<EngineMenuItem>();
    using Kind = ContextMenuItemKind;
    std::vector<ContextMenuItem> items;
    AppendEngineMenuRows(items, state.contextMenuItems);
    AppendMenuSeparator(items);
    if (fullwidthRow) {
        items.push_back(
            {.kind = Kind::Toggle,
             .id = InputEngine::c_FullwidthToggleKey,
             .label = LoadResourceString(IDS_MENU_FULLWIDTH),
             .accelerator =
                 fullwidthEnabled &&
                         ReadTextServiceSettings().shiftSpaceTogglesFullwidth
                     ? LoadResourceString(IDS_MENU_FULLWIDTH_KEY)
                     : std::wstring(),
             .checked = state.contextMenuFullwidth,
             .enabled = fullwidthEnabled});
    }
    if (simplifiedRow) {
        items.push_back({.kind = Kind::Toggle,
                         .id = InputEngine::c_OutputToSimplifiedToggleKey,
                         .label = LoadResourceString(IDS_MENU_SIMPLIFIED),
                         .checked = state.contextMenuSimplified});
    }
    if (engineWorks && engine->ReverseLookup()) {
        items.push_back({Kind::Action, c_LookupRow,
                         LoadResourceString(IDS_MENU_FIND_INPUT_CODE)});
    }
    // Whatever rows the engine has stand apart from the host's.
    AppendMenuSeparator(items);
    items.push_back(
        {Kind::Action, "settings", LoadResourceString(IDS_MENU_SETTINGS)});
    items.push_back({Kind::Action, "about", LoadResourceString(IDS_MENU_ABOUT)});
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
        const std::string &exe = parsed.StringField("exe");
        MACISHTYPE_INFO() << "hello from " << exe << " pid " << clientPid;
        const std::string &tipVersion = parsed.StringField("version");
        if (tipVersion != VersionFull() &&
            state.mismatchedPids.insert(clientPid).second) {
            MACISHTYPE_NOTICE()
                << exe << " pid " << clientPid << " runs text service "
                << (tipVersion.empty() ? "of unknown version"
                                       : tipVersion.c_str())
                << ", host is " << VersionFull();
        }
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
        state.reloads.ReloadPending();
        // The TIP carries its thread's engine choice as it does the mode;
        // the client's id is the resolved mirror.
        InputEngine *engine = EngineFor(state, client, parsed);
        if (engine == nullptr) {
            // No engine is turned on: the thread types alphanumeric.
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
        // Not yet the last used engine: focus comes and goes without the
        // user typing (a window looked at, the Start menu's search).
        client->engineId = engine->Id();
        // A session whose instance failed to construct tries again.
        if (!SessionReady(*client, *engine)) {
            BuildSession(state, *client, engine);
        }
        ActivateClient(state, *client);
        std::string json = R"({"ok":true,"context":)" +
                           std::to_string(client->context) + ',';
        AppendEngineStateJson(json, engine,
                              FullwidthAvailableFor(client, *engine));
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
    if (method == "openLookup") {
        return state.lookups.SelectionRead(callback,
                                           parsed.StringField("text"))
                   ? R"({"ok":true})"
                   : R"({"ok":false,"error":"not-asked"})";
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
        constexpr char c_Inactive[] =
            R"({"handled":false,"inactive":true,"render":[]})";
        if (client == nullptr || client != state.active || !client->session) {
            return c_Inactive;
        }
        // Another application switched the shared engine while this session
        // ran (a pick made without activating, as from the taskbar). The
        // activate the TIP answers with moves it over before the key counts:
        // typed here, it would make the old engine the last used again. The
        // session ends first, as a switch ends it; that activate carries its
        // closing ops.
        if (parsed.BoolField("shared") &&
            client->session->Engine() != state.engines.LastUsed()) {
            EndSession(state, *client);
            return c_Inactive;
        }
        const JsonValue *eventValue = parsed.Field("event");
        if (eventValue == nullptr || !eventValue->IsObject()) {
            return R"({"handled":false,"render":[]})";
        }
        InputEngine &engine = *client->session->Engine();
        MacishType::WebKeyEvent event = ParseWebKeyEvent(*eventValue);
        bool togglesFullwidth =
            TogglesFullwidth(event, parsed.BoolField("shiftUsed"));
        EngineSession::KeyReply reply = client->session->HandleKey(
            event, {.on = [&] { return state.fullwidth.On(engine); },
                    .toggle = togglesFullwidth});
        // Typing in the engine makes it the last used one; a shortcut, an
        // arrow or the full-width key (its repeats included) pressed in a
        // window merely looked at does not. The key is the full-width key
        // only for an engine with the mode; another engine types it.
        if (reply.handled && !(togglesFullwidth && engine.FullwidthInput())) {
            state.engines.Use(engine);
        }
        if (reply.toggleFullwidth &&
            !SetToggleFromHost(state.fullwidth, engine,
                               InputEngine::c_FullwidthToggleKey,
                               !state.fullwidth.On(engine))) {
            // The mode stays as it was, so the press types the space it would
            // have, as in alphanumeric mode; the composition has ended
            // either way.
            RenderOp space{RenderOp::Kind::Commit};
            space.text = state.fullwidth.On(engine) ? "\xE3\x80\x80" : " ";
            reply.render.push_back(std::move(space));
        }
        // Ops queued outside a key (a mouse pick, a message running out)
        // go ahead of the key's own; the doorbell's pullRender would land
        // them after these.
        std::vector<RenderOp> queued = TakePendingRender(client);
        reply.render.insert(reply.render.begin(),
                            std::make_move_iterator(queued.begin()),
                            std::make_move_iterator(queued.end()));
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
    if (method == "toggleAlphanumericFullwidth") {
        return state.fullwidth.ToggleAlphanumeric()
                   ? R"({"ok":true})"
                   : R"({"ok":false,"error":"not-stored"})";
    }
    // Past the TIP's verbs, none is a sandbox's to call: the states'
    // reasons can carry local paths, and a reload ends every application's
    // composition.
    if (sandboxed) {
        return R"({"ok":false,"error":"denied"})";
    }
    if (method == "engineStates") {
        if (callback != nullptr) {
            if (state.statesWatchers.Add(clientPid, callback)) {
                MACISHTYPE_INFO()
                    << "engine states watched by pid " << clientPid;
            }
        }
        return EngineStatesReplyJson(state.engines, state.reloads);
    }
    if (method == "lookupEngines" || method == "lookup") {
        // A caller is told through its window, and let go of with it.
        if (callback == nullptr) {
            return R"({"ok":false,"error":"no-callback"})";
        }
        if (method == "lookupEngines") {
            return state.lookups.EnginesReply(clientPid, callback);
        }
        return state.lookups.LookupReply(
            clientPid, callback, parsed.StringField("engine"),
            parsed.StringField("text"), parsed.Uint32Field("from"));
    }
    if (method == "reload") {
        CloseMenu(state, true);
        DropSessionsIf(state, [](const InputEngine &) { return true; });
        state.lookups.AllEnginesGo();
        state.reloads.Rediscover();
        PreloadAssociatedDictionaries(state);
        return R"({"ok":true})";
    }
    return R"({"ok":false,"error":"unknown-method"})";
}

} // namespace

int wmain(int argc, wchar_t **argv) {
    // A process holds its working directory open, and the host outlives
    // whoever started it: an inherited one would keep that folder from being
    // renamed or removed.
    SetCurrentDirectoryW(ModuleDirectory().c_str());
    InstallEtwLogSink();
    RouteCrtReportsToLog();
    if (!ShouldServe(argc, argv)) {
        return 0;
    }
    // For the notifications. The loop never pumps messages, which the
    // multithreaded apartment does not need.
    winrt::init_apartment();
    InstallJsHostServices();

    MACISHTYPE_INFO() << "MacishTypeHost " << VersionFull()
                      << " starting";

    EventLoop loop;
    BackendState state(&loop);
    ConnectFontCoverage(state.fontCoverage);
    state.fontCoverage.Start();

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
    state.reloads.Start();
    // Settings that cannot be read leave the defaults in effect, applied as
    // such.
    ApplySettings(state, ReadSettingsSnapshot().value_or(SettingsSnapshot()));
    state.fullwidth.Reload();
    state.simplified.Reload();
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

    state.notices.Start();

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
