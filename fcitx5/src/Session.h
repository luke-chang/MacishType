#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <fcitx-utils/event.h>
#include <fcitx/inputcontext.h>

#include <MacishType/Intl.h>
#include "InputEngine.h"
#include "WebKeyMap.h"

namespace fcitx {
class CommonCandidateList;
class Text;
}

namespace MacishType::Fcitx5 {

class AlertSound;

// One engine session per input context using the engine: owns the engine's
// state for the context, which outlives deactivate until the context resumes
// it, the composition state (marked/staged text, candidates, associated
// mode), and the mapping onto the fcitx input panel. Mirrors the macOS
// InputController's action executor.
class EngineSession {
public:
    EngineSession(InputEngine *engine, fcitx::InputContext *inputContext,
                  IntlCache &intl, AlertSound &alertSound,
                  fcitx::EventLoop &eventLoop);
    ~EngineSession();
    EngineSession(const EngineSession &) = delete;
    EngineSession &operator=(const EngineSession &) = delete;

    bool valid() const { return state_ != nullptr; }
    const std::string &engineId() const { return engine_->id(); }

    // Full key pipeline: candidate-window interception, associated-mode
    // tier, then the engine's handleKey. A key the engine declines ends
    // whatever the engine has up (committing a composition's staged prefix
    // and firing compositionEnded, taking down its list or message), and
    // while `fullwidthActive` holds commits its full-width form; one held
    // with Ctrl, Alt or Meta that found a composition leaves everything up
    // and goes on as a shortcut. `fullwidthActive` is asked once the engine
    // has declined, so the engine's own write to the mode applies to that
    // key. Calls filterAndAccept() when the key is consumed.
    void handleKey(fcitx::KeyEvent &keyEvent,
                   const std::function<bool()> &fullwidthActive);
    // Ends whatever the engine has up the way a focus loss does, for a key
    // the host takes for itself, but leaves the session activated. No-op
    // unless engineIdle() is false.
    void yieldToHost();
    // Shows a host notice on the message line for `durationMilliseconds`,
    // or until the next key handleKey takes (one isStateOnlyKey accepts does
    // not count). No-op unless engineIdle().
    void showNotice(std::string text, int durationMilliseconds);

    // Fixes the associated-mode selection keys for this activation (an addon
    // setting, so they can change between two) and activates the engine.
    // No-op while already activated.
    void activate(AssociatedSelectionKeys selectionKeys);
    // Client reset (in-app commit, cursor move): abandon the composition,
    // matching fcitx5's reset semantics.
    void resetFromClient();
    // The input method is deactivated (focus-out or a by-hand input-method
    // switch): commit the staged prefix and drop the composing rest, then
    // tell the engine the composition ended and deactivate it. The engine's
    // state stays for the next activate. On focus-out a staged prefix in the
    // client preedit has already been committed (see preeditOnClient_). No-op
    // unless activated.
    void deactivate(bool focusOut);

private:

    // What the input panel is showing. It holds one thing at a time, so this
    // is the single source of truth for panel occupancy.
    enum class PanelContent {
        None,
        Candidates, // the engine's candidate list
        Message,    // an engine message
        Notice,     // a host notice, never seen by the engine
    };

    // Applies the engine's actions in order; returns whether it handled the
    // call.
    bool applyResult(EngineHandleResult result);
    void applyAction(EngineAction action);

    // Tier 1a: policy-gated candidate window keys.
    bool dispatchCandidateWindowKey(const WebKeyEvent &web);

