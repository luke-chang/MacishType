#include "MacishType/EngineActions.h"

#include <cstdint>
#include <utility>

#include "MacishType/Log.h"
#include "MacishType/Watchdog.h"

namespace MacishType {

namespace {

// An engine can hand over a sparse JS array whose `length` is up to
// UINT32_MAX while holding no elements; the loops that materialize such
// arrays run in a native callback the JS watchdog cannot interrupt, so cap
// the count. No real candidate or associated-word list approaches this
// bound.
constexpr uint32_t kMaxListItems = 100000;

// The contract's candidate shape: {candidate, annotation?, payload?}, or
// any other value as the candidate's text.
ActionCandidate candidateFromValue(JSContext *ctx, JSValueConst value) {
    ActionCandidate candidate;
    if (!JS_IsObject(value)) {
        candidate.text = Qjs::optionalText(ctx, value);
        return candidate;
    }
    candidate.text = Qjs::textProperty(ctx, value, "candidate");
    candidate.annotation = Qjs::textProperty(ctx, value, "annotation");
    candidate.payload = Qjs::property(ctx, value, "payload");
    return candidate;
}

// How many elements of `array` to read: its length under the cap, the
// truncation logged.
uint32_t cappedListLength(JSContext *ctx, JSValueConst array,
                          std::string_view engineId, const char *what) {
    uint32_t count = Qjs::arrayLength(ctx, array);
    if (count > kMaxListItems) {
        MACISHTYPE_NOTICE() << engineId << ": " << what
                            << " list truncated from " << count << " to "
                            << kMaxListItems;
        count = kMaxListItems;
    }
    return count;
}

// decodeAction's reads. `mark` was made as they began: a list is read no
// further once it tells of an interruption.
std::optional<DecodedAction> readAction(JSContext *ctx,
                                        std::string_view engineId,
                                        std::string_view name, int argc,
                                        JSValueConst *argv,
                                        const Watchdog::Mark &mark) {
    if (name == "updateMarkedText") {
        UpdateMarkedTextAction action;
        action.text = Qjs::textArgument(ctx, argc, argv, 0);
        if (argc >= 2 && JS_IsObject(argv[1])) {
            action.cursor = Qjs::intProperty(ctx, argv[1], "cursor");
            action.staged = Qjs::intProperty(ctx, argv[1], "staged");
            Qjs::Value emphasis = Qjs::property(ctx, argv[1], "emphasis");
            if (JS_IsObject(emphasis.get())) {
                auto start = Qjs::intProperty(ctx, emphasis.get(), "start");
                auto end = Qjs::intProperty(ctx, emphasis.get(), "end");
                if (start && end && *end > *start) {
                    action.emphasis = std::make_pair(*start, *end);
                }
            }
        }
        return action;
    }
    if (name == "updateCandidates") {
        UpdateCandidatesAction action;
        if (argc >= 1 && JS_IsArray(argv[0])) {
            uint32_t count =
                cappedListLength(ctx, argv[0], engineId, "candidate");
            action.items.reserve(count);
            for (uint32_t i = 0; i < count && !mark.interrupted(); i++) {
                Qjs::Value item = Qjs::element(ctx, argv[0], i);
                action.items.push_back(candidateFromValue(ctx, item.get()));
            }
        }
        if (argc >= 2 && JS_IsObject(argv[1])) {
            action.initialHighlight =
                Qjs::intProperty(ctx, argv[1], "initialHighlight").value_or(0);
            action.anchorAt =
                Qjs::intProperty(ctx, argv[1], "anchorAt").value_or(0);
            if (auto pageSize = Qjs::numberProperty(ctx, argv[1], "pageSize");
                pageSize && isValidPageSize(*pageSize)) {
                action.window.pageSize = static_cast<int>(*pageSize);
            }
            if (auto labels = Qjs::stringProperty(ctx, argv[1], "indexLabels");
                labels && isValidIndexLabels(*labels)) {
                action.window.indexLabels = std::move(labels);
            }
            if (auto direction =
                    Qjs::stringProperty(ctx, argv[1], "layoutDirection");
                direction && isValidLayoutDirection(*direction)) {
                action.window.vertical = *direction == "vertical";
            }
            action.window.handleNavigationKeys =
                Qjs::boolProperty(ctx, argv[1], "handleNavigationKeys");
            action.window.handleIndexLabelKeys =
                Qjs::boolProperty(ctx, argv[1], "handleIndexLabelKeys");
            action.window.indexLabelDigitsRequireShift =
                Qjs::boolProperty(ctx, argv[1], "indexLabelDigitsRequireShift");
        }
        return action;
    }
    if (name == "updateMessage") {
        UpdateMessageAction action;
        action.text = Qjs::textArgument(ctx, argc, argv, 0);
        if (argc >= 2 && JS_IsObject(argv[1])) {
            action.anchorAt =
                Qjs::intProperty(ctx, argv[1], "anchorAt").value_or(0);
            action.duration =
                Qjs::intProperty(ctx, argv[1], "duration").value_or(0);
        }
        return action;
    }
    if (name == "commit") {
        CommitAction action;
        if (argc >= 1) {
            action.candidate = candidateFromValue(ctx, argv[0]);
        }
        return action;
    }
    if (name == "commitSelectedCandidate") {
        return CommitSelectedAction{};
    }
    if (name == "commitCandidateAtIndex") {
        // A non-number is a no-op, like an index off the page.
        if (argc >= 1) {
            if (auto index = Qjs::intValue(ctx, argv[0])) {
                return CommitAtIndexAction{*index};
            }
        }
        return std::nullopt;
    }
    if (name == "navigateCandidates") {
        NavigateAction action;
        if (argc >= 1) {
            action.direction = Qjs::toString(ctx, argv[0]);
        }
        if (argc >= 2 && JS_IsObject(argv[1])) {
            action.wrapping =
                Qjs::boolProperty(ctx, argv[1], "wrapping").value_or(false);
        }
        return action;
    }
    if (name == "resetContext") {
        return ResetAction{};
    }
    if (name == "flushStaged") {
        FlushStagedAction action;
        action.append = Qjs::textArgument(ctx, argc, argv, 0);
        return action;
    }
    if (name == "enterAssociatedMode") {
        EnterAssociatedAction action;
        action.heldText = Qjs::textArgument(ctx, argc, argv, 0);
        if (argc >= 2 && JS_IsArray(argv[1])) {
            uint32_t count =
                cappedListLength(ctx, argv[1], engineId, "associated");
            auto &candidates = action.candidates.emplace();
            candidates.reserve(count);
            for (uint32_t i = 0; i < count && !mark.interrupted(); i++) {
                Qjs::Value item = Qjs::element(ctx, argv[1], i);
                candidates.push_back(Qjs::optionalText(ctx, item.get()));
            }
        }
        return action;
    }
    if (name == "beep") {
        return BeepAction{};
    }
    MACISHTYPE_NOTICE() << engineId << ": unknown mutator ignored: " << name;
    return std::nullopt;
}

} // namespace

std::optional<DecodedAction> decodeAction(JSContext *ctx,
                                          std::string_view engineId,
                                          std::string_view name, int argc,
                                          JSValueConst *argv) {
    // An argument read that the time limit interrupted reads as absent, which
    // is not what the engine passed.
    const Watchdog::Mark mark(ctx);
    std::optional<DecodedAction> action =
        readAction(ctx, engineId, name, argc, argv, mark);
    if (mark.interrupted()) {
        MACISHTYPE_NOTICE() << engineId << ": " << name
                            << " ignored, the time limit interrupted its "
                               "arguments";
        return std::nullopt;
    }
    return action;
}

} // namespace MacishType
