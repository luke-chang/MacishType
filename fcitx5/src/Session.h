#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <fcitx-utils/event.h>
#include <fcitx/inputcontext.h>

#include <MacishType/EngineActions.h>
#include <MacishType/EngineHost.h>
#include <MacishType/EventData.h>
#include <MacishType/Intl.h>
#include "WebKeyMap.h"

namespace fcitx {
class CommonCandidateList;
class Text;
}

namespace MacishType::Fcitx5 {

class AlertSound;

// One engine session per input context using the engine: owns the JS
// instance, which outlives deactivate until the context resumes it, the
// composition state (marked/staged text, candidates, associated mode), and
// the mapping onto the fcitx input panel. Mirrors the macOS
// InputController's action executor.
class EngineSession {
public:
    EngineSession(JsEngineHost *host, fcitx::InputContext *inputContext,
                  IntlCache &intl, AlertSound &alertSound,
                  fcitx::EventLoop &eventLoop);
    ~EngineSession();
    EngineSession(const EngineSession &) = delete;
    EngineSession &operator=(const EngineSession &) = delete;

    bool valid() const { return instanceId_ != 0; }
    const std::string &engineId() const { return host_->engineId(); }

    // Full key pipeline: candidate-window interception, associated-mode
    // tier, then the engine's handleKey. A key the engine declines while
    // idle ends whatever the engine has up (flushing a composition its
    // actions started, taking down its list or message), and while
    // `fullwidthActive` holds commits its full-width form. It is asked once
    // the engine has declined, so the engine's own write to the mode
    // applies to that key. Calls filterAndAccept() when the key is consumed.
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
    // setting, so they can change between two) and runs the activate hook.
    // No-op while already activated.
    void activate(AssociatedSelectionKeys selectionKeys);
    // Client reset (in-app commit, cursor move): abandon the composition,
    // matching fcitx5's reset semantics.
    void resetFromClient();
    // The input method is deactivated (focus-out or a by-hand input-method
    // switch): commit the staged prefix and drop the composing rest, then
    // run the compositionEnded and deactivate hooks. The instance stays for
    // the next activate. preeditAlreadyCommitted is true on focus-out, where
    // fcitx5 has already committed the staged prefix from the client
    // preedit, so we must not commit it again. No-op unless activated.
    void deactivate(bool preeditAlreadyCommitted);
    // Show a read-only reverse-lookup (Find Input Code) result for `query`
    // in the candidate window. One-shot; dismissed on the next key. No-op
    // while composing or while an engine message is up.
    void showReverseLookup(const std::string &query);

private:

    // What the input panel is showing. It holds one thing at a time, so this
    // is the single source of truth for panel occupancy.
    enum class PanelContent {
        None,
        Candidates,        // the engine's candidate list
        ReverseLookupList, // read-only Find Input Code rows
        ReverseLookupHint, // its loading / failure line
        Message,           // an engine message
        Notice,            // a host notice, never seen by the engine
    };

    // Host→JS invocation with an action queue on the stack; queued actions
    // apply after the hook (and its microtasks) return.
    std::optional<bool> invokeEngineMethod(const char *method,
                                           JSValue eventObject);
    void queueAction(const std::string &name, int argc, JSValueConst *argv);
    void applyAction(DecodedAction action);

    // Tier 1a: policy-gated candidate window keys.
    bool dispatchCandidateWindowKey(const WebKeyEvent &web);

