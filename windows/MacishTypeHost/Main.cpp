// MacishTypeHost: the per-user backend. Owns the engines and every
// session's state, and serves the TIP over the per-user pipe. Runs as a
// console process during development (Ctrl+C to quit).

#include <windows.h>

#include <filesystem>
#include <optional>
#include <string>

#include "../Common/DataDirectory.h"
#include "../Common/JsonReader.h"
#include "../Common/JsonWriter.h"
#include "../Common/PipeProtocol.h"
#include "../Common/Version.h"
#include "EngineSession.h"
#include "EventLoop.h"
#include "ExampleEngine/ExampleEngine.h"
#include "Log.h"
#include "PipeServer.h"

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

// One engine, one implicit session per the protocol design (the pipe
// serializes everything onto the loop thread).
struct BackendState {
    ExampleEngine engine;
    std::optional<EngineSession> session;
};

std::string Dispatch(BackendState &state, const std::string &request) {
    JsonValue parsed;
    if (!ParseJson(request, &parsed) || !parsed.IsObject()) {
        return R"({"ok":false,"error":"bad-json"})";
    }
    std::string method = parsed.StringField("method");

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
        state.session.emplace(&state.engine);
        std::string json = R"({"ok":true,"engine":")";
        AppendJsonEscaped(json, state.engine.Id());
        json += R"("})";
        return json;
    }
    if (method == "deactivate") {
        state.session.reset();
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
        return KeyReplyJson(
            state.session->HandleKey(ParseWebKeyEvent(*eventValue)));
    }
    if (method == "confirm") {
        if (!state.session) {
            return R"({"handled":false,"render":[]})";
        }
        return KeyReplyJson(
            state.session->ConfirmIndex(parsed.IntField("index")));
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
    BackendState state;

    PipeServer server(&loop, [&](const std::string &request) {
        return Dispatch(state, request);
    });
    if (!server.Start()) {
        return 1;
    }
    MACISHTYPE_INFO() << "pipe server up, engine: " << state.engine.Id();

    // The host runs until it is terminated: a Windows-subsystem process has
    // no console to stop it from, and nothing asks it to wind down.
    for (;;) {
        loop.RunOnce(std::chrono::hours(1));
    }
}
