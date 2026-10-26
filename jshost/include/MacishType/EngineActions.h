#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <quickjs.h>

#include "MacishType/EventData.h"
#include "MacishType/QjsUtil.h"

namespace MacishType {

// The event-object mutators (updateCandidates, commit, ...) as typed
// actions, decoded by the argument-reading rules every host shares. A
// platform session queues them during a hook and applies them after it
// returns.

// A candidate as the engine published it; payload is undefined when absent
// (null counts as a payload).
struct ActionCandidate {
    std::string text;
    std::string annotation;
    Qjs::Value payload;

    bool hasPayload() const { return !payload.isUndefined(); }
};

// Indices count grapheme clusters. cursor omitted = end of text; a negative
// staged stages the whole text; emphasis is [start, end).
struct UpdateMarkedTextAction {
    std::string text;
    std::optional<int> cursor;
    std::optional<int> staged;
    std::optional<std::pair<int, int>> emphasis;
};

// The per-publish candidate window options that passed validation; an
// absent field keeps the session's base configuration.
struct CandidateWindowOverrides {
    std::optional<int> pageSize;
    std::optional<std::string> indexLabels;
    std::optional<bool> vertical;
    std::optional<bool> handleNavigationKeys;
    std::optional<bool> handleIndexLabelKeys;
    std::optional<bool> indexLabelDigitsRequireShift;
};

// Empty items hide the window. initialHighlight and anchorAt carry the
// contract defaults when the engine gave none; a negative initialHighlight
// opens with no selection.
struct UpdateCandidatesAction {
    std::vector<ActionCandidate> items;
    int initialHighlight = 0;
    int anchorAt = 0;
    CandidateWindowOverrides window;
};

// duration in milliseconds; zero or negative keeps the message up.
struct UpdateMessageAction {
    std::string text;
    int anchorAt = 0;
    int duration = 0;
};

struct CommitAction {
    ActionCandidate candidate;
};

struct CommitSelectedAction {};

struct CommitAtIndexAction {
    int index = 0;
};

struct NavigateAction {
    std::string direction;
    bool wrapping = false;
};

struct ResetAction {};

struct FlushStagedAction {
    std::string append;
};

// candidates absent = the host dictionary decides; an explicit empty list
// commits the held text without associating.
struct EnterAssociatedAction {
    std::string heldText;
    std::optional<std::vector<std::string>> candidates;
};

struct BeepAction {};

using DecodedAction =
    std::variant<UpdateMarkedTextAction, UpdateCandidatesAction,
                 UpdateMessageAction, CommitAction, CommitSelectedAction,
                 CommitAtIndexAction, NavigateAction, ResetAction,
                 FlushStagedAction, EnterAssociatedAction, BeepAction>;

// One mutator call as the typed action it means. nullopt: an unknown
// mutator (logged against `engineId`) or a call that is a no-op by the
// reading rules (commitCandidateAtIndex without a number).
std::optional<DecodedAction> decodeAction(JSContext *ctx,
                                          std::string_view engineId,
                                          std::string_view name, int argc,
                                          JSValueConst *argv);

// Lays a publish's overrides over a resolved window configuration.
void applyCandidateWindowOverrides(CandidateWindowConfig &config,
                                   const CandidateWindowOverrides &overrides);

} // namespace MacishType
