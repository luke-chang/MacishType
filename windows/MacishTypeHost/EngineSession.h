#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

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

    EngineSession(InputEngine *engine, CandidateWindow *window,
                  MacishType::IntlCache *intl, RenderSink sink,
                  RenderIdSource nextRenderId);
    ~EngineSession() override;
    EngineSession(const EngineSession &) = delete;
    EngineSession &operator=(const EngineSession &) = delete;

    struct KeyReply {
        bool handled = false;
        std::vector<RenderOp> render;
    };

    KeyReply HandleKey(const WebKeyEvent &event);
    // The app is terminating the composition: returns the staged prefix
    // the TIP rewrites to and resets the session.
    std::string FocusOut();

    // CandidateWindowDelegate
    void CandidateConfirmed(const Candidate *candidate,
                            int absoluteIndex) override;
    void CandidateSelectionChanged(const Candidate &candidate,
                                   int absoluteIndex) override;

private:
    bool Composing() const { return !_markedText.empty(); }
    EngineContext MakeContext() const;

    void ApplyActions(std::vector<EngineAction> actions);
    void DigestActions(std::vector<EngineAction> actions);
    void PublishCandidates(std::vector<Candidate> items,
                           int initialHighlight, int anchorAt);
    void EmitRender(std::vector<RenderOp> ops);

    InputEngine *_engine;
    CandidateWindow *_window;
    MacishType::IntlCache *_intl;
    RenderSink _sink;
    RenderIdSource _nextRenderId;
    CandidateWindowConfiguration _configuration;
    std::string _markedText;
    // Leading prefix of the marked text already confirmed for commit.
    std::string _stagedText;
    // Non-null while HandleKey is on the stack: delegate-produced ops
    // append to the in-flight reply instead of the sink.
    KeyReply *_currentReply = nullptr;
    // Non-null while ApplyActions is on the stack: nested action batches
    // digest into the outermost buffer and flush in one EmitRender.
    std::vector<RenderOp> *_ops = nullptr;
    int _applyDepth = 0;
};

} // namespace MacishType::Windows
