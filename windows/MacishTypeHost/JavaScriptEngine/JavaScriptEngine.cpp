#include "JavaScriptEngine.h"

#include <any>
#include <cmath>
#include <map>
#include <optional>
#include <type_traits>
#include <utility>
#include <variant>

#include "MacishType/EngineActions.h"
#include "MacishType/EventData.h"
#include "MacishType/QjsUtil.h"

#include "../../Common/Log.h"
#include "../../Common/StringConvert.h"
#include "../DataTablePath.h"
#include "../FullwidthStore.h"
#include "../SettingsStore.h"
#include "../SimplifiedOutput.h"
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

// The host's form of an action jshost decoded.
EngineAction ToEngineAction(MacishType::DecodedAction decoded) {
    return std::visit(
        [](auto &&action) -> EngineAction {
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
                                     window.vertical,
                                     window.handleNavigationKeys,
                                     window.handleIndexLabelKeys,
                                     window.indexLabelDigitsRequireShift};
                return converted;
            } else if constexpr (std::is_same_v<
                                     T, MacishType::UpdateMessageAction>) {
                return EngineAction::UpdateMessage(
                    std::move(action.text), action.anchorAt, action.duration);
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
                return EngineAction::Beep();
            }
        },
        std::move(decoded));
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

// `resolved` in this host's terms.
CandidateWindowConfiguration
FromJsConfig(const MacishType::CandidateWindowConfig &resolved) {
    CandidateWindowConfiguration config;
    config.indexLabels = resolved.indexLabels;
    config.pageSize = resolved.pageSize;
    config.vertical = resolved.vertical;
    config.handleNavigationKeys = resolved.handleNavigationKeys;
    config.handleIndexLabelKeys = resolved.handleIndexLabelKeys;
    config.indexLabelDigitsRequireShift = resolved.indexLabelDigitsRequireShift;
    return config;
}

} // namespace

JavaScriptEngine::JavaScriptEngine(JsEngineInfo info,
                                   MacishType::HostEventLoop *loop,
                                   MacishType::IntlCache *intl,
                                   FullwidthStore *fullwidth,
                                   SimplifiedOutput *simplified,
                                   std::vector<std::string> languages,
                                   StatusHook statusChanged,
                                   StorageWatchHook watchStorage,
                                   FetchRecoveryHook fetchRecovered)
    : _id(JsEngineId(info)), _intl(intl), _fullwidth(fullwidth),
      _simplified(simplified), _languages(std::move(languages)),
      _hostLoop(loop),
      _statusChanged(std::move(statusChanged)),
      _watchStorage(std::move(watchStorage)),
      _fetchRecovered(std::move(fetchRecovered)) {
    Adopt(std::move(info));
}

JavaScriptEngine::~JavaScriptEngine() = default;

std::string JavaScriptEngine::Id() const { return _id; }

std::string JavaScriptEngine::Label() const { return JsEngineLabel(_info); }

std::string JavaScriptEngine::Name() const { return JsEngineName(_info); }

std::string JavaScriptEngine::IntendedLanguage() const {
    return _info.manifest.intendedLanguage;
}

bool JavaScriptEngine::AssociatedModeEnabled() const {
    return _associatedEnabled;
}

bool JavaScriptEngine::FullwidthInput() const {
    return _info.manifest.fullwidthInput;
}

std::optional<bool> JavaScriptEngine::OutputToSimplifiedDeclared() const {
    return _info.manifest.outputToSimplified;
}

void JavaScriptEngine::ToggleChanged(const std::string &key) {
    if (_host != nullptr) {
        _host->dispatchToggleChange(key);
    }
}

std::vector<EngineMenuItem> JavaScriptEngine::MenuItems() const {
    std::vector<EngineMenuItem> items;
    if (_host == nullptr) {
        return items;
    }
    for (const auto &item : _host->resolvedMenu()) {
        items.push_back({.divider = item.divider,
                         .key = item.key,
                         .label = item.label,
                         .on = item.value,
                         .enabled = !item.disabled});
    }
    return items;
}

