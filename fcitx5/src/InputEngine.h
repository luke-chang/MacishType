#pragma once

#include <any>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <fcitx-utils/key.h>
#include <fcitx-utils/macros.h>
#include <fcitx/inputcontext.h>

#include <MacishType/CandidateWindowConfig.h>
#include <MacishType/IndexLabels.h>
#include <MacishType/PageRange.h>
#include <MacishType/WebKeyEvent.h>

namespace MacishType::Fcitx5 {

class EngineSettings;

struct Candidate {
    std::string text;
    std::string annotation;
    // Opaque to the host: rides along unchanged to candidateConfirmed and
    // candidateSelectionChanged. Valid only while the engine that made it
    // stays loaded: a JS payload holds a value of that engine's runtime.
    std::any payload;
};

// The contract's mutator vocabulary in declarative form: what an engine asks
// the session to do, applied in order once its call returns.
struct EngineAction {
    enum class Kind {
        UpdateMarkedText,
        UpdateCandidates,
        UpdateMessage,
        Commit,
        CommitSelectedCandidate,
        CommitCandidateAtIndex,
        NavigateCandidates,
        ResetContext,
        FlushStaged,
        EnterAssociatedMode,
        Beep,
    };

    explicit EngineAction(Kind actionKind) : kind(actionKind) {}

    Kind kind;
    // The marked text, the message, the text FlushStaged appends after the
    // staged prefix, or the text EnterAssociatedMode holds.
    std::string text;
    // UpdateMarkedText. Indices count grapheme clusters: an omitted cursor
    // is the end of the text, a negative staged stages the whole text, and
    // emphasis is [start, end).
    std::optional<int> cursor;
    std::optional<int> staged;
    std::optional<std::pair<int, int>> emphasis;
    // UpdateCandidates; an empty list hides the window.
    std::vector<Candidate> candidates;
    // UpdateCandidates: a negative highlight opens with no selection.
    int initialHighlight = 0;
    // UpdateCandidates and UpdateMessage.
    int anchorAt = 0;
    CandidateWindowOverrides options;
    // UpdateMessage: milliseconds until it retires; zero or less keeps it
    // up.
    int duration = 0;
    // Commit.
    Candidate candidate;
    // CommitCandidateAtIndex, relative to the page.
    int index = 0;
    // NavigateCandidates.
    std::string direction;
    bool wrapping = false;
    // EnterAssociatedMode: absent lets the host dictionary decide; an
    // explicit empty list commits the held text without associating.
    std::optional<std::vector<std::string>> followups;

    static EngineAction
    updateMarkedText(std::string marked,
                     std::optional<int> cursor = std::nullopt,
                     std::optional<int> staged = std::nullopt,
                     std::optional<std::pair<int, int>> emphasis =
                         std::nullopt) {
        EngineAction action(Kind::UpdateMarkedText);
        action.text = std::move(marked);
        action.cursor = cursor;
        action.staged = staged;
        action.emphasis = emphasis;
        return action;
    }
    static EngineAction
    updateCandidates(std::vector<Candidate> items, int initialHighlight = 0,
                     int anchorAt = 0,
                     CandidateWindowOverrides options = {}) {
        EngineAction action(Kind::UpdateCandidates);
        action.candidates = std::move(items);
        action.initialHighlight = initialHighlight;
        action.anchorAt = anchorAt;
        action.options = std::move(options);
        return action;
    }
    // Empty text withdraws a showing message and leaves candidates alone.
    static EngineAction updateMessage(std::string message, int anchorAt = 0,
                                      int duration = 0) {
        EngineAction action(Kind::UpdateMessage);
        action.text = std::move(message);
        action.anchorAt = anchorAt;
        action.duration = duration;
        return action;
    }
    // The session reports it to candidateConfirmed with index -1.
    static EngineAction commit(Candidate committed) {
        EngineAction action(Kind::Commit);
        action.candidate = std::move(committed);
        return action;
    }
    static EngineAction commit(std::string committed) {
        return commit(Candidate{std::move(committed), {}, {}});
    }
    static EngineAction commitSelectedCandidate() {
        return EngineAction(Kind::CommitSelectedCandidate);
    }
    static EngineAction commitCandidateAtIndex(int pageIndex) {
        EngineAction action(Kind::CommitCandidateAtIndex);
        action.index = pageIndex;
        return action;
    }
    static EngineAction navigateCandidates(std::string toward,
                                           bool wraps = false) {
        EngineAction action(Kind::NavigateCandidates);
        action.direction = std::move(toward);
        action.wrapping = wraps;
        return action;
    }
    static EngineAction resetContext() {
        return EngineAction(Kind::ResetContext);
    }
    static EngineAction flushStaged(std::string append = {}) {
        EngineAction action(Kind::FlushStaged);
        action.text = std::move(append);
        return action;
    }
    static EngineAction enterAssociatedMode(
        std::string heldText,
        std::optional<std::vector<std::string>> followups = std::nullopt) {
        EngineAction action(Kind::EnterAssociatedMode);
        action.text = std::move(heldText);
        action.followups = std::move(followups);
        return action;
    }
    static EngineAction beep() { return EngineAction(Kind::Beep); }
};

struct EngineHandleResult {
    bool isHandled = false;
    // Applied either way.
    std::vector<EngineAction> actions;

