// MacishTypeHost: the per-user backend. Owns the engines and every
// session's state, and serves the TIP over the per-user pipe. Runs as a
// console process during development (Ctrl+C to quit).

#include <windows.h>

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>

#include "MacishType/AssociatedDictionary.h"
#include "MacishType/Intl.h"

#include "../Common/EtwLogSink.h"
#include "../Common/JsonReader.h"
#include "../Common/JsonWriter.h"
#include "../Common/Log.h"
#include "../Common/ModulePath.h"
#include "../Common/PipeProtocol.h"
#include "../Common/Version.h"
#include "AlphanumericEngine/AlphanumericEngine.h"
#include "CandidateWindow.h"
#include "EngineSession.h"
#include "EventLoop.h"
#include "ExampleEngine/ExampleEngine.h"
#include "IcuProbe.h"
#include "PipeServer.h"
#include "UIThread.h"

namespace {

using namespace MacishType::Windows;

// Per-language data tables ride beside the executable (the dev install
// stages them into bin\tables). An empty path means no table for this language:
// callers degrade instead of faulting.
std::filesystem::path DataTablePath(const std::string &fileBase,
                                    const std::string &language) {
    if (language.empty()) {
        return {};
    }
    std::filesystem::path candidate = ModuleDirectory() / "tables" /
                                      (fileBase + "." + language + ".txt");
    std::error_code ignored;
    if (!std::filesystem::is_regular_file(candidate, ignored)) {
        return {};
    }
    return candidate;
}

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

// One session per TIP context. The TIP names its context on every
// request and the pipe serializes them onto the loop thread; only the
// context that activated last drives the engine and the window, the rest
// keep their state and wait. Alphanumeric is the TIP's per-thread mode and
// rides every activate, so the host holds no mode state of its own.
struct Client {
    uint32_t context = 0;
    HWND callbackHwnd = nullptr;
    DWORD pid = 0;
    size_t chineseIndex = 0;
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
          instance(FreshInstance()) {}
    ~BackendState() {
        // Sessions go while the ICU cache and dictionaries they point at
        // are still alive, and no process wait may fire into a dead state.
        ForgetAllClients(*this);
    }

    EventLoop *loop;
    ExampleEngine engine;
    AlphanumericEngine alphanumericEngine;
    std::vector<InputEngine *> chineseEngines{&engine};
    // Declared before the window: reverse destruction keeps the UI thread
    // alive to run the window's posted teardown.
    UIThread uiThread;
    CandidateWindow window;
    std::map<uint32_t, Client> clients;
    Client *active = nullptr;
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
    // Render ops produced outside a keyEvent call stack (mouse paths),
    // always the active client's; drained by pullRender, or prepended
    // into the next handled keyEvent reply.
    std::vector<RenderOp> pendingRender;
    uint32_t renderIdCounter = 0;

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

