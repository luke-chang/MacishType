#pragma once

// TIP <-> backend RPC, protocol version 1.
//
// Transport: a per-user duplex named pipe in message mode (one message =
// one UTF-8 JSON object), strict request -> response per connection. The
// pipe name carries the protocol version, the logon session id, and the
// user's SID; the DACL grants the user full access and ALL APPLICATION
// PACKAGES client access, so AppContainer hosts reach it without being
// able to add server instances.
//
// Requests. The host keeps one session per context; only the context
// that activated last drives the engine and the candidate window. The
// client's process is the one the kernel reports for the pipe: a context
// answers only to the process it was issued to (another one naming it is
// treated as naming none), and a request naming a callback window that is
// not the caller's own (another process's, or one gone) gets
// {"ok":false,"error":"denied"}.
//   {"method":"hello","protocol":1,"version":"0.4.0+20260911.302eff0",
//    "exe":"chrome.exe"}
//     -> {"ok":true,"version":"0.4.0+20260911.302eff0","instance":987654}
//     version is the TIP's build stamp, the reply's the host's. A TIP whose
//     stamp differs, or that names none, is served all the same: it is a
//     process still running a TIP an upgrade replaced, and the host logs
//     it once per process.
//     instance names the host process; a TIP that sees it change drops
//     the context ids it holds (they belonged to the previous host).
//   {"method":"activate","context":0,"callback":123456,"engine":"..."}
//     -> {"ok":true,"context":7,"engine":"...","label":"...","name":"...",
//         "fullwidthInput":true,"render":[...]}
//     Sent only in chinese mode: alphanumeric is the TIP's own per-thread
//     mode with no session behind it, so a thread typing English reaches
//     the host only to turn its full-width mode over
//     (toggleAlphanumericFullwidth). context 0 (or one the host does not know) asks
//     for a new one; the reply names the context the session runs under.
//     An activate always starts the session afresh and makes it the
//     active one, deactivating whichever context was active before.
//     engine names the thread's chinese engine (the host mirrors it per
//     context, so it survives a host restart); a thread that names none
//     is given the engine last used: the last one an engine took a key in
//     (keyEvent) or the user picked (menuSelect, the engine the thread is
//     already on included), kept in the registry across restarts. An
//     activate itself does not count, as focus comes and goes without
//     typing. shared:true, sent in place of engine by a TIP whose input
//     mode every application shares, always gets the engine last used, so
//     an engine picked in one application is the one the next activates
//     on. label is the engine's badge text (one CJK
//     glyph or up to two Latin letters), which the TIP draws as the mode
//     icon, and name the engine's name in the user's language, which the
//     TIP spells out on the langbar button and its tooltip. fullwidthInput
//     says whether the engine's full-width mode works for the context: the
//     engine declares the capability, and the context's session on it has
//     an instance (without such a session, the engine's last load or
//     instance attempt did not fail); whether the mode is on the TIP reads
//     from the text service key (fullwidthEngines), which the host writes
//     as the user turns a mode over, broadcasting
//     TextServiceSettingsChangedMessage(). callback is the TIP's doorbell
//     hwnd as uint32 (window handles are 32-bit significant). render hands
//     over what was still queued for the context, such as the closing ops
//     of a session the host ended; the TIP applies it before anything the
//     new session renders, except on a focus change, where it belongs to
//     the document focus left and the TIP drops it. With no engine turned
//     on the reply is {"ok":false,"error":"no-engine","render":[...]} and no
//     context is issued: the TIP switches the thread to alphanumeric.
//   {"method":"deactivate","context":7,"release":true}
//     -> {"ok":true,"render":[...]}
//     Ends the context's session: focus left, the thread switched to
//     alphanumeric, or with release the TIP is going away and the host
//     forgets the context. render finalizes the composition (a commit of
//     the staged prefix or an end op, behind any ops still queued for the
//     context); it rides the reply, so it lands before the TIP lets go of
//     the context. Empty once focusOut has already taken the composition.
//   {"method":"showSwitcher","context":7,"callback":123456,"active":false,
//    "engine":"...","chord":true,"alphanumericLabel":"A",
//    "alphanumericText":"ABC","x":2700,"y":2100}
//     -> {"ok":true,"render":[...]}
//     Opens the engine switcher flyout by the screen point (x, y), the
//     tray button that was clicked; it picks the monitor. The host draws
//     the flyout: the alphanumeric entry first, from the label and text
//     the TIP owns for its mode, then the engines in rotation order;
//     active and engine are the caller's position, its mode and its
//     current engine, which the selection starts on; shared:true stands
//     for engine as in activate. chord says whether to show the Ctrl+Shift
//     hint (only where the user turned the chord on, not while the shell
//     holds it, nor where the keyboard is off).
//     keyboardOff:true says the caller's keyboard is turned off (a
//     password field, no text focus), which holds it at alphanumeric: the
//     engine rows show disabled and cannot be picked.
//     Opening ends the context's session the way a switch to alphanumeric
//     does, and render carries the ops that finalize its composition.
//     callback is the doorbell hwnd the flyout's events ring (see
//     pullMenu); a flyout already up, of either kind, closes for its
//     previous owner first. A context the host does not know still gets
//     the flyout, with no session to end.
//     hud:true is the chord's version, raised without a click: x and y
//     are the foreground window's center and only pick the monitor; the
//     flyout comes up without header or footer and only after a delay;
//     the selection starts one entry past the caller's, the chord that
//     raised it being the first step; and the session is left alone
//     (render is empty) until the pick. A chordReleased that arrives
//     inside the delay picks without the flyout ever showing.
//   {"method":"showContextMenu","context":7,"callback":123456,
//    "alphanumeric":false,"keyboardOff":false,"engine":"...","x":3046,"y":2112,
//    "anchor":{"left":3026,"top":2072,"right":3058,"bottom":2120}}
//     -> {"ok":true,"render":[...]}
//     Opens the input method's menu for the right click at (x, y), which
//     picks the monitor; the host decides the rows. anchor is the tray
//     button's rectangle when OnClick reports one: its origin in pixels
//     but its size in DIPs, so the host scales the size by the monitor's
//     DPI and centers the menu on the result, or on the click when the
//     result misses it. engine is the thread's choice, as for activate
//     (shared:true included): the menu's settings row opens that engine's
//     page in the settings app, and its full-width row, there only where
//     that engine's mode works for the caller (as fullwidthInput in
//     activate), turns the mode over.
//     alphanumeric is the mode in effect, the keyboard being off included:
//     the rows that act on an engine go, the settings row opens the
//     general page, and the full-width row, there whatever the engine
//     declares, turns alphanumeric mode's over instead (alphanumericFullwidth),
//     disabled where keyboardOff says the keyboard is off.
//     Opening ends the session and takes the flyout over the way
//     showSwitcher does.
//   {"method":"menuKey","callback":123456,"key":"down"}  -> {"ok":true}
//     A key for the open flyout, which never has the keyboard focus
//     itself: up, down, left, right, tab, enter (Space too), escape;
//     chordNext for a completed Ctrl+Shift chord, which moves the
//     switcher's selection without switching, and chordReleased once
//     both modifiers are up, which picks it. The menu never gets the
//     chord: the TIP takes it down first. Only the flyout's owner, named
//     by callback, reaches it; a TIP that lost the flyout to another
//     still gets ok. Before an enter the TIP lets the host take the
//     foreground (AllowSetForegroundWindow): the key came to the TIP's
//     process, and a row may have the host start the settings app, whose
//     window would otherwise open behind.
//   {"method":"pullMenu","callback":123456}
//     -> {"ok":true,"events":[{"event":"picked","engine":"js:array30"},
//                             {"event":"closed"}]}
//     Drains the events queued for the TIP behind callback, in order,
//     after its doorbell (wparam c_MenuDoorbell). They are queued by that
//     window rather than by context: a TIP that lost its flyout to
//     another still finds its own closed event, and the window, unlike a
//     context id, stays the same across a re-activation. picked names the engine chosen, or carries
//     alphanumeric:true for the TIP's own entry; the TIP acts on it with
//     menuSelect or its own mode switch. closed follows every pick and
//     comes alone for a dismissal; the TIP takes its keys back on it.
//     The menu's rows act in the host and raise no picked; its Find Input
//     Code row raises lookup, for the TIP to answer with openLookup.
//   {"method":"openLookup","callback":123456,"text":"..."}  -> {"ok":true}
//     Opens the Find Input Code window on the menu's engine and text, which
//     is what the application has selected: at most c_MaxSelectedUnits, empty
//     for nothing or where it cannot be read. Taken once, and only from the
//     TIP lookup went to; without it the window opens all the same, after a
//     moment, with no text. The TIP lets the host take the foreground as for
//     an enter (menuKey).
//   {"method":"dismissMenu","callback":123456}  -> {"ok":true}
//     Takes the flyout down at its owner's request: a click elsewhere
//     during the HUD, a chord over the menu, a mode change, the TIP going
//     away. A request from anyone but the owner is ignored, and no closed
//     event follows.
//   {"method":"menuSelect","context":7,"engine":"js:array30"}
//     -> {"ok":true,"rebuilt":true,"engine":"...","label":"...","name":"...",
//         "fullwidthInput":true,"render":[...]}
//     Switches to the engine named. The reply echoes the resulting state
//     and render finalizes the previous session's composition.
//     rebuilt=false means the host has no session for the context (it does
//     not know it, or ended its session): the caller re-activates instead
//     of trusting the echo. kept:true, sent only when so, means the
//     context's session already ran the engine named and was left as it
//     was: a running one keeps its composition (a chord stepped back to
//     where it started), one a flyout ended stays ended. The pick still
//     makes the engine the one last used.
//   {"method":"keyEvent","context":7,"shiftUsed":true,
//    "event":{...web KeyboardEvent fields...}}
//     -> {"handled":true,"render":[...]}
//     The TIP applies render whether or not the key is handled, before the
//     key goes on; it starts with whatever was queued for pullRender.
//     shiftUsed, sent only when true: the Shift held now has already gone
//     with a key other than Space, a modifier or a lock key. Only the TIP
//     can tell, as Shift itself never reaches the host. shared:true, sent
//     only when so, as for activate: the TIP shares its input mode.
//     For an engine that declares fullwidthInput, unless
//     shiftSpaceTogglesFullwidth in the text service key is off or the key
//     comes with shiftUsed, Shift + Space never reaches the engine: the
//     host answers handled and, unless the key repeats, ends any
//     composition the way a focus loss does (render commits the staged
//     prefix) and turns the engine's full-width mode over (see activate).
//     An engine that failed to load lets every key through, this one and
//     the full-width conversion included.
//     When the mode cannot be stored, the press types the space it would
//     have instead (U+3000 with the mode on), as in alphanumeric mode.
//     A key from a context other than the active one, one whose session
//     the host ended, or one with shared whose session is no longer on the
//     engine last used (which ends its composition first), answers
//     {"handled":false,"inactive":true}: the TIP re-activates and sends
//     the key again, so it neither reaches another context's session nor
//     falls through to the application.
//   {"method":"candidates","renderId":7,"visible":true,
//    "anchor":{"left":..,"top":..,"right":..,"bottom":..},
//    "composition":{"left":..,"right":..}} -> {"ok":true}
//     The TIP forwards a candidates op back after measuring the anchor
//     (required only when visible; physical screen pixels); the host takes
//     it only from the process of the active context. composition
//     spans the composing text, for placements that sit beside it; the
//     TIP omits it when the host answered for it unreliably.
//   {"method":"pullRender","context":7}
//     -> {"ok":true,"sessionEnded":true,"render":[...]}
//     Drains the ops the host queued for the context behind a doorbell: a
//     mouse selection, or the closing ops of a session the host ended
//     because its engine went away. sessionEnded, present only then, has
//     the TIP activate again at once.
//   {"method":"focusOut","context":7} -> {"ok":true,"staged":"ab"}
//   {"method":"toggleAlphanumericFullwidth"} -> {"ok":true}
//     Shift + Space in alphanumeric mode, unless shiftSpaceTogglesFullwidth
//     is off or the Shift was used (see shiftUsed): turns its full-width
//     mode over (alphanumericFullwidth in the text service key), broadcasting
//     TextServiceSettingsChangedMessage() as for an engine's; ok is false
//     when the value could not be stored. The TIP types the full-width
//     characters itself.
//   {"method":"reload"}      -> {"ok":true}
//     Rediscovers the engines, ending every context's session.
//   {"method":"engineStates","callback":123456}
//     -> {"ok":true,"requests":{"js:broken":3},
//         "engines":[{"id":"example","state":"loaded"},
//         {"id":"js:edited","state":"stale"},
//         {"id":"js:broken","state":"failed","error":"..."}]}
//     For the settings app: whether each engine can type, in discovery
//     order, the engines turned off included; one the host has not tried
//     to load is left out. stale is loaded, with changes to its files
//     since that call for a reload still to come: once the session typing
//     on it ends, or, with autoReloadOnEngineModified off, on a request.
//     error, failed only, is why (loading it, or constructing an
//     instance), cut short when long and left out once the reply grows
//     large (the log has it whole). requests holds the
//     reload counters (SettingsNames.h) the host has served, by value name
//     as stored. Once one reads what the app last wrote, that reload is
//     done: the engine's folder was read again (one no engine had is taken
//     in), and an engine tried before was loaded again, engines showing
//     how; one never tried stays out of engines until it first loads,
//     and a constructor that throws shows once a session constructs. The
//     counters already there when the host started count as served by that
//     start. callback, optional, is a window the host posts
//     EngineStatesMessage() to whenever the answer may have changed, until
//     the window goes; one per process, a later one replacing it. The
//     host's process, to tell when it exits, is the pipe's server process.
//   {"method":"lookupEngines","callback":123456}
//     -> {"ok":true,"lastUsed":"js:array30","engines":[{"id":"js:array30",
//         "name":"...","label":"..."}],
//         "open":{"engine":"js:array30","text":"..."}}
//     For the Find Input Code window: the engines that declare
//     reverseLookup, in the user's order, the ones turned off included.
//     lastUsed is the engine last used (see activate), which need not be one
//     of them; empty when no engine is turned on. callback is the window the
//     host posts LookupChangedMessage() to whenever this or a lookup may
//     answer differently; one per process, a later one replacing it, and
//     without one neither method answers (no-callback). open is what the
//     menu asked the window to show, handed out once: the engine, and the
//     text openLookup brought, empty for none.
//   {"method":"lookup","callback":123456,"engine":"js:array30",
//    "text":"...","from":0}
//     -> {"ok":true,"state":"ready","rows":[{"text":"...",
//         "codes":[{"code":"...","annotation":"..."}]}],"next":37}
//     The codes that type each distinct character of text, its first 200,
//     without whitespace; annotation only where the engine gives one. from
//     (0 when omitted) counts those characters: next, present only when the
//     reply stopped short of the rest, for its size or the time it took, is
//     where the next call goes on.
//     state is "preparing", without rows, while the engine is loaded or
//     readies its codes, which it gets to do before every lookup, and
//     "failed" when they cannot be had, until the engine reloads or every
//     process that looked it up has exited. Until then the host keeps the
//     engine loaded.
//     {"ok":false,"error":"unavailable"} for an engine lookupEngines does
//     not list.
//   These, like any method the TIP does not send, are refused to a
//   sandboxed client, one whose token is an AppContainer's, a restricted
//   one, or below medium integrity, or that connected without allowing
//   identification (SECURITY_IDENTIFICATION, as the TIP passes, is
//   enough): {"ok":false,"error":"denied"}.
//
// Render ops, applied by the TIP in order. Every offset on the wire is in
// UTF-16 code units — the engine contract's grapheme indices are converted
// by the host, so the TIP never segments text itself. Text carrying offsets
// must be well-formed UTF-8 — the host counts units from lead bytes, the
// TIP widens through MultiByteToWideChar, and ill-formed input makes those
// two disagree:
//   {"do":"composition","text":"HI","cursor":2,
//    "emphasis":{"start":0,"end":1}}
//     text is never empty. The host sends an empty marked text as end, and
//     the TIP applies an empty text as end too: an open composition with
//     nothing in it is what an application emptying the field leaves
//     behind. cursor is the caret offset (omitted = end of text), emphasis
//     a sub-range rendered with its own attribute (omitted = none).
//   {"do":"candidates","renderId":7,"anchorAt":0,"visible":true}
//     The candidate list itself never crosses the pipe — it stays in the
//     host; the TIP measures the anchorAt position (a UTF-16 offset into
//     the marked text, length = past the last character) and forwards the
//     op via the candidates method.
//   {"do":"commit","text":"哈囉"}           ends composition
//   {"do":"end"}                            ends composition without committing