    static EngineHandleResult handled(std::vector<EngineAction> actions = {}) {
        return {true, std::move(actions)};
    }
    // The host layers its own behavior on top of the actions.
    static EngineHandleResult
    notHandled(std::vector<EngineAction> actions = {}) {
        return {false, std::move(actions)};
    }
};

// The session as one engine call finds it; valid for that call only.
struct EngineContext {
    const std::string &markedText;
    const std::string &stagedText;
    // The engine's own message the panel shows; empty when none.
    const std::string &message;
    bool isAssociating = false;
    // The client, to read from (surrounding text, program, capabilities);
    // what the engine changes goes through its actions, which keeps the
    // session's staged prefix and fcitx's focus-out commit in step.
    const fcitx::InputContext &inputContext;

    bool isComposing() const { return !markedText.empty(); }
};

struct CandidateWindowState {
    bool isVisible = false;
    CandidateWindowConfig configuration;
    // The candidates the index labels address; {0, 0} while none show.
    PageRange page;
};

// An engine's state for one input context, made by createState and handed
// to every call of that context's session.
class EngineState {
public:
    virtual ~EngineState() = default;
    // Whenever the session clears its composition state: an end through
    // resetContext, flushStaged or the host's commit, one the host drives
    // (see compositionEnded), and associated mode starting on the held text;
    // not an empty updateMarkedText. It runs as the session applies an
    // engine's actions, so what a call writes here for a new composition is
    // lost when its own actions end the current one. Keep it idempotent.
    virtual void reset() {}
};

struct ReverseCode {
    std::string code;
    std::string annotation;
};

// What every input method of the addon runs on: the JS engines through the
// QuickJS host, and engines written here against fcitx directly. Engines
// serve every input context at once; what belongs to one context lives in
// the EngineState it gets.
class InputEngine {
public:
    explicit InputEngine(std::string id) : id_(std::move(id)) {}
    virtual ~InputEngine() = default;
    InputEngine(const InputEngine &) = delete;
    InputEngine &operator=(const InputEngine &) = delete;

    // The engine folder's name, which the input method's name carries.
    const std::string &id() const { return id_; }

    // Null when a session cannot be set up on the engine.
    virtual std::unique_ptr<EngineState> createState() = 0;
    virtual void activate(EngineState &state) { FCITX_UNUSED(state); }
    virtual void deactivate(EngineState &state) { FCITX_UNUSED(state); }
    // The host ended the composition from outside the engine's own actions:
    // the session deactivating (focus loss, an input method switch, an
    // engine reload), a client reset, a key the host took for itself, a key
    // the engine declined.
    virtual void compositionEnded(EngineState &state) { FCITX_UNUSED(state); }

