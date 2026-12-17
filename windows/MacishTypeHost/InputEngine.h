#pragma once

#include <any>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "MacishType/IndexLabels.h"
#include "MacishType/PageRange.h"

#include "../Common/HostLocale.h"
#include "../Common/WebKeyEvent.h"

namespace MacishType::Windows {

struct EngineUserSettings;

struct Candidate {
    std::string text;
    std::string annotation;
    // Opaque to the host: rides along unchanged to CandidateConfirmed and
    // CandidateSelectionChanged.
    std::any payload;
};

// Per-publish overrides of the engine's declared window configuration (the
// contract's updateCandidates options); an absent field keeps the base.
struct CandidateOptions {
    std::optional<int> pageSize;
    std::optional<std::string> indexLabels;
    std::optional<bool> vertical;
    std::optional<bool> handleNavigationKeys;
    std::optional<bool> handleIndexLabelKeys;
    std::optional<bool> indexLabelDigitsRequireShift;
};

// The contract's mutator vocabulary in declarative form.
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

    Kind kind;
    std::string text;
    std::vector<Candidate> candidates;
    // UpdateMarkedText options; all indices count grapheme clusters
    // (contract vocabulary). cursor omitted = end of text, and 0 is
    // distinct from omission; a negative staged stages the whole text.
    std::optional<int> cursor;
    std::optional<int> staged;
    std::optional<std::pair<int, int>> emphasis;
    // EnterAssociatedMode follow-ups; nullopt = host dictionary lookup.
    std::optional<std::vector<Candidate>> associatedCandidates;
    // UpdateCandidates and UpdateMessage options (contract vocabulary).
    int anchorAt = 0;
    // UpdateMessage: milliseconds until the message retires; 0 or less keeps
    // it up.
    int duration = 0;
    int initialHighlight = 0;
    CandidateOptions options;
    int index = -1;
    std::string direction;
    bool wrapping = false;
    bool append = false;

    static EngineAction
    UpdateMarkedText(std::string marked,
                     std::optional<int> cursor = std::nullopt,
                     std::optional<int> staged = std::nullopt,
                     std::optional<std::pair<int, int>> emphasis =
                         std::nullopt) {
        EngineAction action{Kind::UpdateMarkedText};
        action.text = std::move(marked);
        action.cursor = cursor;
        action.staged = staged;
        action.emphasis = emphasis;
        return action;
    }
    static EngineAction UpdateCandidates(std::vector<Candidate> items) {
        EngineAction action{Kind::UpdateCandidates};
        action.candidates = std::move(items);
        return action;
    }
    // A message takes the candidate list's place: empty text withdraws a
    // showing message and is a no-op while candidates show.
    static EngineAction UpdateMessage(std::string text, int anchorAt = 0,
                                      int duration = 0) {
        EngineAction action{Kind::UpdateMessage};
        action.text = std::move(text);
        action.anchorAt = anchorAt;
        action.duration = duration;
        return action;
    }
    // Carries the committed candidate in candidates[0]; the host reports it
    // to CandidateConfirmed with index -1.
    static EngineAction Commit(Candidate candidate) {
        EngineAction action{Kind::Commit};
        action.candidates.push_back(std::move(candidate));
        return action;
    }
    static EngineAction Commit(std::string text) {
        return Commit(Candidate{std::move(text), {}});
    }
    static EngineAction ResetContext() {
        return EngineAction{Kind::ResetContext};
    }
    static EngineAction FlushStaged(std::string append = {}) {
        EngineAction action{Kind::FlushStaged};
        action.text = std::move(append);
        return action;
    }
    // An explicit empty list commits heldText without associating.
    static EngineAction EnterAssociatedMode(
        std::string heldText,
        std::optional<std::vector<Candidate>> candidates = std::nullopt) {
        EngineAction action{Kind::EnterAssociatedMode};
        action.text = std::move(heldText);
        action.associatedCandidates = std::move(candidates);
        return action;
    }
    static EngineAction CommitSelectedCandidate() {
        return EngineAction{Kind::CommitSelectedCandidate};
    }
    static EngineAction CommitCandidateAtIndex(int index) {
        EngineAction action{Kind::CommitCandidateAtIndex};
        action.index = index;
        return action;
    }
    static EngineAction NavigateCandidates(std::string direction,
                                           bool wrapping = false) {
        EngineAction action{Kind::NavigateCandidates};
        action.direction = std::move(direction);
        action.wrapping = wrapping;
        return action;
    }
    static EngineAction Beep() { return EngineAction{Kind::Beep}; }
};

