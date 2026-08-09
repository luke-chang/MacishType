#pragma once

// TIP <-> backend RPC, protocol version 1.
//
// Transport: a per-user duplex named pipe in message mode (one message =
// one UTF-8 JSON object), strict request -> response per connection. The
// pipe name carries the protocol version, the logon session id, and the
// user's SID; the DACL grants access to the user and to ALL APPLICATION
// PACKAGES so AppContainer hosts reach it.
//
// Requests:
//   {"method":"hello","protocol":1,"pid":123,"exe":"chrome.exe"}
//     -> {"ok":true,"version":"0.2.0"}
//   {"method":"activate"}    -> {"ok":true,"engine":"example"}
//   {"method":"deactivate"}  -> {"ok":true}
//   {"method":"keyEvent","event":{...web KeyboardEvent fields...}}
//     -> {"handled":true,"render":[...]}
//   {"method":"confirm","index":2} -> {"handled":true,"render":[...]}
//   {"method":"focusOut"}    -> {"ok":true,"staged":"ab"}
//   {"method":"reload"}      -> {"ok":true}
//
// Render ops, applied by the TIP in order:
//   {"do":"composition","text":"HI"}       empty text = clear, stay open
//   {"do":"candidates","visible":true,"items":[{"text":"哈囉","label":"1",
//     "annotation":"demo"}],"highlight":0,"hasPrev":false,"hasNext":true}
//   {"do":"commit","text":"哈囉"}           ends composition, hides candidates
//   {"do":"end"}                            ends composition without committing

#include <windows.h>

#include <sddl.h>

#include <string>
#include <vector>

#include "JsonReader.h"
#include "JsonWriter.h"
#include "WebKeyEvent.h"

namespace MacishType::Windows {

inline constexpr int c_ProtocolVersion = 1;

// One message must fit the transact buffers on both ends.
inline constexpr DWORD c_MaxMessageBytes = 64 * 1024;

// Matches the backend's JS watchdog (3s) plus scheduling slack, so an
// engine stalling up to its watchdog cannot also trip the pipe timeout.
inline constexpr DWORD c_CallTimeoutMs = 3500;

// Consecutive failures before the TIP stops calling and passes keys
// through; a successful call resets the breaker.
inline constexpr int c_CircuitBreakerThreshold = 2;

inline void AppendWebKeyEventJson(std::string &json,
                                  const WebKeyEvent &event) {
    auto stringField = [&](const char *name, const std::string &value) {
        json += '"';
        json += name;
        json += "\":\"";
        AppendJsonEscaped(json, value);
        json += "\",";
    };
    auto boolField = [&](const char *name, bool value) {
        json += '"';
        json += name;
        json += "\":";
        json += value ? "true" : "false";
        json += ',';
    };
    json += '{';
    stringField("key", event.key);
    stringField("code", event.code);
    stringField("keyIgnoringModifiers", event.keyIgnoringModifiers);
    boolField("shiftKey", event.shiftKey);
    boolField("ctrlKey", event.ctrlKey);
    boolField("altKey", event.altKey);
    boolField("metaKey", event.metaKey);
    boolField("capsLock", event.capsLock);
    boolField("numLock", event.numLock);
    boolField("repeat", event.repeat);
    json += R"("location":)";
    json += std::to_string(event.location);
    json += '}';
}

inline WebKeyEvent ParseWebKeyEvent(const JsonValue &object) {
    WebKeyEvent event;
    event.key = object.StringField("key");
    event.code = object.StringField("code");
    event.keyIgnoringModifiers = object.StringField("keyIgnoringModifiers");
    if (event.keyIgnoringModifiers.empty()) {
        event.keyIgnoringModifiers = event.key;
    }
    event.shiftKey = object.BoolField("shiftKey");
    event.ctrlKey = object.BoolField("ctrlKey");
    event.altKey = object.BoolField("altKey");
    event.metaKey = object.BoolField("metaKey");
    event.capsLock = object.BoolField("capsLock");
    event.numLock = object.BoolField("numLock");
    event.repeat = object.BoolField("repeat");
    event.location = object.IntField("location");
    return event;
}

// One display-level render op; the backend digests engine actions into
// these and the TIP applies them verbatim.
struct RenderOp {
    enum class Kind {
        Composition, // set composition text (empty = clear, stay open)
        Candidates,  // replace the candidate page (visible=false hides)
        Commit,      // commit text, end composition, hide candidates
        End,         // end composition without committing
    };
    struct Item {
        std::string text;
        std::string label;
        std::string annotation;
    };