    void applyUpdateMarkedText(EngineAction action);
    void publishPreedit(const fcitx::Text &preedit);
    void applyUpdateCandidates(EngineAction action);
    void applyUpdateMessage(EngineAction action);
    void startMessageCountdown(int durationMilliseconds);
    // Whether the engine has nothing up: nothing is composing, and the panel
    // shows neither the engine's candidate window nor its message. The host
    // shows its own displays only then; what it shows itself does not count.
    bool engineIdle() const {
        return markedText_.empty() && !associating_ &&
               panel_ != PanelContent::Candidates &&
               panel_ != PanelContent::Message;
    }
    // Takes down the message or notice the panel shows, leaving alone a
    // picker another module drew over it.
    void retireMessage();
    void navigate(const std::string &direction, bool wrapping);
    void confirmCandidateAt(size_t absoluteIndex);
    void confirmCandidate(const Candidate &candidate, int absoluteIndex);
    void fireSelectionChanged();
    void enterAssociatedMode(const std::string &heldChar,
                             std::optional<std::vector<std::string>> candidates);
    // Ends the composition from outside the engine's calls: runs
    // endComposition(insertion) and tells the engine the composition ended.
    void endCompositionAndNotify(const std::string &insertion);
    // Commits `insertion` when non-empty, clears composition and candidate
    // state either way. The macOS endComposition equivalent.
    void endComposition(const std::string &insertion);

    void renderCandidates(int initialCursor);
    // One line of text with no candidate list behind it: engine messages,
    // host notices, and the empty teardown state.
    void renderAuxOnly(PanelContent content, std::string text);
    void hideCandidates();
    void setPanelContent(PanelContent content);
    void clearCompositionState();

    // The engine's candidate window while it is up, else nullptr. Cursor/page
    // state lives here — it is the source of truth.
    fcitx::CommonCandidateList *candidateList() const;
    bool candidatesVisible() const {
        return panel_ == PanelContent::Candidates;
    }
    // What a list opened now without overrides would use: the engine's
    // configuration as it stands, in associated mode under the selection
    // keys this activation fixed.
    CandidateWindowConfig baselineWindowConfig() const;
    // Absolute index of the selected candidate, or -1 when none (suspended).
    int selectedIndex() const;
    // Absolute range of the candidates the current index labels address.
    PageRange currentPageRange() const;
    // Commits the candidate under a page-relative index; false when that
    // slot holds no candidate.
    bool confirmCandidateOnPage(int pageIndex);

    // The session and its window as the engine's next call sees them.
    EngineContext makeContext() const;
    CandidateWindowState makeWindowState() const;

    InputEngine *engine_;
    fcitx::InputContext *inputContext_;
    IntlCache &intl_;
    AlertSound &alertSound_;
    fcitx::EventLoop &eventLoop_;
    // Null when the engine could not set up a session.
    std::unique_ptr<EngineState> state_;
    bool activated_ = false;
    // Whether the preedit last went to the client rather than the panel.
    // Focus-out commits the committable part of a client preedit before the
    // session hears of it (fcitx5 does, or the client itself with
    // ClientUnfocusCommit); a preedit kept in the panel is committed by
    // nobody else.
    bool preeditOnClient_ = false;

    std::string markedText_;
    std::string stagedText_;
    // The line an aux-only panel shows (an engine message or a host notice);
    // empty otherwise, as setPanelContent leaves it.
    // makeContext hands it to the engine only as its own message.
    std::string auxText_;
    // The message's or notice's duration countdown; only ever alive while
    // panel_ is Message or Notice, likewise kept by setPanelContent.
    std::unique_ptr<fcitx::EventSourceTime> messageTimer_;
    bool associating_ = false;

    // Candidate payloads (source for confirm/selection events), indexed
    // absolutely. Cursor/page selection state lives in the CommonCandidateList
    // (see candidateList()), not here.
    std::vector<Candidate> candidates_;
    PanelContent panel_ = PanelContent::None;
    // The configuration of the engine's list on screen, per-update overrides
    // included; read only while candidatesVisible().
    CandidateWindowConfig windowConfig_;
    AssociatedSelectionKeys associatedSelectionKeys_ =
        AssociatedSelectionKeys::FollowEngine;
};

} // namespace MacishType::Fcitx5
