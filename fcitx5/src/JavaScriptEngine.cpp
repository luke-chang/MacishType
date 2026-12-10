#include "JavaScriptEngine.h"

#include <type_traits>
#include <utility>
#include <variant>

#include <fcitx-utils/macros.h>

#include <MacishType/EngineActions.h>
#include <MacishType/EventData.h>
#include <MacishType/QjsUtil.h>

#include "EngineSettings.h"

namespace MacishType::Fcitx5 {

namespace {

// What Candidate::payload holds for a JS candidate.
using JsPayload = std::shared_ptr<Qjs::Value>;

class JsEngineState final : public EngineState {
public:
    JsEngineState(JsEngineHost &host, uint64_t instanceId)
        : host_(host), instanceId_(instanceId) {}
    ~JsEngineState() override { host_.destroyInstance(instanceId_); }
    JsEngineState(const JsEngineState &) = delete;
    JsEngineState &operator=(const JsEngineState &) = delete;

    uint64_t instanceId() const { return instanceId_; }

private:
    JsEngineHost &host_;
    uint64_t instanceId_;
};

uint64_t instanceIdOf(const EngineState &state) {
    return static_cast<const JsEngineState &>(state).instanceId();
}

Candidate toCandidate(ActionCandidate candidate) {
    Candidate converted{std::move(candidate.text),
                        std::move(candidate.annotation), {}};
    if (candidate.hasPayload()) {
        converted.payload =
            std::make_shared<Qjs::Value>(std::move(candidate.payload));
    }
    return converted;
}

EngineAction toEngineAction(DecodedAction decoded) {
    return std::visit(
        [](auto &&action) -> EngineAction {
            using T = std::decay_t<decltype(action)>;
            if constexpr (std::is_same_v<T, UpdateMarkedTextAction>) {
                return EngineAction::updateMarkedText(
                    std::move(action.text), action.cursor, action.staged,
                    action.emphasis);
            } else if constexpr (std::is_same_v<T, UpdateCandidatesAction>) {
                std::vector<Candidate> items;
                items.reserve(action.items.size());
                for (ActionCandidate &item : action.items) {
                    items.push_back(toCandidate(std::move(item)));
                }
                return EngineAction::updateCandidates(
                    std::move(items), action.initialHighlight,
                    action.anchorAt, std::move(action.window));
            } else if constexpr (std::is_same_v<T, UpdateMessageAction>) {
                return EngineAction::updateMessage(
                    std::move(action.text), action.anchorAt, action.duration);
            } else if constexpr (std::is_same_v<T, CommitAction>) {
                return EngineAction::commit(
                    toCandidate(std::move(action.candidate)));
            } else if constexpr (std::is_same_v<T, CommitSelectedAction>) {
                return EngineAction::commitSelectedCandidate();
            } else if constexpr (std::is_same_v<T, CommitAtIndexAction>) {
                return EngineAction::commitCandidateAtIndex(action.index);
            } else if constexpr (std::is_same_v<T, NavigateAction>) {
                return EngineAction::navigateCandidates(
                    std::move(action.direction), action.wrapping);
            } else if constexpr (std::is_same_v<T, ResetAction>) {
                return EngineAction::resetContext();
            } else if constexpr (std::is_same_v<T, FlushStagedAction>) {
                return EngineAction::flushStaged(std::move(action.append));
            } else if constexpr (std::is_same_v<T, EnterAssociatedAction>) {
                return EngineAction::enterAssociatedMode(
                    std::move(action.heldText), std::move(action.candidates));
            } else {
                static_assert(std::is_same_v<T, BeepAction>);
                return EngineAction::beep();
            }
        },
        std::move(decoded));
}

} // namespace

std::unique_ptr<JavaScriptEngine>
JavaScriptEngine::load(JsEngineHost::LoadParams params) {
    auto host = JsEngineHost::load(std::move(params));
    if (!host) {
        return nullptr;
    }
    return std::unique_ptr<JavaScriptEngine>(
        new JavaScriptEngine(std::move(host)));
}

JavaScriptEngine::JavaScriptEngine(std::unique_ptr<JsEngineHost> host)
    : InputEngine(host->engineId()), host_(std::move(host)) {}

std::unique_ptr<EngineState> JavaScriptEngine::createState() {
    uint64_t instanceId = host_->createInstance();
    if (instanceId == 0) {
        return nullptr;
    }
    return std::make_unique<JsEngineState>(*host_, instanceId);
}

// Lifecycle hooks receive no event, so they run without an action handler.
void JavaScriptEngine::activate(EngineState &state) {
    host_->invokeHook(instanceIdOf(state), "activate", JS_UNDEFINED);
}

void JavaScriptEngine::deactivate(EngineState &state) {
    host_->invokeHook(instanceIdOf(state), "deactivate", JS_UNDEFINED);
}

void JavaScriptEngine::compositionEnded(EngineState &state) {
    host_->invokeHook(instanceIdOf(state), "compositionEnded", JS_UNDEFINED);
}

EngineHandleResult
JavaScriptEngine::handleKey(const EngineContext &context, EngineState &state,
                            const WebKeyEvent &key, const fcitx::Key &rawKey,
                            const CandidateWindowState &window) {
    FCITX_UNUSED(rawKey);
    return invokeHook("handleKey", state,
                      makeEvent(context, &key, nullptr, -1, window));
}

std::optional<EngineHandleResult> JavaScriptEngine::handleAssociatedKey(
    const EngineContext &context, EngineState &state, const WebKeyEvent &key,
    const fcitx::Key &rawKey, const CandidateWindowState &window) {
    FCITX_UNUSED(rawKey);
    if (!host_->instanceHasHook(instanceIdOf(state), "handleAssociatedKey")) {
        return std::nullopt;
    }
    return invokeHook("handleAssociatedKey", state,
                      makeEvent(context, &key, nullptr, -1, window));
}

EngineHandleResult JavaScriptEngine::candidateConfirmed(
    const EngineContext &context, EngineState &state,
    const Candidate &candidate, int absoluteIndex,
    const CandidateWindowState &window) {
    return invokeHook(
        "candidateConfirmed", state,
        makeEvent(context, nullptr, &candidate, absoluteIndex, window));
}

EngineHandleResult JavaScriptEngine::candidateSelectionChanged(
    const EngineContext &context, EngineState &state,
    const Candidate &candidate, int absoluteIndex,
    const CandidateWindowState &window) {
    return invokeHook(
        "candidateSelectionChanged", state,
        makeEvent(context, nullptr, &candidate, absoluteIndex, window));
}

CandidateWindowConfig JavaScriptEngine::windowConfiguration() const {
    return resolvedCandidateWindowConfig(*host_);
}

std::optional<AssociatedIndexLabels>
JavaScriptEngine::associatedModeIndexLabels() const {
    return declaredAssociatedIndexLabels(*host_);
}

bool JavaScriptEngine::associatedModeEnabled() const {
    return host_->associatedModeEnabled();
}

std::vector<std::string>
JavaScriptEngine::associatedFollowups(const std::string &heldText) {
    return host_->associatedFollowups(heldText);
}

void JavaScriptEngine::applySettings(const EngineSettings &settings) {
    host_->updateSettings(settings.valuesToJson());
    host_->setAssociatedModeEnabled(settings.associatedModeEnabled());
    host_->setLayoutVertical(settings.layoutVertical());
}

void JavaScriptEngine::incrementActive() { host_->incrementActive(); }

void JavaScriptEngine::decrementActive() { host_->decrementActive(); }

uint64_t JavaScriptEngine::prepareReverseLookup(
    std::function<void(bool ready)> onReady) {
    return host_->prepareReverseLookup(std::move(onReady));
}

void JavaScriptEngine::cancelReverseLookupWait(uint64_t token) {
    host_->cancelReverseLookupWait(token);
}

std::vector<ReverseCode>
JavaScriptEngine::reverseLookup(const std::string &character) {
    std::vector<ReverseCode> codes;
    for (auto &code : host_->reverseLookup(character)) {
        codes.push_back({std::move(code.code), std::move(code.annotation)});
    }
    return codes;
}

void JavaScriptEngine::releaseReverseLookup() {
    host_->releaseReverseLookup();
}

EngineHandleResult JavaScriptEngine::invokeHook(const char *hook,
                                                EngineState &state,
                                                JSValue event) {
    std::vector<EngineAction> actions;
    JsEngineHost::ScopedActionHandler handler(
        *host_, [this, &actions](const std::string &name, int argc,
                                 JSValueConst *argv) {
            if (auto decoded =
                    decodeAction(host_->context(), id(), name, argc, argv)) {
                actions.push_back(toEngineAction(std::move(*decoded)));
            }
        });
    bool handled =
        host_->invokeHook(instanceIdOf(state), hook, event).value_or(false);
    return {handled, std::move(actions)};
}

JSValue JavaScriptEngine::makeEvent(const EngineContext &context,
                                    const WebKeyEvent *key,
                                    const Candidate *candidate,
                                    int absoluteIndex,
                                    const CandidateWindowState &window) {
    EventStaging staging{context.markedText,  context.stagedText,
                         context.message,     context.isAssociating,
                         window.isVisible,    window.page};
    ActionCandidate confirming;
    const ActionCandidate *confirmingPtr = nullptr;
    if (candidate != nullptr) {
        confirming.text = candidate->text;
        confirming.annotation = candidate->annotation;
        if (const auto *payload =
                std::any_cast<JsPayload>(&candidate->payload)) {
            confirming.payload = (*payload)->dup();
        }
        confirmingPtr = &confirming;
    }
    return host_->makeEvent(staging, key, confirmingPtr, absoluteIndex,
                            window.configuration);
}

} // namespace MacishType::Fcitx5