#include <windows.h>

#include <sddl.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "JsonReader.h"
#include "JsonWriter.h"
#include "WebKeyEvent.h"

namespace MacishType::Windows {

inline constexpr int c_ProtocolVersion = 1;

// What one read takes on either end. A request must fit it; a longer reply,
// such as an engine's long commit, the client reads on to its end.
inline constexpr DWORD c_PipeBufferBytes = 64 * 1024;

// The longest reply a client takes: the text service holds it in the
// application's memory.
inline constexpr DWORD c_MaxReplyBytes = 16 * 1024 * 1024;

// Matches the backend's JS watchdog (3s) plus scheduling slack, so an
// engine stalling up to its watchdog cannot also trip the pipe timeout.
inline constexpr DWORD c_CallTimeoutMs = 3500;

// Doorbell for host-initiated work: the host posts this registered message
// to the hwnd the TIP passed in. wparam 0 is a render queued for one of the
// TIP's contexts, pulled via pullRender; c_MenuDoorbell is a switcher
// event for the context that opened the flyout, pulled via pullMenu -- its
// own value because opening the flyout ends the session, so there is no
// active context by the time the flyout has anything to say.
inline constexpr wchar_t c_RenderPendingMessage[] =
    L"MacishTypeRenderPending";
inline constexpr WPARAM c_MenuDoorbell = 1;

inline UINT DoorbellMessage() {
    static const UINT message =
        RegisterWindowMessageW(c_RenderPendingMessage);
    return message;
}

// Posted to an engineStates callback. An elevated receiver lets it through
// with ChangeWindowMessageFilterEx, as the TIP does the doorbell.
inline constexpr wchar_t c_EngineStatesChangedMessage[] =
    L"MacishTypeEngineStatesChanged";

inline UINT EngineStatesMessage() {
    static const UINT message =
        RegisterWindowMessageW(c_EngineStatesChangedMessage);
    return message;
}

// Posted to the callback of a lookupEngines or lookup; let through as
// EngineStatesMessage() is.
inline constexpr wchar_t c_LookupChangedMessage[] =
    L"MacishTypeLookupChanged";

inline UINT LookupChangedMessage() {
    static const UINT message =
        RegisterWindowMessageW(c_LookupChangedMessage);
    return message;
}

// The most of an application's selection openLookup carries, in UTF-16 code
// units.
inline constexpr size_t c_MaxSelectedUnits = 256;

// Window handles are 32-bit significant: truncate on the wire, rebuild by
// sign extension (LongToHandle semantics).
inline uint32_t HwndToWire(HWND window) {
    return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(window));
}

