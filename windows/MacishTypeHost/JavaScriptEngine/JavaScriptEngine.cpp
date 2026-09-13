#include "JavaScriptEngine.h"

#include <any>
#include <cctype>
#include <cmath>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

#include "MacishType/EngineActions.h"
#include "MacishType/EventData.h"
#include "MacishType/QjsUtil.h"

#include "../../Common/Log.h"
#include "EngineSettingsValues.h"
#include "JsEngineState.h"

namespace MacishType::Windows {

namespace {

// What Candidate::payload holds for a JS candidate.
using JsPayload = std::shared_ptr<Qjs::Value>;

Candidate ToCandidate(MacishType::ActionCandidate candidate) {
    Candidate converted{std::move(candidate.text),
                        std::move(candidate.annotation), {}};
    if (candidate.hasPayload()) {
        converted.payload =
            std::make_shared<Qjs::Value>(std::move(candidate.payload));
    }
    return converted;
}

// The host's form of an action jshost decoded; nullopt for one this
// host does not carry out.
std::optional<EngineAction>
ToEngineAction(MacishType::DecodedAction decoded) {
    return std::visit(
        [](auto &&action) -> std::optional<EngineAction> {
            using T = std::decay_t<decltype(action)>;
            if constexpr (std::is_same_v<T,
                                         MacishType::UpdateMarkedTextAction>) {
                return EngineAction::UpdateMarkedText(
                    std::move(action.text), action.cursor, action.staged,
                    action.emphasis);
            } else if constexpr (std::is_same_v<
                                     T, MacishType::UpdateCandidatesAction>) {
                std::vector<Candidate> items;
                items.reserve(action.items.size());
                for (MacishType::ActionCandidate &item : action.items) {
                    items.push_back(ToCandidate(std::move(item)));
                }
                EngineAction converted =
                    EngineAction::UpdateCandidates(std::move(items));
                converted.anchorAt = action.anchorAt;
                converted.initialHighlight = action.initialHighlight;
                MacishType::CandidateWindowOverrides &window = action.window;
                converted.options = {window.pageSize,
                                     std::move(window.indexLabels),
                                     window.handleNavigationKeys,
                                     window.handleIndexLabelKeys,
                                     window.indexLabelDigitsRequireShift};
                return converted;
            } else if constexpr (std::is_same_v<
                                     T, MacishType::UpdateMessageAction>) {
                return EngineAction::UpdateMessage(std::move(action.text),
                                                   action.anchorAt);
            } else if constexpr (std::is_same_v<T, MacishType::CommitAction>) {
                return EngineAction::Commit(
                    ToCandidate(std::move(action.candidate)));
            } else if constexpr (std::is_same_v<
                                     T, MacishType::CommitSelectedAction>) {
                return EngineAction::CommitSelectedCandidate();
            } else if constexpr (std::is_same_v<
                                     T, MacishType::CommitAtIndexAction>) {
                return EngineAction::CommitCandidateAtIndex(action.index);
            } else if constexpr (std::is_same_v<T,
                                                MacishType::NavigateAction>) {
                return EngineAction::NavigateCandidates(
                    std::move(action.direction), action.wrapping);
            } else if constexpr (std::is_same_v<T, MacishType::ResetAction>) {
                return EngineAction::ResetContext();
            } else if constexpr (std::is_same_v<
                                     T, MacishType::FlushStagedAction>) {
                return EngineAction::FlushStaged(std::move(action.append));
            } else if constexpr (std::is_same_v<
                                     T, MacishType::EnterAssociatedAction>) {
                std::optional<std::vector<Candidate>> candidates;
                if (action.candidates) {
                    candidates.emplace();
                    candidates->reserve(action.candidates->size());
                    for (std::string &text : *action.candidates) {
                        candidates->push_back(
                            Candidate{std::move(text), {}, {}});
                    }
                }
                return EngineAction::EnterAssociatedMode(
                    std::move(action.heldText), std::move(candidates));
            } else {
                static_assert(std::is_same_v<T, MacishType::BeepAction>);
                return std::nullopt;
            }
        },
        std::move(decoded));
}

// The badge vocabulary from a display name: the first CJK glyph, or the
// first two Latin letters (one when a CJK glyph follows).
std::string DeriveLabel(const std::string &name) {
    std::string label;
    for (size_t i = 0; i < name.size();) {
        unsigned char lead = static_cast<unsigned char>(name[i]);
        size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        if (i + length > name.size()) {
            break;
        }
        std::string glyph = name.substr(i, length);
        i += length;
        bool latin = length == 1 && std::isalpha(lead) != 0;
        if (!latin && length == 1) {
            continue;
        }
        if (label.empty()) {
            label = glyph;
            if (!latin) {
                return label;
            }
            continue;
        }
        if (latin) {
            label += glyph;
        }
        return label;
    }
    return label;
}

MacishType::CandidateWindowConfig
ToJsConfig(const CandidateWindowConfiguration &config) {
    MacishType::CandidateWindowConfig result;
    result.indexLabels = config.indexLabels;
    result.pageSize = config.pageSize;
    result.vertical = config.vertical;
    result.handleNavigationKeys = config.handleNavigationKeys;
    result.handleIndexLabelKeys = config.handleIndexLabelKeys;
    result.indexLabelDigitsRequireShift = config.indexLabelDigitsRequireShift;
    return result;
}

} // namespace

JavaScriptEngine::JavaScriptEngine(JsEngineInfo info,
                                   MacishType::HostEventLoop *loop,
                                   MacishType::IntlCache *intl,
                                   std::vector<std::string> languages)
    : _info(std::move(info)), _id("js:" + _info.folder), _intl(intl),
      _languages(std::move(languages)), _hostLoop(loop),
      _associatedAvailable(MacishType::associatedDictionaryAvailable(
          _info.manifest.intendedLanguage)),
      _associatedEnabled(DefaultAssociatedModeEnabled(_info.manifest,
                                                      _associatedAvailable)) {
}

JavaScriptEngine::~JavaScriptEngine() = default;

std::string JavaScriptEngine::Id() const { return _id; }

std::string JavaScriptEngine::Label() const {
    if (!_info.manifest.label.empty()) {
        return _info.manifest.label;
    }
    std::string label = DeriveLabel(_info.manifest.displayName);
    if (label.empty()) {
        label = DeriveLabel(_info.folder);
    }
    return label.empty() ? std::string("JS") : label;
}

std::string JavaScriptEngine::Name() const {
    return !_info.manifest.displayName.empty() ? _info.manifest.displayName
                                               : _info.folder;
}

std::string JavaScriptEngine::IntendedLanguage() const {
    return _info.manifest.intendedLanguage;
}

bool JavaScriptEngine::AssociatedModeEnabled() const {
    return _associatedEnabled;
}

CandidateWindowConfiguration JavaScriptEngine::WindowConfiguration() const {
    CandidateWindowConfiguration config;
    if (_host == nullptr) {
        return config;
    }
    MacishType::CandidateWindowConfig resolved =
        MacishType::resolvedCandidateWindowConfig(*_host);
    config.indexLabels = resolved.indexLabels;
    config.pageSize = resolved.pageSize;
    config.vertical = true;
    config.handleNavigationKeys = resolved.handleNavigationKeys;
    config.handleIndexLabelKeys = resolved.handleIndexLabelKeys;
    config.indexLabelDigitsRequireShift = resolved.indexLabelDigitsRequireShift;
    if (auto fontSize = _host->candidateWindowField("fontSize")) {
        if (const double *value = std::get_if<double>(&*fontSize)) {
            config.fontSize = static_cast<int>(std::lround(*value));
        }
    }
    return config;
}

bool JavaScriptEngine::EnsureLoaded() {
    if (_host != nullptr) {
        return true;
    }
    if (_loadFailed) {
        return false;
    }
    // Menu values start from their manifest defaults every launch; this
    // host has no store for them.
    _host = MacishType::JsEngineHost::load({
        .engineId = _info.folder,
        .engineRoot = _info.root,
        .settingsValuesJson =
            DefaultSettingsValuesJson(_info.manifest, _associatedAvailable),
        .manifest = _info.manifest,
        .languages = _languages,
        .eventLoop = _hostLoop,
        .intl = *_intl,
    });
    if (_host == nullptr) {
        _loadFailed = true;
        MACISHTYPE_ERROR() << Id() << ": engine failed to load";
        return false;
    }
    _host->setLayoutVertical(true);
    MACISHTYPE_INFO() << Id() << ": engine loaded";
    return true;
}

std::unique_ptr<EngineState> JavaScriptEngine::CreateState() {
    if (!EnsureLoaded()) {
        return std::make_unique<EngineState>();
    }
    uint64_t instanceId = _host->createInstance();
    if (instanceId == 0) {
        MACISHTYPE_ERROR() << Id() << ": engine instance construction failed";
        return std::make_unique<EngineState>();
    }
    return std::make_unique<JsEngineState>(*_host, instanceId);
}

bool JavaScriptEngine::HasInstance(const EngineState &state) const {
    return dynamic_cast<const JsEngineState *>(&state) != nullptr;
}

JsEngineState *JavaScriptEngine::Instance(EngineState &state) const {
    return dynamic_cast<JsEngineState *>(&state);
}

void JavaScriptEngine::ReportUnavailable() {
    if (_reportedUnavailable) {
        return;
    }
    _reportedUnavailable = true;
    MACISHTYPE_NOTICE() << Id()
                        << ": keys pass through, the engine is not loaded";
}

void JavaScriptEngine::Activate(EngineState &state) {
    if (JsEngineState *instance = Instance(state)) {
        _host->incrementActive();
        RunLifecycleHook("activate", *instance);
    }
}

void JavaScriptEngine::Deactivate(EngineState &state) {
    if (JsEngineState *instance = Instance(state)) {
        RunLifecycleHook("deactivate", *instance);
        _host->decrementActive();
    }
}

void JavaScriptEngine::CompositionEnded(EngineState &state) {
    if (JsEngineState *instance = Instance(state)) {
        RunLifecycleHook("compositionEnded", *instance);
    }
}

EngineHandleResult
JavaScriptEngine::HandleKey(const EngineContext &context, EngineState &state,
                            const WebKeyEvent &event,
                            const CandidateWindowState &window) {
    JsEngineState *instance = Instance(state);
    if (instance == nullptr) {
        ReportUnavailable();
        return EngineHandleResult::NotHandled();
    }
    return InvokeHook("handleKey", *instance,
                      MakeEvent(context, &event, nullptr, -1, window));
}

EngineHandleResult JavaScriptEngine::HandleAssociatedKey(
    const EngineContext &context, EngineState &state,
    const WebKeyEvent &event, const CandidateWindowState &window) {
    JsEngineState *instance = Instance(state);
    if (instance == nullptr ||
        !_host->instanceHasHook(instance->InstanceId(),
                                "handleAssociatedKey")) {
        return InputEngine::HandleAssociatedKey(context, state, event, window);
    }
    return InvokeHook("handleAssociatedKey", *instance,
                      MakeEvent(context, &event, nullptr, -1, window));
}

EngineHandleResult JavaScriptEngine::CandidateConfirmed(
    const EngineContext &context, EngineState &state,
    const Candidate *candidate, int absoluteIndex,
    const CandidateWindowState &window) {
    JsEngineState *instance = Instance(state);
    if (instance == nullptr) {
        return EngineHandleResult::NotHandled();
    }
    // An empty commit reports an empty candidate, not a missing one.
    Candidate empty;
    return InvokeHook("candidateConfirmed", *instance,
                      MakeEvent(context, nullptr,
                                candidate != nullptr ? candidate : &empty,
                                absoluteIndex, window));
}

EngineHandleResult JavaScriptEngine::CandidateSelectionChanged(
    const EngineContext &context, EngineState &state,
    const Candidate &candidate, int absoluteIndex,
    const CandidateWindowState &window) {
    JsEngineState *instance = Instance(state);
    if (instance == nullptr) {
        return EngineHandleResult::NotHandled();
    }
    return InvokeHook(
        "candidateSelectionChanged", *instance,
        MakeEvent(context, nullptr, &candidate, absoluteIndex, window));
}

EngineHandleResult JavaScriptEngine::InvokeHook(const char *hook,
                                                JsEngineState &instance,
                                                JSValue argument) {
    std::vector<EngineAction> actions;
    std::optional<bool> handled;
    {
        MacishType::JsEngineHost::ScopedActionHandler handler(
            *_host, [this, &actions](const std::string &name, int argc,
                                     JSValueConst *argv) {
                if (auto decoded =
                        MacishType::decodeAction(_host->context(),
                                                 _host->engineId(), name,
                                                 argc, argv)) {
                    if (auto action = ToEngineAction(std::move(*decoded))) {
                        actions.push_back(std::move(*action));
                    }
                }
            });
        handled = _host->invokeHook(instance.InstanceId(), hook, argument);
    }
    return {handled.value_or(false), std::move(actions)};
}

JSValue JavaScriptEngine::MakeEvent(const EngineContext &context,
                                    const WebKeyEvent *key,
                                    const Candidate *candidate,
                                    int absoluteIndex,
                                    const CandidateWindowState &window) {
    MacishType::EventStaging staging{context.markedText,
                                     context.stagedText,
                                     context.message,
                                     context.isAssociating,
                                     window.isVisible,
                                     window.page};
    MacishType::ActionCandidate confirming;
    const MacishType::ActionCandidate *confirmingPtr = nullptr;
    if (candidate != nullptr) {
        confirming.text = candidate->text;
        confirming.annotation = candidate->annotation;
        if (const auto *payload = std::any_cast<JsPayload>(&candidate->payload);
            payload != nullptr && *payload != nullptr) {
            confirming.payload = (*payload)->dup();
        }
        confirmingPtr = &confirming;
    }
    return _host->makeEvent(staging, key, confirmingPtr, absoluteIndex,
                            ToJsConfig(window.configuration));
}

void JavaScriptEngine::RunLifecycleHook(const char *hook,
                                        JsEngineState &instance) {
    EngineHandleResult result = InvokeHook(hook, instance, JS_UNDEFINED);
    if (!result.actions.empty()) {
        MACISHTYPE_NOTICE() << Id() << ": " << result.actions.size()
                            << " mutator(s) queued from " << hook
                            << " have no effect on this host";
    }
}

} // namespace MacishType::Windows
