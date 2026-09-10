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

    // `dictionary` is the associated-mode follow-up table (owned by the
    // backend, null when the engine keeps the mode off).
    EngineSession(InputEngine *engine, CandidateWindow *window,
                  MacishType::IntlCache *intl,
                  const MacishType::AssociatedDictionary::Handle *dictionary,
                  RenderSink sink, RenderIdSource nextRenderId);
    ~EngineSession() override;
    EngineSession(const EngineSession &) = delete;
    EngineSession &operator=(const EngineSession &) = delete;

    // Takes the window over and starts the engine's session. Hides
    // whatever the previous owner left showing: its own deactivate, if
    // it arrives after this, no longer hides (see Deactivate).
    void Activate();
    // Ends the engine's session and the composition; returns the staged
    // prefix the TIP rewrites the composition to. Hides the window only
    // while this session still owns it, so a deactivate that lands after
    // another session took over cannot take down what that one shows.
    // Idempotent.
    std::string Deactivate();
    InputEngine *Engine() const { return _engine; }

    struct KeyReply {
        bool handled = false;
        std::vector<RenderOp> render;
    };

    KeyReply HandleKey(const WebKeyEvent &event);
    // The app is terminating the composition: returns the staged prefix
    // the TIP rewrites to and resets the session.
    std::string FocusOut();
    // Finalizes through the render sink ahead of teardown: commits the
    // staged prefix, or ends the composition when nothing is staged.
    void Terminate();

    // CandidateWindowDelegate
    void CandidateConfirmed(const Candidate *candidate,
                            int absoluteIndex) override;
    void CandidateSelectionChanged(const Candidate &candidate,
                                   int absoluteIndex) override;

private:
    bool Composing() const { return !_markedText.empty(); }
    // The only writer of _markedText, and it rewrites ill-formed UTF-8.
    void SetMarkedText(std::string text);
    const GraphemeIndex &MarkedIndex();
    EngineContext MakeContext() const;
    CandidateWindowState MakeWindowState() const;
    // Associated mode swaps in the contract's digit-selection expansion.
    CandidateWindowConfiguration EffectiveConfiguration() const;
    void ClearCompositionState();
    // Commits `insertion` (empty = end without committing) and clears the
    // whole composition state.
    void EndComposition(std::string insertion);
    // Enters associated mode holding `heldText`, or commits it outright
    // when no follow-ups resolve; with nothing held, ends the composition
    // and drops any follow-ups.
    void EnterAssociated(std::string heldText,
                         std::optional<std::vector<Candidate>> candidates);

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
    void PublishCandidates(std::vector<Candidate> items,
                           int initialHighlight, int anchorAt);
    void EmitRender(std::vector<RenderOp> ops);

    InputEngine *_engine;
    CandidateWindow *_window;
    MacishType::IntlCache *_intl;
    const MacishType::AssociatedDictionary::Handle *_dictionary;
    RenderSink _sink;
    RenderIdSource _nextRenderId;
    std::unique_ptr<EngineState> _state;
    CandidateWindowConfiguration _configuration;
    std::string _markedText;
    std::optional<GraphemeIndex> _markedIndex;
    // Leading prefix of the marked text already confirmed for commit.
    std::string _stagedText;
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