inline HWND HwndFromWire(uint32_t value) {
    return reinterpret_cast<HWND>(
        static_cast<intptr_t>(static_cast<int32_t>(value)));
}

// A request that names its caller by a window, the object still open for the
// fields that follow.
inline std::string CallbackRequest(std::string_view method, HWND callback) {
    std::string json = R"({"method":")";
    json += method;
    json += R"(","callback":)";
    json += std::to_string(HwndToWire(callback));
    return json;
}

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
// these, and the TIP applies the text ones and forwards the candidates
// one (the list itself stays host-side, keyed by renderId).
struct RenderOp {
    enum class Kind {
        Composition, // set composition text (never empty; an empty one is End)
        Candidates,  // candidate window changed; measure anchorAt, forward
        Commit,      // commit text, end composition
        End,         // end composition without committing
    };

    Kind kind;
    std::string text;
    uint32_t renderId = 0;
    int anchorAt = 0;
    bool visible = false;
    // Composition-only fields, all in UTF-16 code units.
    std::optional<int> cursor; // absent = end of text
    int emphasisStart = 0;     // start >= end = no emphasis range
    int emphasisEnd = 0;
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
            json += '"';
            if (op.cursor) {
                json += R"(,"cursor":)";
                json += std::to_string(*op.cursor);
            }
            if (op.emphasisEnd > op.emphasisStart) {
                json += R"(,"emphasis":{"start":)";
                json += std::to_string(op.emphasisStart);
                json += R"(,"end":)";
                json += std::to_string(op.emphasisEnd);
                json += '}';
            }
            json += '}';
            break;
        case RenderOp::Kind::Candidates:
            json += R"({"do":"candidates","renderId":)";
            json += std::to_string(op.renderId);
            json += R"(,"anchorAt":)";
            json += std::to_string(op.anchorAt);
            json += R"(,"visible":)";
            json += op.visible ? "true" : "false";
            json += '}';
            break;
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

// The composing text's horizontal span, in the anchor's space.
struct CompositionExtent {
    LONG left = 0;
    LONG right = 0;

