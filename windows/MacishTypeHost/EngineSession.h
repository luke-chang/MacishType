#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "MacishType/AssociatedDictionary.h"
#include "MacishType/GraphemeIndex.h"
#include "MacishType/Intl.h"

#include "../Common/PipeProtocol.h"
#include "CandidateWindow.h"
#include "InputEngine.h"

namespace MacishType::Windows {

class AlertSound;
class SimplifiedOutput;

// One focused text field's engine session: owns the marked-text staging,
// gates the candidate window's policy keys, forwards the rest to the
// engine, and digests the engine's actions into render ops for the TIP.
// Candidate paging and selection live in the CandidateWindow; the session
// hears about them through the delegate.
class EngineSession : public CandidateWindowDelegate {
public:
    // Render ops produced outside a keyEvent call stack (mouse paths) go
    // here; the host queues them and rings the TIP's doorbell.
    using RenderSink = std::function<void(std::vector<RenderOp>)>;
    using RenderIdSource = std::function<uint32_t()>;

    EngineSession(InputEngine *engine, CandidateWindow *window,
                  EventLoop *loop, MacishType::IntlCache *intl,
                  AlertSound *alertSound, SimplifiedOutput *simplified,
                  RenderSink sink, RenderIdSource nextRenderId);
    ~EngineSession() override;
    EngineSession(const EngineSession &) = delete;
    EngineSession &operator=(const EngineSession &) = delete;

    // Takes the window over and starts the engine's session, restarting it
    // when it is already active. Until the next activation the session
    // keeps `dictionary`, the associated-mode follow-up table (owned by the
    // backend, null while the engine keeps the mode off), and the user's
    // window settings: `fontSize`, unless the engine sets one, and
    // `associatedKeys` for the associated-mode window.
    void Activate(const MacishType::AssociatedDictionary::Handle *dictionary,
                  AssociatedSelectionKeys associatedKeys, int fontSize);
    // Ends the engine's session and clears the composition (Terminate
    // first when its finalizing ops are wanted). Hides the window only
    // while this session still owns it, so a deactivate that lands after
    // another session took over cannot take down what that one shows.
    // Idempotent.
    void Deactivate();
    InputEngine *Engine() const { return _engine; }
    bool HasInstance() const { return _engine->HasInstance(*_state); }

    struct KeyReply {
        bool handled = false;
        std::vector<RenderOp> render;
        // The key asks for the engine's full-width mode to turn over.
        bool toggleFullwidth = false;
    };

    // How a key meets the engine's full-width mode.
    struct Fullwidth {
        // Whether the mode is on, asked once the engine has declined the
        // key, so a write the engine made while handling it applies.
        std::function<bool()> on = [] { return false; };
        // The key turns the mode over (TogglesFullwidth).
        bool toggle = false;
    };

    // A key the engine declines ends whatever the engine has up once its
    // actions apply and goes on to the app: a composition commits its staged
    // prefix, drops the rest and tells the engine it ended; a list or
    // message goes. A key held with Ctrl, Alt or Win that found a
    // composition goes on and leaves everything up. For an engine that
    // declares fullwidthInput, the toggle is the host's: it ends any
    // composition, candidates or message the way a focus loss does, and
    // asks for the mode to turn over. With the mode on, a declined key
    // commits its full-width form after the staged prefix instead of going
    // on. An engine that failed to load gets neither the toggle nor the
    // full-width form.
    KeyReply HandleKey(const WebKeyEvent &event, Fullwidth fullwidth);
    // The app is terminating the composition: returns the staged prefix
    // the TIP rewrites to and resets the session.
    std::string FocusOut();
    // Ends whatever is under way: commits the staged prefix, or ends the
    // composition when nothing is staged, and closes the window. A window
    // shown with nothing composing closes the same way, so the TIP stops
    // tracking it. The ops ride the reply of a key being handled, the
    // render sink otherwise.
    void Terminate();