    Kind kind;
    std::string text;
    bool visible = false;
    std::vector<Item> items;
    int highlight = -1; // page-relative
    bool hasPrev = false;
    bool hasNext = false;
};

inline void AppendRenderOpsJson(std::string &json,
                                const std::vector<RenderOp> &render) {
    json += '[';
    bool firstOp = true;
    for (const RenderOp &op : render) {
        if (!firstOp) {
            json += ',';
        }
        firstOp = false;
        switch (op.kind) {
        case RenderOp::Kind::Composition:
            json += R"({"do":"composition","text":")";
            AppendJsonEscaped(json, op.text);
            json += R"("})";
            break;
        case RenderOp::Kind::Candidates: {
            json += R"({"do":"candidates","visible":)";
            json += op.visible ? "true" : "false";
            json += R"(,"items":[)";
            bool firstItem = true;
            for (const RenderOp::Item &item : op.items) {
                if (!firstItem) {
                    json += ',';
                }
                firstItem = false;
                json += R"({"text":")";
                AppendJsonEscaped(json, item.text);
                json += R"(","label":")";
                AppendJsonEscaped(json, item.label);
                json += '"';
                if (!item.annotation.empty()) {
                    json += R"(,"annotation":")";
                    AppendJsonEscaped(json, item.annotation);
                    json += '"';
                }
                json += '}';
            }
            json += R"(],"highlight":)";
            json += std::to_string(op.highlight);
            json += R"(,"hasPrev":)";
            json += op.hasPrev ? "true" : "false";
            json += R"(,"hasNext":)";
            json += op.hasNext ? "true" : "false";
            json += '}';
            break;
        }
        case RenderOp::Kind::Commit:
            json += R"({"do":"commit","text":")";
            AppendJsonEscaped(json, op.text);
            json += R"("})";
            break;
        case RenderOp::Kind::End:
            json += R"({"do":"end"})";
            break;
        }
    }
    json += ']';
}

// Unknown ops are skipped so an older TIP survives a newer backend.
inline std::vector<RenderOp> ParseRenderOps(const JsonValue &render) {
    std::vector<RenderOp> ops;
    if (!render.IsArray()) {
        return ops;
    }
    for (const JsonValue &value : render.items) {
        const std::string &kind = value.StringField("do");
        RenderOp op{};
        if (kind == "composition") {
            op.kind = RenderOp::Kind::Composition;
            op.text = value.StringField("text");
        } else if (kind == "commit") {
            op.kind = RenderOp::Kind::Commit;
            op.text = value.StringField("text");
        } else if (kind == "end") {
            op.kind = RenderOp::Kind::End;
        } else if (kind == "candidates") {
            op.kind = RenderOp::Kind::Candidates;
            op.visible = value.BoolField("visible");
            op.highlight = value.IntField("highlight", -1);
            op.hasPrev = value.BoolField("hasPrev");
            op.hasNext = value.BoolField("hasNext");
            if (const JsonValue *items = value.Field("items");
                items != nullptr && items->IsArray()) {
                for (const JsonValue &raw : items->items) {
                    RenderOp::Item item;
                    item.text = raw.StringField("text");
                    item.label = raw.StringField("label");
                    item.annotation = raw.StringField("annotation");
                    op.items.push_back(std::move(item));
                }
            }
        } else {
            continue;
        }
        ops.push_back(std::move(op));
    }
    return ops;
}

inline const std::wstring &CurrentUserSid() {
    static const std::wstring sid = [] {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            return std::wstring();
        }
        BYTE buffer[256];
        DWORD length = 0;
        std::wstring result;
        if (GetTokenInformation(token, TokenUser, buffer, sizeof(buffer),
                                &length)) {
            wchar_t *sidText = nullptr;
            auto *user = reinterpret_cast<TOKEN_USER *>(buffer);
            if (ConvertSidToStringSidW(user->User.Sid, &sidText)) {
                result = sidText;
                LocalFree(sidText);
            }
        }
        CloseHandle(token);
        return result;
    }();
    return sid;
}

// An AppContainer token's TokenUser is still the human user, so the name
// resolves identically inside and outside a sandbox. The logon session id
// keeps concurrent sessions of one user (console + RDP) on separate
// backends: the backend owns per-session state and, eventually, UI.
inline std::wstring PipeName() {
    const std::wstring &sid = CurrentUserSid();
    if (sid.empty()) {
        return {};
    }
    DWORD sessionId = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &sessionId);
    return L"\\\\.\\pipe\\macishtype-" + std::to_wstring(c_ProtocolVersion) +
           L"-" + std::to_wstring(sessionId) + L"-" + sid;
}

inline std::wstring PipeSecurityDescriptor() {
    const std::wstring &sid = CurrentUserSid();
    if (sid.empty()) {
        return {};
    }
    return L"D:(A;;GA;;;" + sid + L")(A;;GRGW;;;AC)";
}

} // namespace MacishType::Windows