    bool operator==(const CompositionExtent &) const = default;
};

// `"anchor":{...}`, the way ParseAnchorRect reads it back.
inline void AppendAnchorRectJson(std::string &json, const RECT &rect) {
    json += R"("anchor":{"left":)";
    json += std::to_string(rect.left);
    json += R"(,"top":)";
    json += std::to_string(rect.top);
    json += R"(,"right":)";
    json += std::to_string(rect.right);
    json += R"(,"bottom":)";
    json += std::to_string(rect.bottom);
    json += '}';
}

// The TIP's candidates forward: the op's identity plus the measured
// anchor (only when visible; physical screen pixels).
inline void AppendCandidatesForwardJson(
    std::string &json, uint32_t renderId, bool visible, const RECT *anchor,
    const std::optional<CompositionExtent> &composition = {}) {
    json += R"({"method":"candidates","renderId":)";
    json += std::to_string(renderId);
    json += R"(,"visible":)";
    json += visible ? "true" : "false";
    if (anchor != nullptr) {
        json += ',';
        AppendAnchorRectJson(json, *anchor);
    }
    if (composition) {
        json += R"(,"composition":{"left":)";
        json += std::to_string(composition->left);
        json += R"(,"right":)";
        json += std::to_string(composition->right);
        json += '}';
    }
    json += '}';
}

inline std::optional<CompositionExtent>
ParseCompositionExtent(const JsonValue &object) {
    const JsonValue *field = object.Field("composition");
    if (field == nullptr || !field->IsObject()) {
        return std::nullopt;
    }
    return CompositionExtent{field->IntField("left"),
                             field->IntField("right")};
}

inline RECT ParseAnchorRect(const JsonValue &object) {
    RECT rect = {};
    if (const JsonValue *anchor = object.Field("anchor");
        anchor != nullptr && anchor->IsObject()) {
        rect.left = anchor->IntField("left");
        rect.top = anchor->IntField("top");
        rect.right = anchor->IntField("right");
        rect.bottom = anchor->IntField("bottom");
    }
    return rect;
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
            if (value.Field("cursor") != nullptr) {
                op.cursor = value.IntField("cursor");
            }
            if (const JsonValue *emphasis = value.Field("emphasis");
                emphasis != nullptr && emphasis->IsObject()) {
                op.emphasisStart = emphasis->IntField("start");
                op.emphasisEnd = emphasis->IntField("end");
            }
        } else if (kind == "commit") {
            op.kind = RenderOp::Kind::Commit;
            op.text = value.StringField("text");
        } else if (kind == "end") {
            op.kind = RenderOp::Kind::End;
        } else if (kind == "candidates") {
            op.kind = RenderOp::Kind::Candidates;
            op.renderId = value.Uint32Field("renderId");
            op.anchorAt = value.IntField("anchorAt");
            op.visible = value.BoolField("visible");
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

// ALL APPLICATION PACKAGES gets FILE_GENERIC_READ | FILE_GENERIC_WRITE
// minus FILE_CREATE_PIPE_INSTANCE: the generic GW would be stored as
// 0x12019f, which lets any package add a server instance and take over
// connections.
inline std::wstring PipeSecurityDescriptor() {
    const std::wstring &sid = CurrentUserSid();
    if (sid.empty()) {
        return {};
    }
    return L"D:(A;;GA;;;" + sid + L")(A;;0x12019b;;;AC)";
}

// What the host serves under once it holds every instance. The low label
// admits the user's low-integrity processes outside an AppContainer, which
// the default one turns away whatever the DACL says; the user's entry then
// reaches them in full, so it is cut to the AppContainer one, and the
// owner's implicit rights are taken away. Nobody is left the right to add
// an instance, or to rewrite the DACL and lock every client out.
inline std::wstring PipeServingSecurityDescriptor() {
    const std::wstring &sid = CurrentUserSid();
    if (sid.empty()) {
        return {};
    }
    return L"D:(A;;;;;OW)(A;;0x12019b;;;" + sid +
           L")(A;;0x12019b;;;AC)S:(ML;;NW;;;LW)";
}

} // namespace MacishType::Windows