struct EngineHandleResult {
    bool handled = false;
    std::vector<EngineAction> actions;

    static EngineHandleResult Handled(std::vector<EngineAction> actions) {
        return {true, std::move(actions)};
    }
    static EngineHandleResult HandledEmpty() { return {true, {}}; }
    static EngineHandleResult NotHandled() { return {false, {}}; }
    // Fall back with mutators: the actions still apply, then the host
    // layers its default behavior on top of them.
    static EngineHandleResult NotHandled(std::vector<EngineAction> actions) {
        return {false, std::move(actions)};
    }
};

// Read-only snapshot of the session for one engine call.
struct EngineContext {
    std::string markedText;
    std::string stagedText;
    // The message shown in the candidate list's place; empty when none.
    std::string message;
    bool isComposing = false;
    bool isAssociating = false;
};

// The engine's own per-session state, created by InputEngine::CreateState
// and handed to every hook of that session. Engines that carry composing
// state between calls subclass this; the base serves engines that derive
// everything from the context.
class EngineState {
public:
    virtual ~EngineState() = default;
    // Fires on every composition end, teardown included; keep it
    // idempotent.
    virtual void Reset() {}
};

// Whether an engine can type, for the status the settings app shows. It
// follows the latest instance construction, so decisions read whether the
// module loaded and whether a session holds an instance instead; only a
// guess at a session not yet built goes by it.
struct EngineLoadStatus {
    enum class State {
        NotTried,
        Loaded,
        Failed,
    };
    State state = State::NotTried;
    // Why it failed (loading it, or constructing an instance); empty
    // otherwise.
    std::string error;

    bool operator==(const EngineLoadStatus &) const = default;
};

enum class NavigationDirection {
    Up,
    Down,
    Left,
    Right,
    Home,
    End,
    PageUp,
    PageDown,
    ItemForward,
    ItemBackward,
    PageForward,
    PageBackward,
};

// Effective candidate window behavior. The policy helpers live here so
// the session's key gate, the window, and the engines read one
// vocabulary.
struct CandidateWindowConfiguration {
    std::string indexLabels = "1234567890";
    int pageSize = 9;
    bool vertical = false;
    int fontSize = 14;
    bool handleNavigationKeys = true;
    bool handleIndexLabelKeys = true;
    // Digit labels answer to Shift plus the digit's physical key, and a
    // bare digit selects nothing.
    bool indexLabelDigitsRequireShift = false;
    // The window may offer the expanded (multi-column) view; when false,
    // Left/Right page instead of collapsing/expanding and Tab does nothing.
    bool expandable = true;
    // Panel-level text drawn with the candidate list; empty draws nothing.
    std::string prompt;

    // Page-relative index of the label the key selects, by the rule in
    // indexLabelPositionForKey.
    std::optional<int> CandidateIndexFor(const WebKeyEvent &event) const;
    // Whether the page's label slots include a digit that takes Shift.
    bool ShiftGatesDigitLabels() const;
};

// Contract vocabulary for `navigateCandidates` directions.
std::optional<NavigationDirection>
NavigationDirectionFor(std::string_view direction);

// The navigation a key asks of a window showing candidates, as the session
// dispatches it and navigationIntent hands it to engines: the shared rule
// (navigationIntent in WebKeyEvent.h) with every direction wrapping, less
// Tab, which toggles the expanded view.
std::optional<NavigationIntent> NavigationIntentFor(const WebKeyEvent &event);

struct CandidateWindowState {
    bool isVisible = false;
    CandidateWindowConfiguration configuration;
    // The candidates the index labels address; {0, 0} while no candidates show.
    PageRange page;
};

// One of the engine's own items in the input method's menu (the contract's
// manifest menu) as it stands when the menu opens: hidden items are left
// out, and dividers come as declared.
struct EngineMenuItem {
    // A line between groups; the fields below are unused.
    bool divider = false;
    std::string key;
    std::string label;
    bool on = false;
    bool enabled = true;
};