void JavaScriptEngine::SetMenuItem(const std::string &key, bool on) {
    if (_host != nullptr && _host->menuValue(key) != on) {
        _host->flipMenuValue(key);
    }
}

bool JavaScriptEngine::ReverseLookup() const {
    return _info.manifest.reverseLookup;
}

uint64_t JavaScriptEngine::PrepareReverseLookup(
    std::function<void(bool ready)> onReady) {
    if (_host == nullptr) {
        onReady(false);
        return 0;
    }
    return _host->prepareReverseLookup(std::move(onReady));
}

void JavaScriptEngine::CancelReverseLookupWait(uint64_t token) {
    if (_host != nullptr) {
        _host->cancelReverseLookupWait(token);
    }
}

std::vector<ReverseCode>
JavaScriptEngine::ReverseLookupCodes(const std::string &character) {
    std::vector<ReverseCode> codes;
    if (_host == nullptr) {
        return codes;
    }
    for (auto &code : _host->reverseLookup(character)) {
        codes.push_back({std::move(code.code), std::move(code.annotation)});
    }
    return codes;
}

void JavaScriptEngine::HoldReverseLookup() {
    if (_host != nullptr) {
        _host->incrementActive();
    }
}

void JavaScriptEngine::ReleaseReverseLookup() {
    if (_host != nullptr) {
        _host->decrementActive();
    }
}

void JavaScriptEngine::UnloadAfterLookup() {
    if (_host == nullptr) {
        return;
    }
    // The lookup is over, as the engine hears from its endReverseLookup.
    _host->releaseReverseLookup();
    SetStorageListening(false);
    _host.reset();
    MACISHTYPE_INFO() << Id() << ": engine unloaded, its lookup over";
    SetLoadStatus({});
}

void JavaScriptEngine::ApplyUserSettings(const EngineUserSettings &settings) {
    if (settings.enableAssociatedMode == _storedAssociatedMode &&
        settings.manifestSettingsJson == _storedSettingsJson) {
        return;
    }
    _storedAssociatedMode = settings.enableAssociatedMode;
    _storedSettingsJson = settings.manifestSettingsJson;
    ResolveSettings();
}

void JavaScriptEngine::ApplySettingsWhileIdle() {
    if (_host != nullptr && _activeSessions == 0) {
        _host->updateSettings(_settingsJson);
    }
}

void JavaScriptEngine::Adopt(JsEngineInfo info) {
    _info = std::move(info);
    _associatedAvailable =
        !AssociatedDictionaryPath(_info.manifest.intendedLanguage).empty();
    ResolveSettings();
}

void JavaScriptEngine::ResolveSettings() {
    ResolvedEngineSettings resolved =
        ResolveEngineSettings(_info.manifest, _associatedAvailable,
                              _storedAssociatedMode, _storedSettingsJson, Id());
    _associatedEnabled = resolved.associatedMode;
    _settingsJson = std::move(resolved.valuesJson);
}

CandidateWindowConfiguration JavaScriptEngine::WindowConfiguration() const {
    if (_host == nullptr) {
        return {};
    }
    return FromJsConfig(MacishType::resolvedCandidateWindowConfig(*_host));
}

std::optional<AssociatedIndexLabels>
JavaScriptEngine::AssociatedModeIndexLabels() const {
    if (_host == nullptr) {
        return std::nullopt;
    }
    return MacishType::declaredAssociatedIndexLabels(*_host);
}

std::optional<int> JavaScriptEngine::CandidateFontSize() const {
    if (_host == nullptr) {
        return std::nullopt;
    }
    std::optional<MacishType::JsEngineHost::FieldValue> fontSize =
        _host->candidateWindowField("fontSize");
    const double *value =
        fontSize ? std::get_if<double>(&*fontSize) : nullptr;
    return value != nullptr
               ? std::optional<int>(static_cast<int>(std::lround(*value)))
               : std::nullopt;
}