    void applyUpdateMarkedText(UpdateMarkedTextAction action);
    void publishPreedit(const fcitx::Text &preedit);
    void applyUpdateCandidates(UpdateCandidatesAction action);
    void applyUpdateMessage(UpdateMessageAction action);
    void startMessageCountdown(int durationMilliseconds);
    // Whether the engine has nothing up: nothing is composing, and the panel
    // shows neither the engine's candidate window nor its message. The host
    // shows its own displays only then; what it shows itself does not count.
    bool engineIdle() const {
        return markedText_.empty() && !associating_ &&
               panel_ != PanelContent::Candidates &&
               panel_ != PanelContent::Message;
    }
    // Takes down what the host shows itself (the Find Input Code display, a
    // notice), so the next host display has the panel.
    void dismissHostDisplay();
    // Takes down the message or notice the panel shows, leaving alone a
    // picker another module drew over it.
    void retireMessage();
    void navigate(const std::string &direction, bool wrapping);
    void confirmCandidateAt(size_t absoluteIndex);
    void confirmCandidate(const ActionCandidate &candidate,
                          int absoluteIndex);
    void fireSelectionChanged();
    void enterAssociatedMode(const std::string &heldChar,
                             std::optional<std::vector<std::string>> candidates);
    // Ends the composition from outside the engine's calls: takes down the
    // Find Input Code display, runs endComposition(insertion), and fires the
    // compositionEnded hook.
    void endCompositionAndNotify(const std::string &insertion);
    // Commits `insertion` when non-empty, clears composition and candidate
    // state either way. The macOS endComposition equivalent.
    void endComposition(const std::string &insertion);

    void renderCandidates(int initialCursor);
    // One line of text with no candidate list behind it: engine messages,
    // host notices, the reverse-lookup loading/failure hints, and the empty
    // teardown state.
    void renderAuxOnly(PanelContent content, std::string text);
    void hideCandidates();
    void setPanelContent(PanelContent content);
    void clearCompositionState();

    // Reverse-lookup (read-only) display. renderReverseLookup shows the given
    // rows suspended/non-selectable; reverseLookupPage flips pages keeping the
    // suspended cursor; hideReverseLookup tears down and cancels the wait.
    void renderReverseLookup(std::vector<ActionCandidate> rows);
    void reverseLookupPage(bool forward);
    void hideReverseLookup();

    // The list the panel is showing, whoever painted it, else nullptr.
    // Cursor/page state lives here — it is the source of truth.
    fcitx::CommonCandidateList *panelList() const;
    // The engine's candidate window: the panel list, but only while the engine
    // owns it. Window verbs and the contract's isVisible read this one, so the
    // read-only reverse-lookup list is not it.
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

    JSValue makeEvent(const WebKeyEvent *web,
                      const ActionCandidate *candidate, int absoluteIndex);

    JsEngineHost *host_;
    fcitx::InputContext *inputContext_;
    IntlCache &intl_;
    AlertSound &alertSound_;
    fcitx::EventLoop &eventLoop_;
    uint64_t instanceId_ = 0;
    bool activated_ = false;

    std::string markedText_;
    std::string stagedText_;
    // The line an aux-only panel shows (an engine message, a host notice, a
    // reverse-lookup hint); empty otherwise, as setPanelContent leaves it.
    // makeEvent hands it to the engine only as its own message.
    std::string auxText_;
    // The message's or notice's duration countdown; only ever alive while
    // panel_ is Message or Notice, likewise kept by setPanelContent.
    std::unique_ptr<fcitx::EventSourceTime> messageTimer_;
    bool associating_ = false;

    // Candidate payloads (source for confirm/selection events), indexed
    // absolutely. Cursor/page selection state lives in the CommonCandidateList
    // (see panelList()), not here.
    std::vector<ActionCandidate> candidates_;
    PanelContent panel_ = PanelContent::None;
    // The configuration of the engine's list on screen, per-update overrides
    // included; read only while candidatesVisible().
    CandidateWindowConfig windowConfig_;
    AssociatedSelectionKeys associatedSelectionKeys_ =
        AssociatedSelectionKeys::FollowEngine;

    // Reverse-lookup mode ownership: its handleKey branch owns keys while the
    // flag is set, and the token is the host lookup it must cancel. What the
    // lookup has drawn so far is panel_'s business, not these two.
    bool reverseLookupVisible_ = false;
    uint64_t reverseLookupToken_ = 0;

    std::vector<std::vector<DecodedAction>> queueStack_;
};

} // namespace MacishType::Fcitx5
