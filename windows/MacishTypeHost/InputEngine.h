#pragma once

#include <string>
#include <vector>

#include "../Common/WebKeyEvent.h"

namespace MacishType::Windows {

struct Candidate {
    std::string text;
    std::string annotation;
};

// The contract's mutator vocabulary in declarative form.
struct EngineAction {
    enum class Kind {
        UpdateMarkedText,
        UpdateCandidates,
        Commit,
        CommitSelectedCandidate,
        CommitCandidateAtIndex,
        NavigateCandidates,
        ResetContext,
        FlushStaged,
        EnterAssociatedMode,
    };

    Kind kind;
    std::string text;
    std::vector<Candidate> candidates;
    // UpdateCandidates options (contract vocabulary).
    int anchorAt = 0;
    int initialHighlight = 0;
    int index = -1;
    std::string direction;
    bool append = false;

    static EngineAction UpdateMarkedText(std::string marked) {
        EngineAction action{Kind::UpdateMarkedText};
        action.text = std::move(marked);
        return action;
    }
    static EngineAction UpdateCandidates(std::vector<Candidate> items) {
        EngineAction action{Kind::UpdateCandidates};
        action.candidates = std::move(items);
        return action;
    }
    static EngineAction Commit(std::string text) {
        EngineAction action{Kind::Commit};
        action.text = std::move(text);
        return action;
    }
    static EngineAction ResetContext() {
        return EngineAction{Kind::ResetContext};
    }
};

struct EngineHandleResult {
    bool handled = false;
    std::vector<EngineAction> actions;

    static EngineHandleResult Handled(std::vector<EngineAction> actions) {
        return {true, std::move(actions)};
    }
    static EngineHandleResult HandledEmpty() { return {true, {}}; }
    static EngineHandleResult NotHandled() { return {false, {}}; }
};

// Read-only, call-scoped view of the session for the engine.
struct EngineContext {
    const std::string &markedText;
    bool isComposing = false;
};

struct CandidateWindowState {
    bool isVisible = false;
};

// The native engine interface: single-layer HandleKey returning a
// declarative action list. Engines are singletons; the session serializes
// Activate/Deactivate, and the candidate window owns paging and
// selection.
class InputEngine {
public:
    virtual ~InputEngine() = default;

    virtual std::string Id() const = 0;

    virtual void Activate() {}
    virtual void Deactivate() {}

    virtual EngineHandleResult HandleKey(const EngineContext &context,
                                         const WebKeyEvent &event,
                                         const CandidateWindowState &window) = 0;

    // The window confirmed `candidate` (index key, Enter, mouse click).
    // NotHandled = the session commits the candidate's text as-is.
    virtual EngineHandleResult
    CandidateConfirmed(const EngineContext &context,
                       const Candidate &candidate) {
        (void)context;
        (void)candidate;
        return EngineHandleResult::NotHandled();
    }

    // The window's selection moved (navigation, hover). NotHandled = no
    // reaction; a handled result's actions render like any other.
    virtual EngineHandleResult
    CandidateSelectionChanged(const EngineContext &context,
                              const Candidate &candidate,
                              int absoluteIndex) {
        (void)context;
        (void)candidate;
        (void)absoluteIndex;
        return EngineHandleResult::NotHandled();
    }
};

} // namespace MacishType::Windows