bool JavaScriptEngine::EnsureLoaded() {
    if (_host != nullptr) {
        return true;
    }
    if (_loadStatus.state == EngineLoadStatus::State::Failed ||
        !RereadManifest()) {
        return false;
    }
    std::wstring id = Widen(_id);
    MacishType::JsEngineHost::MenuStore menuStore;
    // Values that cannot be read stay as stored: this load starts from the
    // defaults and writes nothing over them.
    if (auto stored = ReadManifestMenu(id)) {
        menuStore.initial = std::move(*stored);
        // The first change can come from inside load(), before _host is
        // set; storing the values needs nothing else.
        menuStore.onChange = [id](const auto &values) {
            WriteManifestMenu(id, values);
        };
    }
    // The key set is fixed for the load: the entry module may read the
    // toggles as it evaluates.
    std::map<std::string, MacishType::JsEngineHost::ToggleDelegate> toggles;
    auto delegateTo = [this](auto *store) {
        return MacishType::JsEngineHost::ToggleDelegate{
            [this, store] { return store->On(*this); },
            [this, store](bool on) { store->Set(*this, on); },
        };
    };
    if (FullwidthInput()) {
        toggles.emplace(c_FullwidthToggleKey, delegateTo(_fullwidth));
    }
    if (_simplified->Offered(*this)) {
        toggles.emplace(c_OutputToSimplifiedToggleKey, delegateTo(_simplified));
    }
    std::string error;
    _host = MacishType::JsEngineHost::load(
        {
            .engineId = _id,
            .engineRoot = _info.root,
            .storageRoot = _info.storageRoot,
            .settingsValuesJson = _settingsJson,
            .manifest = _info.manifest,
            .languages = _languages,
            .toggleDelegates = std::move(toggles),
            .menuStore = std::move(menuStore),
            .eventLoop = _hostLoop,
            .intl = *_intl,
        },
        &error);
    if (_host == nullptr) {
        MACISHTYPE_ERROR() << Id() << ": engine failed to load";
        SetLoadStatus({EngineLoadStatus::State::Failed, std::move(error)});
        return false;
    }
    MACISHTYPE_INFO() << Id() << ": engine loaded";
    // Replays the listeners the entry module registered as it evaluated.
    _host->setStorageListeningObserver(
        [this](bool listening) { SetStorageListening(listening); });
    _host->setFetchRecoveryObserver(_fetchRecovered);
    SetLoadStatus({EngineLoadStatus::State::Loaded});
    return true;
}

bool JavaScriptEngine::RereadManifest() {
    using Kind = EngineFolderContent::Kind;
    EngineFolderContent content =
        ReadEngineFolder(_info.layer, Widen(_info.folder), _languages);
    switch (content.kind) {
    case Kind::Found:
        // The id stays as it was taken in, whatever case the folder's name
        // is in by now.
        content.info->folder = std::move(_info.folder);
        Adopt(std::move(*content.info));
        return true;
    case Kind::BadManifest:
        MACISHTYPE_ERROR() << Id()
                           << ": engine failed to load, the manifest does "
                              "not parse";
        Unload(std::move(content.error));
        return false;
    case Kind::OtherLanguage:
        content.error = "The manifest now targets " +
                        content.info->manifest.intendedLanguage;
        break;
    case Kind::Missing:
    case Kind::BadName:
        content.error = "Cannot find the engine folder";
        break;
    case Kind::Unreadable:
        break;
    }
    MACISHTYPE_ERROR() << Id() << ": engine failed to load, " << content.error;
    Unload(std::move(content.error));
    return false;
}

