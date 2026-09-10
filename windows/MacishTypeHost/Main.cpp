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
};

struct BackendState {
    explicit BackendState(EventLoop *loop)
        : window(loop, &uiThread), instance(FreshInstance()) {}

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

std::string Dispatch(BackendState &state, const std::string &request) {
    JsonValue parsed;
    if (!ParseJson(request, &parsed) || !parsed.IsObject()) {
        return R"({"ok":false,"error":"bad-json"})";
    }
    const std::string &method = parsed.StringField("method");
    // Every per-session method names its context; 0 = none issued yet.
    uint32_t context = parsed.Uint32Field("context");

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
        Client *client = state.Find(context);
        if (client == nullptr) {
            // A context this host never issued belongs to a previous
            // host; the TIP gets a fresh one either way.
            if (context != 0) {
                MACISHTYPE_INFO() << "activate names unknown context "
                                  << context << "; issuing a new one";
            }
            uint32_t issued = state.IssueContext();
            client = &state.clients[issued];
            client->context = issued;
        }
        client->callbackHwnd = HwndFromWire(parsed.Uint32Field("callback"));
        client->pid = parsed.Uint32Field("pid");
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
        return SwitchReply(state, state.Find(context),
                           parsed.BoolField("active"));
    }
    if (method == "cycleEngine") {
        // The request carries the caller's current position; correct ours
        // from it before stepping, so both ends converge on one action.
        Client *client = state.Find(context);
        size_t chineseIndex = client != nullptr ? client->chineseIndex : 0;
        bool alphanumeric =
            state.CycleFrom(chineseIndex, parsed.BoolField("active"),
                            parsed.StringField("engine"));
        if (client != nullptr) {
            client->chineseIndex = chineseIndex;
        }
        return SwitchReply(state, client, alphanumeric);
    }
    if (method == "deactivate") {
        // Ends the context's session; with release the TIP is going away
        // and the context is forgotten. The staged prefix rides the reply
        // the way focusOut returns it: no doorbell reaches a context that
        // is no longer active.
        std::string json = R"({"ok":true,"staged":")";
        if (Client *client = state.Find(context)) {
            if (client->session) {
                AppendJsonEscaped(json, client->session->Deactivate());
            }
            if (state.active == client) {
                state.active = nullptr;
                state.pendingRender.clear();
            }
            if (parsed.BoolField("release")) {
                state.clients.erase(context);
            }
        }
        json += R"("})";
        return json;
    }
    if (method == "keyEvent") {
        // A key from a context other than the active one must neither
        // reach another context's session nor fall through to the
        // application: the TIP re-activates and sends it again.
        if (state.active == nullptr || state.active->context != context ||
            !state.active->session) {
            return R"({"handled":false,"inactive":true,"render":[]})";
        }
        const JsonValue *eventValue = parsed.Field("event");
        if (eventValue == nullptr || !eventValue->IsObject()) {
            return R"({"handled":false,"render":[]})";
        }
        EngineSession::KeyReply reply =
            state.active->session->HandleKey(ParseWebKeyEvent(*eventValue));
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
        if (Client *client = state.Find(context);
            client != nullptr && client->session) {
            AppendJsonEscaped(json, client->session->FocusOut());
        }
        json += R"("})";
        return json;
    }
    if (method == "reload") {
        state.active = nullptr;
        state.clients.clear();
        state.pendingRender.clear();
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
        [&](const std::string &request) { return Dispatch(state, request); },
        [&state](DWORD pid) {
            // The active app went away (crash included): no doorbell can
            // reach it, and its window must not linger on screen.
            if (pid == 0 || state.active == nullptr ||
                state.active->pid != pid) {
                return;
            }
            if (state.active->session) {
                state.active->session->Deactivate();
            }
            state.active = nullptr;
            state.pendingRender.clear();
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