// An input code that types a looked-up character, with an optional short
// label shown dimmed beside it (the contract's ReverseCode).
struct ReverseCode {
    std::string code;
    std::string annotation;
};

// The native engine interface: single-layer HandleKey returning a
// declarative action list. Engines are singletons and per-session state
// lives in the EngineState they create; the session serializes
// Activate/Deactivate, and the candidate window owns paging and
// selection.
class InputEngine {
public:
    virtual ~InputEngine() = default;

    virtual std::string Id() const = 0;

    // Badge text for status surfaces: one CJK glyph or up to two Latin
    // letters (the engines contract's label vocabulary).
    virtual std::string Label() const = 0;

    // The name menus and tooltips spell out (the contract's manifest
    // name), resolved against the host's preferred languages -- which an
    // engine that has any receives when it is constructed.
    virtual std::string Name() const { return Label(); }

    // An engine that loads lazily reports how loading and its last
    // instance went; one built into the host is loaded from the start.
    virtual EngineLoadStatus LoadStatus() const {
        return {EngineLoadStatus::State::Loaded};
    }
    // Loads a lazily loading engine unless it is loaded already or failed
    // to; returns whether it is loaded.
    virtual bool EnsureLoaded() { return true; }

    // The window configuration the engine declares (the contract's manifest
    // candidateWindow block), engine writes included. A session reads it
    // afresh each time, so a write applies from the next list; a publish's
    // options layer on top.
    virtual CandidateWindowConfiguration WindowConfiguration() const {
        return {};
    }

    // The engine's preference for the associated-mode window's keys (the
    // contract's associatedModeIndexLabels), which the user's setting can
    // override; nullopt when it states none. Taken like WindowConfiguration.
    virtual std::optional<AssociatedIndexLabels>
    AssociatedModeIndexLabels() const {
        return std::nullopt;
    }

    // The characters that begin one of the engine's codes, which the
    // associated-mode window's keys leave to typing (see
    // withAssociatedSelectionKeys); empty for an engine without codes.
    // Taken like WindowConfiguration.
    virtual std::string AssociatedSelectionKeyConflicts() const { return {}; }

    // The candidate text size the engine sets (the contract's fontSize),
    // which wins over the user's; nullopt when it sets none. Taken like
    // WindowConfiguration, whose own fontSize it replaces.
    virtual std::optional<int> CandidateFontSize() const {
        return std::nullopt;
    }

    virtual std::unique_ptr<EngineState> CreateState() {
        return std::make_unique<EngineState>();
    }
    // Whether `state` holds what the engine types with; false for a session
    // whose setup failed.
    virtual bool HasInstance(const EngineState &) const { return true; }

    virtual void Activate(EngineState &state) { (void)state; }
    virtual void Deactivate(EngineState &state) { (void)state; }

    virtual EngineHandleResult HandleKey(const EngineContext &context,
                                         EngineState &state,
                                         const WebKeyEvent &event,
                                         const CandidateWindowState &window) = 0;

    // Called in associated mode for keys the candidate window did not
    // handle. Handled stops the key. On NotHandled the session flushes the
    // held text after the returned actions; an Escape-like key stops there,
    // and any other key goes on to HandleKey.
    virtual EngineHandleResult
    HandleAssociatedKey(const EngineContext &context, EngineState &state,
                        const WebKeyEvent &event,
                        const CandidateWindowState &window) {
        (void)context;
        (void)state;
        (void)event;
        (void)window;
        return EngineHandleResult::NotHandled();
    }

    // The host ended the composition from outside the engine's own
    // actions: an in-app termination (focus loss, mouse click elsewhere)
    // or session teardown. Clear the session's composing state; the
    // teardown path can fire with nothing composing, so keep it
    // idempotent.
    virtual void CompositionEnded(EngineState &state) { (void)state; }

    // Language key for host data tables (the contract's intendedLanguage).
    virtual std::string IntendedLanguage() const { return c_HostLanguage; }

    // Whether a committed single character may open the associated-mode
    // window from the host dictionary (the contract's
    // enableAssociatedMode setting). Read as a session activates.
    virtual bool AssociatedModeEnabled() const { return false; }

