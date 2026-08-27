// MacishTypeHost: the per-user backend. Owns the engines and every
// session's state, and serves the TIP over the per-user pipe. Runs as a
// console process during development (Ctrl+C to quit).

#include <windows.h>

#include <filesystem>
#include <optional>
#include <string>
#include <utility>

#include "../Common/DataDirectory.h"
#include "../Common/JsonReader.h"
#include "../Common/JsonWriter.h"
#include "../Common/PipeProtocol.h"
#include "../Common/Version.h"
#include "AlphanumericEngine/AlphanumericEngine.h"
#include "CandidateWindow.h"
#include "EngineSession.h"
#include "EventLoop.h"
#include "ExampleEngine/ExampleEngine.h"
#include "Log.h"
#include "PipeServer.h"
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

// One implicit session per the protocol design (the pipe serializes
// everything onto the loop thread); the session's engine is chosen by
// the activate/switch request, so the host holds no mode state of its
// own.
struct BackendState {
    explicit BackendState(EventLoop *loop) : window(loop, &uiThread) {}

    ExampleEngine engine;
    AlphanumericEngine alphanumericEngine;
    std::vector<InputEngine *> chineseEngines{&engine};
    size_t selectedChinese = 0;
    // Declared before the window: reverse destruction keeps the UI thread
    // alive to run the window's posted teardown.
    UIThread uiThread;
    CandidateWindow window;
    std::optional<EngineSession> session;
    // Render ops produced outside a keyEvent call stack (mouse paths);
    // drained by pullRender, or prepended into the next handled keyEvent
    // reply.
    std::vector<RenderOp> pendingRender;
    HWND callbackHwnd = nullptr;
    DWORD activePid = 0;
    uint32_t renderIdCounter = 0;

    InputEngine *EngineFor(bool alphanumeric) {
        return alphanumeric
                   ? static_cast<InputEngine *>(&alphanumericEngine)
                   : chineseEngines[selectedChinese];
    }

    // Steps to the next engine in the rotation (the bucket in order, then
    // alphanumeric, wrap), starting from the caller's reported position;
    // returns whether the result is alphanumeric.
    bool CycleFrom(bool active, const std::string &engineId) {
        size_t count = chineseEngines.size();
        size_t position = count;
        if (!active) {
            position = selectedChinese;
            for (size_t i = 0; i < count; ++i) {
                if (chineseEngines[i]->Id() == engineId) {
                    position = i;
                    break;
                }
            }
        }
        size_t next = (position + 1) % (count + 1);
        if (next < count) {
            selectedChinese = next;
        }
        return next == count;
    }
};