    // CandidateWindowDelegate
    void CandidateConfirmed(const Candidate *candidate,
                            int absoluteIndex) override;
    void CandidateSelectionChanged(const Candidate &candidate,
                                   int absoluteIndex) override;

private:
    bool Composing() const { return !_markedText.empty(); }
    // Nothing composes, and the window shows neither candidates nor a
    // message, under which every key is the engine's.
    bool Idle() const {
        return !Composing() && !_isAssociating && !_window->HasCandidates() &&
               !_window->HasMessage();
    }
    // The only writer of _markedText, and it rewrites ill-formed UTF-8.
    void SetMarkedText(std::string text);
    const GraphemeIndex &MarkedIndex();
    EngineContext MakeContext() const;
    CandidateWindowState MakeWindowState() const;
    // What the next list starts from: the engine's configuration as it
    // stands now, under the user's settings; the associated-mode one while
    // associating.
    CandidateWindowConfiguration EffectiveConfiguration() const;
    // What governs keys and events right now: the published configuration
    // (publish options included) while this session's candidates show, the
    // engine's base otherwise; either way as the window's style presents it.
    CandidateWindowConfiguration CurrentConfiguration() const;
    void ClearCompositionState();
    // Commits `insertion` (empty = end without committing) and clears the
    // whole composition state.
    void EndComposition(std::string insertion);
    // Enters associated mode holding `heldText`, or commits it outright
    // when no follow-ups resolve; with nothing held, ends the composition
    // and drops any follow-ups.
    void EnterAssociated(std::string heldText,
                         std::optional<std::vector<Candidate>> candidates);
    // Moves the window by a `navigateCandidates` direction.
    void Navigate(std::string_view direction, bool wrapping);

    void ApplyActions(std::vector<EngineAction> actions);
    void DigestActions(std::vector<EngineAction> actions);
    // Runs `body` inside an op-buffer scope: nested calls append to the
    // outermost buffer, a fresh outermost scope flushes in one EmitRender.
    template <typename Body> void RunInOps(Body body) {
        if (_ops != nullptr) {
            body();
            return;
        }
        std::vector<RenderOp> ops;
        _ops = &ops;
        struct OpsScope {
            EngineSession *session;
            ~OpsScope() { session->_ops = nullptr; }
        } scope{this};
        body();
        _ops = nullptr;
        EmitRender(std::move(ops));
    }
    // Publishes the candidate list (empty hides whatever the window shows)
    // or a message in its place; both push the Candidates op ahead of the
    // window call-out.
    void PublishCandidates(std::vector<Candidate> items,
                           int initialHighlight, int anchorAt,
                           const CandidateOptions &options = {});
    void PublishMessage(std::string text, int anchorAt, int duration);
    uint32_t PushCandidatesOp(bool visible, int anchorAt);
    void EmitRender(std::vector<RenderOp> ops);

    InputEngine *_engine;
    CandidateWindow *_window;
    EventLoop *_loop;
    MacishType::IntlCache *_intl;
    const MacishType::AssociatedDictionary::Handle *_dictionary = nullptr;
    AssociatedSelectionKeys _associatedKeys =
        AssociatedSelectionKeys::FollowEngine;
    int _userFontSize = CandidateWindowConfiguration{}.fontSize;
    AlertSound *_alertSound;
    SimplifiedOutput *_simplified;
    RenderSink _sink;
    RenderIdSource _nextRenderId;
    std::unique_ptr<EngineState> _state;
    std::string _markedText;
    std::optional<GraphemeIndex> _markedIndex;
    // Leading prefix of the marked text already confirmed for commit.
    std::string _stagedText;
    // Shown in the candidate list's place; any candidate publish and the
    // composition's end clear it, its countdown along with the text.
    struct Message {
        std::string text;
        // Retires the message when a published duration runs out.
        EventLoop::Handle expiry;
    };
    Message _message;
    bool _isAssociating = false;
    // Non-null while HandleKey is on the stack: delegate-produced ops
    // append to the in-flight reply instead of the sink.
    KeyReply *_currentReply = nullptr;
    // Non-null while a RunInOps scope is on the stack.
    std::vector<RenderOp> *_ops = nullptr;
    int _applyDepth = 0;
    bool _activated = false;
};

} // namespace MacishType::Windows