    virtual EngineHandleResult handleKey(const EngineContext &context,
                                         EngineState &state,
                                         const WebKeyEvent &key,
                                         const fcitx::Key &rawKey,
                                         const CandidateWindowState &window) = 0;
    // A key in associated mode that the window did not take. Not handled,
    // the host flushes the held text after the actions; an Escape-like key
    // stops there, any other key goes on to handleKey.
    virtual EngineHandleResult
    handleAssociatedKey(const EngineContext &context, EngineState &state,
                        const WebKeyEvent &key, const fcitx::Key &rawKey,
                        const CandidateWindowState &window) {
        FCITX_UNUSED(context);
        FCITX_UNUSED(state);
        FCITX_UNUSED(key);
        FCITX_UNUSED(rawKey);
        FCITX_UNUSED(window);
        return EngineHandleResult::notHandled();
    }
    // Asked while composing outside associated mode, for a key the window
    // did not take: true has the host flush the staged text first, so that
    // handleKey sees the key on a fresh composition. The engine's own
    // flushStaged would not do: its state reset, applied with the actions,
    // would undo the composition handleKey starts.
    virtual bool
    shouldFlushStagedBeforeHandling(const EngineContext &context,
                                    const EngineState &state,
                                    const WebKeyEvent &key,
                                    const CandidateWindowState &window) const {
        FCITX_UNUSED(context);
        FCITX_UNUSED(state);
        FCITX_UNUSED(key);
        FCITX_UNUSED(window);
        return false;
    }
    // The window confirmed `candidate`, at -1 for a commit action or a
    // suspended highlight. Not handled, the host commits the staged prefix
    // with it; outside associated mode, a single-character candidate instead
    // holds that text and opens associated mode when it has follow-ups.
    virtual EngineHandleResult
    candidateConfirmed(const EngineContext &context, EngineState &state,
                       const Candidate &candidate, int absoluteIndex,
                       const CandidateWindowState &window) {
        FCITX_UNUSED(context);
        FCITX_UNUSED(state);
        FCITX_UNUSED(candidate);
        FCITX_UNUSED(absoluteIndex);
        FCITX_UNUSED(window);
        return EngineHandleResult::notHandled();
    }
    virtual EngineHandleResult
    candidateSelectionChanged(const EngineContext &context, EngineState &state,
                              const Candidate &candidate, int absoluteIndex,
                              const CandidateWindowState &window) {
        FCITX_UNUSED(context);
        FCITX_UNUSED(state);
        FCITX_UNUSED(candidate);
        FCITX_UNUSED(absoluteIndex);
        FCITX_UNUSED(window);
        return EngineHandleResult::notHandled();
    }

    // Read whenever the session needs the base configuration: for each list
    // it opens, and for each call while no list shows. Keep it cheap.
    virtual CandidateWindowConfig windowConfiguration() const {
        return {};
    }
    // The engine's associatedModeIndexLabels; nullopt when it states none.
    virtual std::optional<AssociatedIndexLabels>
    associatedModeIndexLabels() const {
        return std::nullopt;
    }
    // The characters that begin one of the engine's codes, which the
    // associated-mode window's keys leave to typing (see
    // withAssociatedSelectionKeys); empty for an engine without codes.
    virtual std::string associatedSelectionKeyConflicts() const { return {}; }
    // Whether a committed character opens follow-ups from the host
    // dictionary.
    virtual bool associatedModeEnabled() const { return false; }
    virtual std::vector<std::string>
    associatedFollowups(const std::string &heldText) {
        FCITX_UNUSED(heldText);
        return {};
    }

    // The user's settings for the engine, as a session starts.
    virtual void applySettings(const EngineSettings &settings) {
        FCITX_UNUSED(settings);
    }

    // Held by every activated session and every Find Input Code lookup;
    // the engine may drop its reverse index once nothing holds it.
    virtual void incrementActive() {}
    virtual void decrementActive() {}

    // Find Input Code. prepareReverseLookup answers through onReady, possibly
    // before it returns, and gives a token for cancelReverseLookupWait.
    virtual uint64_t
    prepareReverseLookup(std::function<void(bool ready)> onReady) {
        onReady(false);
        return 0;
    }
    virtual void cancelReverseLookupWait(uint64_t token) { FCITX_UNUSED(token); }
    virtual std::vector<ReverseCode>
    reverseLookup(const std::string &character) {
        FCITX_UNUSED(character);
        return {};
    }
    // Ends the lookup session, dropping the reverse index.
    virtual void releaseReverseLookup() {}

private:
    std::string id_;
};

} // namespace MacishType::Fcitx5