    InputEngine *EngineFor(bool alphanumeric, size_t chineseIndex) {
        return alphanumeric
                   ? static_cast<InputEngine *>(&alphanumericEngine)
                   : chineseEngines[chineseIndex];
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

    // Steps `chineseIndex` to the next engine in the rotation (the bucket
    // in order, then alphanumeric, wrap), starting from the caller's
    // reported position; returns whether the result is alphanumeric.
    bool CycleFrom(size_t &chineseIndex, bool alphanumeric,
                   const std::string &engineId) {
        size_t count = chineseEngines.size();
        size_t position = count;
        if (!alphanumeric) {
            position = chineseIndex;
            for (size_t i = 0; i < count; ++i) {
                if (chineseEngines[i]->Id() == engineId) {
                    position = i;
                    break;
                }
            }
        }
        size_t next = (position + 1) % (count + 1);
        if (next < count) {
            chineseIndex = next;
        }
        return next == count;
    }
};

// Builds (or rebuilds) the client's session on `engine`; the caller
// activates it when the client is the active one.
void BuildSession(BackendState &state, Client &client, InputEngine *engine) {
    const MacishType::AssociatedDictionary::Handle *dictionary =
        engine->AssociatedModeEnabled()
            ? &state.AssociatedDictionaryFor(engine->IntendedLanguage())
            : nullptr;
    client.session = std::make_unique<EngineSession>(
        engine, &state.window, &state.intl, dictionary,
        [&state](std::vector<RenderOp> ops) {
            for (RenderOp &op : ops) {
                state.pendingRender.push_back(std::move(op));
            }
            // Only the active session renders through the doorbell, and
            // its TIP is the one to ring.
            if (state.active != nullptr &&
                state.active->callbackHwnd != nullptr) {
                PostMessageW(state.active->callbackHwnd, DoorbellMessage(), 0,
                             0);
            }
        },
        [&state]() { return ++state.renderIdCounter; });
}

// Starts a fresh session on `client`: whoever was active is deactivated
// first (an activate of the active client itself restarts it), and
// nothing queued for the previous owner may reach the new one.
void ActivateClient(BackendState &state, Client &client) {
    if (state.active != nullptr && state.active != &client &&
        state.active->session) {
        state.active->session->Deactivate();
    }
    client.session->Deactivate();
    state.pendingRender.clear();
    state.active = &client;
    client.session->Activate();
}

// Drops the client, deactivating it first if it is the active one.
// Returns the iterator after it.
std::map<uint32_t, Client>::iterator
ForgetClient(BackendState &state, std::map<uint32_t, Client>::iterator it) {
    Client &client = it->second;
    if (state.active == &client) {
        if (client.session) {
            client.session->Deactivate();
        }
        state.active = nullptr;
        state.pendingRender.clear();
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

void EvictIdleClient(BackendState &state) {
    auto victim = state.clients.end();
    for (auto it = state.clients.begin(); it != state.clients.end(); ++it) {
        if (&it->second == state.active) {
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

void AppendEngineStateJson(std::string &json, InputEngine *engine,
                           bool alphanumeric) {
    json += R"("engine":")";
    AppendJsonEscaped(json, engine->Id());
    json += R"(","label":")";
    AppendJsonEscaped(json, engine->Label());
    json += R"(","alphanumeric":)";
    json += alphanumeric ? "true" : "false";
}

// The reply echoes the resulting state and carries the ops that finalize
// the previous session's composition. rebuilt says whether the host knew
// the context and rebuilt its session on the new engine — a caller it
// does not know must re-activate rather than trust the echo; the switch
// itself has already been applied by the caller.
std::string SwitchReply(BackendState &state, Client *client,
                        bool alphanumeric) {
    size_t chineseIndex = client != nullptr ? client->chineseIndex : 0;
    InputEngine *engine = state.EngineFor(alphanumeric, chineseIndex);
    std::vector<RenderOp> render;
    bool rebuilt = client != nullptr && client->session != nullptr;
    if (rebuilt) {
        bool wasActive = state.active == client;
        if (wasActive) {
            // Termination lands behind any queued mouse ops, so a pending
            // click commit is not lost.
            client->session->Terminate();
            render = std::exchange(state.pendingRender, {});
        }
        BuildSession(state, *client, engine);
        if (wasActive) {
            client->session->Activate();
        }
    }
    std::string json = R"({"ok":true,"rebuilt":)";
    json += rebuilt ? "true" : "false";
    json += ',';
    AppendEngineStateJson(json, engine, alphanumeric);
    json += R"(,"render":)";
    AppendRenderOpsJson(json, render);
    json += "}";
    return json;
}

std::string Dispatch(BackendState &state, const std::string &request,
                     uint64_t connection) {
    JsonValue parsed;
    if (!ParseJson(request, &parsed) || !parsed.IsObject()) {
        return R"({"ok":false,"error":"bad-json"})";
    }
    const std::string &method = parsed.StringField("method");
    // Every per-session method names its context; 0 = none issued yet.
    uint32_t context = parsed.Uint32Field("context");
    Client *client = state.Find(context);
    if (client != nullptr) {
        Touch(*client, connection);
    }

    if (method == "hello") {
        if (parsed.IntField("protocol") != c_ProtocolVersion) {
            return R"({"ok":false,"error":"protocol-mismatch"})";
        }
        MACISHTYPE_INFO() << "hello from " << parsed.StringField("exe")
                          << " pid " << parsed.IntField("pid");
        return std::string(R"({"ok":true,"version":")") + MACISHTYPE_VERSION +
               R"(","instance":)" + std::to_string(state.instance) + "}";
    }
    if (method == "activate") {
        if (client == nullptr) {
            // A context this host never issued belongs to a previous
            // host; the TIP gets a fresh one either way.
            if (context != 0) {
                MACISHTYPE_INFO() << "activate names unknown context "
                                  << context << "; issuing a new one";
            }
            if (state.clients.size() >= c_MaxClients) {
                EvictIdleClient(state);
            }
            uint32_t issued = state.IssueContext();
            client = &state.clients[issued];
            client->context = issued;
            client->pid = parsed.Uint32Field("pid");
            state.WatchProcess(client->pid);
            Touch(*client, connection);
        }
        client->callbackHwnd = HwndFromWire(parsed.Uint32Field("callback"));
        // The TIP carries its thread's engine choice as it does the mode;
        // the client's index is the resolved mirror. An id the rotation
        // does not know (the alphanumeric echo included) leaves it alone.
        if (const std::string &engineId = parsed.StringField("engine");
            !engineId.empty()) {
            for (size_t i = 0; i < state.chineseEngines.size(); ++i) {
                if (state.chineseEngines[i]->Id() == engineId) {
                    client->chineseIndex = i;
                    break;
                }
            }
        }
        bool alphanumeric = parsed.BoolField("alphanumeric");
        InputEngine *engine =
            state.EngineFor(alphanumeric, client->chineseIndex);
        if (!client->session || client->session->Engine() != engine) {
            BuildSession(state, *client, engine);
        }
        ActivateClient(state, *client);
        std::string json = R"({"ok":true,"context":)" +
                           std::to_string(client->context) + ',';
        AppendEngineStateJson(json, engine, alphanumeric);
        json += "}";
        return json;
    }
    if (method == "toggleAlphanumeric") {
        Client *client = state.Find(context);
        if (client != nullptr) {
            Touch(*client, connection);
        }
        return SwitchReply(state, client, parsed.BoolField("active"));
    }
    if (method == "cycleEngine") {
        // The request carries the caller's current position; correct ours
        // from it before stepping, so both ends converge on one action.
        size_t scratch = 0;
        size_t &chineseIndex =
            client != nullptr ? client->chineseIndex : scratch;
        bool alphanumeric =
            state.CycleFrom(chineseIndex, parsed.BoolField("active"),
                            parsed.StringField("engine"));
        return SwitchReply(state, client, alphanumeric);
    }
    if (method == "deactivate") {
        // Ends the context's session; with release the TIP is going away
        // and the context is forgotten. The staged prefix rides the reply
        // the way focusOut returns it: no doorbell reaches a context that
        // is no longer active.
        std::string json = R"({"ok":true,"staged":")";
        if (auto found = state.clients.find(context);
            found != state.clients.end()) {
            Client &client = found->second;
            Touch(client, connection);
            if (client.session) {
                AppendJsonEscaped(json, client.session->Deactivate());
            }
            if (state.active == &client) {
                state.active = nullptr;
                state.pendingRender.clear();
            }
            if (parsed.BoolField("release")) {
                ForgetClient(state, found);
            }
        }
        json += R"("})";
        return json;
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
        if (reply.handled && !state.pendingRender.empty()) {
            reply.render.insert(
                reply.render.begin(),
                std::make_move_iterator(state.pendingRender.begin()),
                std::make_move_iterator(state.pendingRender.end()));
            state.pendingRender.clear();
        }
        return KeyReplyJson(reply);
    }
    if (method == "candidates") {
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
        std::string json = R"({"ok":true,"render":)";
        AppendRenderOpsJson(json, state.pendingRender);
        state.pendingRender.clear();
        json += "}";
        return json;
    }
    if (method == "focusOut") {
        std::string json = R"({"ok":true,"staged":")";
        if (client != nullptr && client->session) {
            AppendJsonEscaped(json, client->session->FocusOut());
        }
        json += R"("})";
        return json;
    }
    if (method == "reload") {
        ForgetAllClients(state);
        return R"({"ok":true})";
    }
    return R"({"ok":false,"error":"unknown-method"})";
}

} // namespace

int wmain() {
    InstallEtwLogSink();

    MACISHTYPE_INFO() << "MacishTypeHost " << MACISHTYPE_VERSION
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
    // The default engine's follow-up table is parsed here, off every
    // user-visible path; left to the first activate it stalls that
    // thread's focus change (about 450 ms on the development VM).
    if (InputEngine *engine = state.EngineFor(false, 0);
        engine->AssociatedModeEnabled()) {
        state.AssociatedDictionaryFor(engine->IntendedLanguage());
    }

    PipeServer server(
        &loop,
        [&](const std::string &request, uint64_t connection) {
            return Dispatch(state, request, connection);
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
    MACISHTYPE_INFO() << "pipe server up, engines: "
                      << state.EngineFor(false, 0)->Id() << ' '
                      << state.EngineFor(true, 0)->Id();

    // The host runs until it is terminated: a Windows-subsystem process has
    // no console to stop it from, and nothing asks it to wind down.
    for (;;) {
        loop.RunOnce(std::chrono::hours(1));
    }
}