void JavaScriptEngine::Unload(std::string error) {
    SetStorageListening(false);
    _host.reset();
    _manifestFailed = true;
    // Heard even when it failed the same way before: every Unload follows a
    // load or reload that just failed.
    _loadStatus = {EngineLoadStatus::State::Failed, std::move(error)};
    _statusChanged(*this);
}

std::optional<std::string> JavaScriptEngine::ReloadTrigger(
    const std::set<std::string> &changedPaths) {
    // Asked even when the manifest matches: this call is what starts the
    // recheck of the failed fetches.
    std::optional<std::string> runtimeTrigger =
        _host != nullptr ? _host->reloadTrigger(changedPaths) : std::nullopt;
    // jshost records the manifest by its literal name, which the file on
    // disk need not match in case.
    if (auto manifest = PathAmong(_info.canonicalRoot / c_ManifestFileName,
                                  changedPaths)) {
        return manifest;
    }
    if (_host != nullptr) {
        return runtimeTrigger;
    }
    if (_loadStatus.state == EngineLoadStatus::State::Failed) {
        if (_manifestFailed || changedPaths.empty()) {
            return std::nullopt;
        }
        return *changedPaths.begin();
    }
    // The next load reads every other file afresh anyway.
    return PathAmong(
        (_info.canonicalRoot / Widen(_info.manifest.entry)).lexically_normal(),
        changedPaths);
}

void JavaScriptEngine::HandleStorageChanges(
    const std::set<std::string> &changedPaths) {
    if (_host != nullptr && _storageListening) {
        _host->handleStorageChanges(changedPaths);
    }
}

void JavaScriptEngine::SetStorageListening(bool listening) {
    if (listening == _storageListening) {
        return;
    }
    _storageListening = listening;
    if (_watchStorage) {
        _watchStorage(listening ? _host->storageRoot()
                                : std::filesystem::path());
    }
}

void JavaScriptEngine::SetLoadStatus(EngineLoadStatus status) {
    if (status != _loadStatus) {
        _loadStatus = std::move(status);
        _statusChanged(*this);
    }
}

std::unique_ptr<EngineState> JavaScriptEngine::CreateState() {
    if (!EnsureLoaded()) {
        return std::make_unique<EngineState>();
    }
    // The instance reads the settings as it is constructed; a session
    // still running on the engine keeps the values it started with.
    ApplySettingsWhileIdle();
    std::string error;
    uint64_t instanceId = _host->createInstance(&error);
    // An engine that cannot construct an instance types nothing, so it
    // reads as failed until one constructs.
    if (instanceId == 0) {
        MACISHTYPE_ERROR() << Id() << ": engine instance construction failed";
        SetLoadStatus({EngineLoadStatus::State::Failed, std::move(error)});
        return std::make_unique<EngineState>();
    }
    SetLoadStatus({EngineLoadStatus::State::Loaded});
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

// Lifecycle hooks receive no event, so they run without an action handler.
// A session starting is where settings changed since reach the engine
// (jshost raises settingschange only when they differ).
void JavaScriptEngine::Activate(EngineState &state) {
    if (JsEngineState *instance = Instance(state)) {
        _host->updateSettings(_settingsJson);
        ++_activeSessions;
        _host->incrementActive();
        _host->invokeHook(instance->InstanceId(), "activate", JS_UNDEFINED);
    }
}

void JavaScriptEngine::Deactivate(EngineState &state) {
    if (JsEngineState *instance = Instance(state)) {
        _host->invokeHook(instance->InstanceId(), "deactivate", JS_UNDEFINED);
        _host->decrementActive();
        --_activeSessions;
    }
}

void JavaScriptEngine::CompositionEnded(EngineState &state) {
    if (JsEngineState *instance = Instance(state)) {
        _host->invokeHook(instance->InstanceId(), "compositionEnded",
                          JS_UNDEFINED);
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
    if (instance == nullptr) {
        return EngineHandleResult::NotHandled();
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
                    actions.push_back(ToEngineAction(std::move(*decoded)));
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

} // namespace MacishType::Windows