    // Whether the engine offers the host's full-width mode (the contract's
    // fullwidthInput capability). Read on every key.
    virtual bool FullwidthInput() const { return false; }
    // Whether a session built now would type, going by the latest load or
    // instance attempt: a session without an instance lets every key through
    // as typed, so the modes the engine offers do not work there either.
    bool WouldType() const {
        return LoadStatus().state != EngineLoadStatus::State::Failed;
    }
    // Whether the full-width mode would work in a session built now.
    bool FullwidthAvailable() const { return FullwidthInput() && WouldType(); }

    // The engine's outputToSimplified capability as declared; nullopt
    // leaves the language gate to decide.
    virtual std::optional<bool> OutputToSimplifiedDeclared() const {
        return std::nullopt;
    }

    // The user turned the toggle `key` over from the host side (the
    // contract's togglechange); the engine's own writes never come here.
    virtual void ToggleChanged(const std::string &key) { (void)key; }
    // The keys of the full-width mode and of Simplified Chinese output (the
    // contract's manifest.toggle).
    static constexpr char c_FullwidthToggleKey[] = "fullwidthInput";
    static constexpr char c_OutputToSimplifiedToggleKey[] =
        "outputToSimplified";

    // The engine's own items for the input method's menu, read each time
    // it opens; none until the engine is loaded.
    virtual std::vector<EngineMenuItem> MenuItems() const { return {}; }
    // The user turned item `key` to `on` from the menu (the contract's
    // menuchange); nothing happens if it is so already.
    virtual void SetMenuItem(const std::string &key, bool on) {
        (void)key;
        (void)on;
    }

    // Whether Find Input Code can look characters up in the engine (the
    // contract's reverseLookup capability). The rest of the lookup functions
    // are called only where it can, on a loaded engine;
    // CancelReverseLookupWait on one that is not, too.
    virtual bool ReverseLookup() const { return false; }
    // Readies the engine's codes by character and answers through `onReady`,
    // possibly before it returns, whether lookups can run; the token names
    // the wait for CancelReverseLookupWait, and 0 none.
    virtual uint64_t
    PrepareReverseLookup(std::function<void(bool ready)> onReady) {
        onReady(true);
        return 0;
    }
    // Drops the wait without its answer.
    virtual void CancelReverseLookupWait(uint64_t token) { (void)token; }
    // Every code that types `character`, one grapheme cluster, matched code
    // point for code point.
    virtual std::vector<ReverseCode>
    ReverseLookupCodes(const std::string &character) {
        (void)character;
        return {};
    }
    // Keeps what a prepare readied, as a running session does, until the
    // matching release; it goes a while after nothing keeps it any more.
    virtual void HoldReverseLookup() {}
    virtual void ReleaseReverseLookup() {}
    // Takes an engine loaded for a lookup alone back to never tried. Every
    // session on the engine must be gone first.
    virtual void UnloadAfterLookup() {}

    // The user's settings for this engine, given whenever they change.
    // They reach a session as it activates, never one already running.
    virtual void ApplyUserSettings(const EngineUserSettings &settings) {
        (void)settings;
    }
    // Hands a loaded engine the latest settings while no session runs on
    // it, for what reads them between sessions (the menu's conditions).
    virtual void ApplySettingsWhileIdle() {}

    // The window confirmed a candidate (index key, Enter, mouse click);
    // a null candidate (index -1) is a suspended highlight's empty
    // commit. NotHandled = the host layers its default commit on the
    // returned actions.
    virtual EngineHandleResult
    CandidateConfirmed(const EngineContext &context, EngineState &state,
                       const Candidate *candidate, int absoluteIndex,
                       const CandidateWindowState &window) {
        (void)context;
        (void)state;
        (void)candidate;
        (void)absoluteIndex;
        (void)window;
        return EngineHandleResult::NotHandled();
    }

    // The window's selection moved (navigation, hover) or a publish
    // declared its initial highlight. NotHandled = no host reaction; the
    // returned actions apply either way.
    virtual EngineHandleResult
    CandidateSelectionChanged(const EngineContext &context, EngineState &state,
                              const Candidate &candidate, int absoluteIndex,
                              const CandidateWindowState &window) {
        (void)context;
        (void)state;
        (void)candidate;
        (void)absoluteIndex;
        (void)window;
        return EngineHandleResult::NotHandled();
    }
};

} // namespace MacishType::Windows