void RebuildSession(BackendState &state, InputEngine *engine) {
    state.session.emplace(
        engine, &state.window,
        [&state](std::vector<RenderOp> ops) {
            for (RenderOp &op : ops) {
                state.pendingRender.push_back(std::move(op));
            }
            if (state.callbackHwnd != nullptr) {
                PostMessageW(state.callbackHwnd, DoorbellMessage(), 0, 0);
            }
        },
        [&state]() { return ++state.renderIdCounter; });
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
// the previous session's composition. Only the registered callback owner
// gets its session rebuilt (rebuilt says whether that happened — a caller
// the host does not know must re-activate rather than trust the echo);
// the switch itself has already been applied by the caller.
std::string SwitchReply(BackendState &state, HWND requestCallback,
                        bool alphanumeric) {
    InputEngine *engine = state.EngineFor(alphanumeric);
    std::vector<RenderOp> render;
    bool rebuilt = requestCallback != nullptr &&
                   requestCallback == state.callbackHwnd &&
                   state.session.has_value();
    if (rebuilt) {
        // Queued mouse ops ride ahead of the end op so a pending click
        // commit is not lost.
        render = std::exchange(state.pendingRender, {});
        render.push_back({RenderOp::Kind::End});
        RebuildSession(state, engine);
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

    if (method == "hello") {
        if (parsed.IntField("protocol") != c_ProtocolVersion) {
            return R"({"ok":false,"error":"protocol-mismatch"})";
        }
        MACISHTYPE_INFO() << "hello from " << parsed.StringField("exe")
                          << " pid " << parsed.IntField("pid");
        return std::string(R"({"ok":true,"version":")") + MACISHTYPE_VERSION +
               R"("})";
    }
    if (method == "activate") {
        // A new focus owner: whatever the previous one left behind must
        // not leak into it.
        state.pendingRender.clear();
        state.window.Hide();
        state.callbackHwnd = HwndFromWire(parsed.Uint32Field("callback"));
        state.activePid = parsed.Uint32Field("pid");
        bool alphanumeric = parsed.BoolField("alphanumeric");
        InputEngine *engine = state.EngineFor(alphanumeric);
        RebuildSession(state, engine);
        std::string json = R"({"ok":true,)";
        AppendEngineStateJson(json, engine, alphanumeric);
        json += "}";
        return json;
    }
    if (method == "toggleAlphanumeric") {
        return SwitchReply(state,
                           HwndFromWire(parsed.Uint32Field("callback")),
                           parsed.BoolField("active"));
    }
    if (method == "cycleEngine") {
        // The request carries the caller's current position; correct ours
        // from it before stepping, so both ends converge on one action.
        bool alphanumeric = state.CycleFrom(parsed.BoolField("active"),
                                            parsed.StringField("engine"));
        return SwitchReply(state,
                           HwndFromWire(parsed.Uint32Field("callback")),
                           alphanumeric);
    }
    if (method == "deactivate") {
        // Only the registered TIP tears its session down: a stale
        // deactivate must not unhook a fresh activate, nor take from it
        // the session, the queued ops and the window it still owns.
        if (HwndFromWire(parsed.Uint32Field("callback")) ==
            state.callbackHwnd) {
            state.session.reset();
            state.pendingRender.clear();
            state.callbackHwnd = nullptr;
            state.activePid = 0;
        }
        return R"({"ok":true})";
    }
    if (method == "keyEvent") {
        if (!state.session) {
            return R"({"handled":false,"render":[]})";
        }
        const JsonValue *eventValue = parsed.Field("event");
        if (eventValue == nullptr || !eventValue->IsObject()) {
            return R"({"handled":false,"render":[]})";
        }
        EngineSession::KeyReply reply =
            state.session->HandleKey(ParseWebKeyEvent(*eventValue));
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
            state.window.ShowAt(renderId, ParseAnchorRect(parsed));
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
        if (state.session) {
            AppendJsonEscaped(json, state.session->FocusOut());
        }
        json += R"("})";
        return json;
    }
    if (method == "reload") {
        state.session.reset();
        state.pendingRender.clear();
        state.callbackHwnd = nullptr;
        state.activePid = 0;
        return R"({"ok":true})";
    }
    return R"({"ok":false,"error":"unknown-method"})";
}

} // namespace

int wmain() {
    const std::filesystem::path &dataDir = DataDirectory();
    if (dataDir.empty()) {
        return 1;
    }
    InitLog(dataDir / "host.log");

    MACISHTYPE_INFO() << "MacishTypeHost " << MACISHTYPE_VERSION
                      << " starting";

    EventLoop loop;
    BackendState state(&loop);

    PipeServer server(
        &loop,
        [&](const std::string &request) { return Dispatch(state, request); },
        [&state](DWORD pid) {
            // The active app went away (crash included): no doorbell can
            // reach it, and its window must not linger on screen.
            if (pid == 0 || pid != state.activePid) {
                return;
            }
            state.activePid = 0;
            state.callbackHwnd = nullptr;
            state.pendingRender.clear();
            state.window.Hide();
        });
    if (!server.Start()) {
        return 1;
    }
    MACISHTYPE_INFO() << "pipe server up, engines: "
                      << state.EngineFor(false)->Id() << ' '
                      << state.EngineFor(true)->Id();

    // The host runs until it is terminated: a Windows-subsystem process has
    // no console to stop it from, and nothing asks it to wind down.
    for (;;) {
        loop.RunOnce(std::chrono::hours(1));
    }
}
