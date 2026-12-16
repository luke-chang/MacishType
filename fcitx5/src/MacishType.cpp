#include "MacishType.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

#include <cstdlib>
#include <dlfcn.h>
#include <filesystem>

#include <dbus_public.h>
#include <fcitx-config/iniparser.h>
#include <fcitx-config/rawconfig.h>
#include <notifications_public.h>
#include <fcitx-utils/i18n.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/misc.h>
#include <fcitx-utils/standardpaths.h>
#include <fcitx-utils/stringutils.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/action.h>
#include <fcitx/addonmanager.h>
#include <fcitx/event.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/statusarea.h>
#include <fcitx/surroundingtext.h>
#include <fcitx/text.h>
#include <fcitx/userinterfacemanager.h>

#include <MacishType/JsonUtil.h>
#include <MacishType/LanguageTag.h>
#include <MacishType/Utf8.h>

#include "CinEngine.h"
#include "I18n.h"
#include "JavaScriptEngine.h"
#include "Log.h"
#include "OneShotTimer.h"
#include "OptionName.h"
#include "VersionStamp.h"
#include "WebKeyMap.h"

namespace MacishType::Fcitx5 {

FCITX_DEFINE_LOG_CATEGORY(macishtype_logcategory, "macishtype");

namespace {

constexpr std::string_view kUniqueNamePrefix = "macishtype-";

std::string uniqueNameForEngine(const EngineInfo &engine) {
    return std::string(kUniqueNamePrefix) + engine.id;
}

std::string engineIdFromEntry(const fcitx::InputMethodEntry &entry) {
    return entry.uniqueName().substr(kUniqueNamePrefix.size());
}

std::string settingsConfigPath(const std::string &engineId) {
    return "macishtype/" + engineId + ".conf";
}

// Menu values get their own file: every config-dialog save rewrites the
// settings ini from the EngineSettings schema, dropping foreign keys. A
// subdirectory rather than "<id>-menu.conf", which an engine named
// "<id>-menu" would collide with (ids allow '-').
std::string menuConfigPath(const std::string &engineId) {
    return "macishtype/menu/" + engineId + ".conf";
}

constexpr int kToggleNoticeMilliseconds = 1000;

// Logs every key bound to more than one hotkey option. Only the first one the
// key handling checks ever sees it, on an engine where both apply.
void noticeHotkeyConflicts(const MacishTypeConfig &config) {
    // In the order dispatchToSession checks them, the order the settings
    // list them in.
    const std::array<const fcitx::KeyListOption *, 3> hotkeys{
        &config.fullwidthToggleKey, &config.simplifiedToggleKey,
        &config.findInputCodeKey};
    for (size_t first = 0; first < hotkeys.size(); first++) {
        for (size_t later = first + 1; later < hotkeys.size(); later++) {
            for (const auto &key : hotkeys[later]->value()) {
                if (key.checkKeyList(hotkeys[first]->value())) {
                    MACISHTYPE_NOTICE()
                        << key.toString() << " is bound to both "
                        << hotkeys[first]->path() << " and "
                        << hotkeys[later]->path() << "; "
                        << hotkeys[first]->path()
                        << " takes it where both apply";
                }
            }
        }
    }
}

// Compact label shown in panels: the manifest label when declared, else
// the first character of the display name.
std::string labelForEngine(const EngineInfo &engine) {
    if (!engine.manifest.label.empty() &&
        fcitx::utf8::validate(engine.manifest.label)) {
        return engine.manifest.label;
    }
    // No explicit label: hand the full display name to the host UI and let it
    // shorten as it sees fit — fcitx5's status area shows one CJK glyph or two
    // Latin letters, while the input-method switch popup shows it in full.
    std::string displayName = engine.displayName();
    return fcitx::utf8::validate(displayName) ? displayName : engine.id;
}

// The display name reaches fcitx's D-Bus surface (the input-method entry and
// the reload notification), which requires valid UTF-8; a manifest may carry a
// lone surrogate, so fall back to the id when it is not valid UTF-8 (matching
// labelForEngine).
std::string safeDisplayName(const EngineInfo &engine) {
    std::string name = engine.displayName();
    return fcitx::utf8::validate(name) ? name : engine.id;
}

// Successive engine changes (one rsync touching several folders) fold into
// one notification; see reloadNoticeTimer_.
constexpr uint64_t kNoticeCoalesceMicroseconds = 300 * 1000;

// The engine files its manifest names outright, as the watcher spells them:
// under the folder's canonical path, and for one that is a symlink, also as
// the file it leads to.
std::vector<std::string> manifestAndEntryPaths(const EngineInfo &engine) {
    std::error_code errorCode;
    auto root = std::filesystem::canonical(engine.root, errorCode);
    if (errorCode) {
        root = engine.root;
    }
    std::vector<std::string> paths;
    for (const auto &named : {std::filesystem::path("manifest.json"),
                              entryPath(engine)}) {
        auto path = (root / named).lexically_normal();
        paths.push_back(path.string());
        auto target = std::filesystem::canonical(path, errorCode);
        if (!errorCode && target != path) {
            paths.push_back(target.string());
        }
    }
    return paths;
}

// The changed path a notice names when nothing narrower applies: the
// manifest or the entry if touched, since editors also write swap and
// backup files next to what they save.
std::string notableChange(const EngineInfo &engine,
                          const std::set<std::string> &changedPaths) {
    for (const auto &path : manifestAndEntryPaths(engine)) {
        if (changedPaths.count(path) != 0) {
            return path;
        }
    }
    return *changedPaths.begin();
}

std::string fileName(const std::string &path) {
    return std::filesystem::path(path).filename().string();
}

// Notification bodies may be rendered as markup (GNOME advertises
// body-markup), so text embedding engine names has to be escaped.
std::string escapeMarkup(const std::string &text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (char character : text) {
        switch (character) {
        case '&':
            escaped += "&amp;";
            break;
        case '<':
            escaped += "&lt;";
            break;
        case '>':
            escaped += "&gt;";
            break;
        default:
            escaped += character;
        }
    }
    return escaped;
}

// The checked state of a status-area toggle (see MenuItemAction), drawn by
// the addon's own pair in fcitx5/icons/. KIconLoader strips trailing
// -components within the current theme before it falls back to hicolor, so
// the leading component must be one no theme ships; the dot keeps the names
// clear of the macishtype-<engine> icons IconLinks installs, since an engine
// id cannot contain one.
const char *checkboxIcon(bool checked) {
    return checked ? "macishtype.checkbox-checked-symbolic"
                   : "macishtype.checkbox-symbolic";
}

// What an engine without an icon of its own is served: its kind's badge, as
// macOS draws its JS and CIN slots, from the same folder and named the same
// way as checkboxIcon's.
const char *defaultEngineIcon(EngineType type) {
    switch (type) {
    case EngineType::JavaScript:
        return "macishtype.js-symbolic";
    case EngineType::Cin:
        return "macishtype.cin-symbolic";
    }
    return "";
}

} // namespace

std::string MenuItemAction::icon(fcitx::InputContext *) const {
    // Both states carry an icon: kimpanel's rows are icon+label, so an
    // iconless one loses its label indent.
    return checkboxIcon(engine_->menuItemValue(engineId_, key_));
}

void MenuItemAction::activate(fcitx::InputContext *inputContext) {
    engine_->flipMenuItem(engineId_, key_);
    // A tray-menu click arrives after the text field lost focus, so there is
    // no session for the store observer to recompose — announce the flip on
    // this context ourselves.
    if (inputContext != nullptr) {
        update(inputContext);
    }
}

void EngineSwitch::load() {
    fcitx::readAsIni(state_, fcitx::StandardPathsType::PkgConfig, path_);
}

bool EngineSwitch::on(const std::string &engineId) const {
    const auto &engines = *state_.engines;
    return std::find(engines.begin(), engines.end(), engineId) !=
           engines.end();
}

bool EngineSwitch::set(const std::string &engineId, bool enabled) {
    if (on(engineId) == enabled) {
        return false;
    }
    auto engines = *state_.engines;
    if (enabled) {
        engines.push_back(engineId);
    } else {
        engines.erase(std::find(engines.begin(), engines.end(), engineId));
    }
    state_.engines.setValue(std::move(engines));
    if (!fcitx::safeSaveAsIni(state_, fcitx::StandardPathsType::PkgConfig,
                              path_)) {
        MACISHTYPE_ERROR() << "Failed to save the engine state to " << path_;
    }
    return true;
}

std::string EngineSwitchAction::shortText(fcitx::InputContext *) const {
    return translated(label_);
}

bool EngineSwitchAction::available(const EngineInfo &engine) const {
    return (engine_->*available_)(engine);
}

std::string EngineSwitchAction::icon(fcitx::InputContext *inputContext) const {
    const auto *engine = engine_->engineForContext(inputContext);
    return checkboxIcon(engine != nullptr && available(*engine) &&
                        engineSwitch_.on(engine->id));
}

void EngineSwitchAction::activate(fcitx::InputContext *inputContext) {
    // A stale panel can still click the action for an engine that has lost
    // the capability; its stored choice stays as the user left it.
    const auto *engine = engine_->engineForContext(inputContext);
    if (engine == nullptr || !available(*engine)) {
        return;
    }
    engine_->flipSwitch(*this, engine->id);
    // A tray-menu click can come from a context without a session (a reload
    // drops the parked ones), out of the contexts the flip refreshes.
    update(inputContext);
}

InputMethodEngine::InputMethodEngine(fcitx::Instance *instance)
    : instance_(instance),
      hostEventLoop_(&instance->eventLoop(), &instance->eventDispatcher()),
      alertSound_(&instance->eventDispatcher()),
      soundTheme_(instance,
                  [this](const std::string &name) {
                      alertSound_.setThemeName(name);
                  }),
      languages_(preferredLanguages()) {
    MACISHTYPE_INFO() << "MacishType " << versionStampFull() << " loaded";
    fcitx::readAsIni(config_, "conf/macishtype.conf");
    // The conf file is edited by hand, and the setting goes out over D-Bus
    // (the configtool page, engines' language codes), so a value that is not
    // UTF-8 is dropped here rather than at each use.
    if (!isStrictUtf8(*config_.defaultEngineLanguage)) {
        MACISHTYPE_NOTICE()
            << "DefaultEngineLanguage is not UTF-8, so it is treated as empty";
        config_.defaultEngineLanguage.setValue(std::string());
    }
    defaultLanguage_ = trimmedWhitespace(*config_.defaultEngineLanguage);
    noticedLanguage_ = defaultLanguage_;
    if (!defaultLanguage_.empty() &&
        !isLanguageWithOptionalScript(defaultLanguage_)) {
        MACISHTYPE_NOTICE()
            << "DefaultEngineLanguage \"" << loggableValue(defaultLanguage_)
            << "\" is not in the language or language-script form (such as "
               "zh-Hant) that hosts match exactly";
    }
    engines_ = discoverEngines(languages_, defaultLanguage_);
    MACISHTYPE_INFO() << "Discovered " << engines_.size()
                      << " engine folder(s)";
    // The path this addon was loaded from; the destructor probes it to tell
    // an uninstall apart from a plain restart. The anchor has to be a
    // function this addon defines, not one it links in.
    Dl_info dlInfo;
    if (dladdr(reinterpret_cast<void *>(&discoverEngines), &dlInfo) != 0 &&
        dlInfo.dli_fname != nullptr) {
        libraryPath_ = dlInfo.dli_fname;
    }
    noticeHotkeyConflicts(config_);
    alertSound_.setEnabled(*config_.alertSound);
    // Registered once; attached per input context only where
    // findInputCodeAvailable holds (see composeStatusActions).
    findInputCodeAction_.setShortText(translated("Find Input Code"));
    findInputCodeAction_.setIcon("edit-find");
    findInputCodeAction_.setHotkey(config_.findInputCodeKey.value());
    findInputCodeAction_.registerAction("macishtype-find-input-code",
                                        &instance_->userInterfaceManager());
    findInputCodeConn_ =
        findInputCodeAction_.connect<fcitx::SimpleAction::Activated>(
            [this](fcitx::InputContext *ic) { launchFindInputCode(ic); });
    if (auto *dbusAddon = instance_->addonManager().addon("dbus", true)) {
        auto *bus = dbusAddon->call<fcitx::IDBusModule::bus>();
        if (bus != nullptr && bus->isOpen()) {
            lookupService_ = LookupService::create(*this, *bus);
        }
    }
    if (std::error_code errorCode;
        !std::filesystem::exists(findInputCodeProgram(), errorCode)) {
        MACISHTYPE_ERROR() << "Find Input Code is not offered, its window is "
                              "missing: "
                           << findInputCodeProgram();
    }
    fullwidthAction_.setHotkey(config_.fullwidthToggleKey.value());
    fullwidthAction_.registerAction("macishtype-fullwidth",
                                    &instance_->userInterfaceManager());
    fullwidthSwitch_.load();
    simplifiedAction_.setHotkey(config_.simplifiedToggleKey.value());
    simplifiedAction_.registerAction("macishtype-simplified",
                                     &instance_->userInterfaceManager());
    simplifiedSwitch_.load();
    capabilityDividerAction_.setSeparator(true);
    capabilityDividerAction_.registerAction(
        "macishtype-capability-divider", &instance_->userInterfaceManager());
    commitFilterConnection_ = instance_->connect<fcitx::Instance::CommitFilter>(
        [this](fcitx::InputContext *inputContext, std::string &text) {
            convertCommit(inputContext, text);
        });
    // Before the watcher: its callbacks reach refreshEngineIcon, so IconLinks
    // has to exist for the whole lifetime in which any callback can run.
    iconLinks_ = std::make_unique<IconLinks>(&instance_->eventLoop());
    for (auto &engine : engines_) {
        applyManifest(engine);
    }
    // Only meaningful once every engine has claimed its entry, and only at
    // startup: engines that vanish later are parked with their entry intact
    // (see reconcileEngineFolder), so a runtime sweep would fight that.
    iconLinks_->sweepOrphans();
    watcher_ = std::make_unique<EngineWatcher>(
        &instance_->eventLoop(),
        [this](const std::string &engineId,
               const std::set<std::string> &changedPaths) {
            const auto *engine = engineById(engineId);
            if (engine == nullptr) {
                return;
            }
            // Folder-level transitions belong to the root reconcile:
            // rm -rf raises file deletions here first, and reloading a
            // vanished folder would emit an "Engine load failed" tip
            // that contradicts the removal tip that follows.
            std::error_code errorCode;
            if (!std::filesystem::is_directory(engine->root, errorCode)) {
                return;
            }
            // A parked engine (torn down when its folder vanished, or a
            // prior load failure) getting file changes is a recovery, not
            // an edit: reconcile re-resolves the winning layer (fixing a
            // stale storage root) and reloads unconditionally, never gated
            // on the edit option — the removal tip promised recovery. So
            // is a change in a folder still coming in.
            if (failedEngines_.count(engineId) != 0 ||
                incomingFolders_.count(engineId) != 0) {
                reconcileEngineFolder(
                    engineId,
                    fileName(notableChange(*engine, changedPaths)));
                return;
            }
            if (auto trigger = reloadTrigger(*engine, changedPaths)) {
                handleEngineEdit(engineId, *trigger);
            }
        },
        [this](const std::string &engineId,
               const std::set<std::string> &changedPaths) {
            if (auto *host = jsHost(engineId)) {
                host->handleStorageChanges(changedPaths);
            }
        },
        [this](const std::string &name, const std::set<std::string> &changed) {
            // A folder of the same name in another layer changes nothing
            // for a live engine whose own still wins.
            const auto *engine = engineById(name);
            std::error_code errorCode;
            const bool ownFolder =
                engine == nullptr ||
                changed.count((std::filesystem::canonical(
                                   engine->root.parent_path(), errorCode) /
                               name)
                                  .string()) != 0;
            reconcileEngineFolder(name, {}, ownFolder);
        });
    // Watch every discovered engine from the start, so manifest edits apply
    // even for engines that have not been activated yet (and a failing one
    // retries as soon as it changes on disk).
    for (const auto &engine : engines_) {
        watcher_->watchEngine(engine.id, engine.root);
    }
    // Folder-level lifecycle: create the user layer so it is always
    // watchable, then watch every existing engines layer. This must
    // precede the CheckUpdate baseline below — a directory created after
    // the baseline would read as a permanent pending update.
    const auto &paths = fcitx::StandardPaths::global();
    auto userEngines = userEnginesDirectory();
    std::error_code errorCode;
    std::filesystem::create_directories(userEngines, errorCode);
    if (errorCode) {
        MACISHTYPE_NOTICE() << "Cannot create user engines directory "
                            << userEngines << ": " << errorCode.message();
    }
    for (const auto &dataDir :
         paths.directories(fcitx::StandardPathsType::PkgData)) {
        auto enginesDir = dataDir / "macishtype/engines";
        if (std::filesystem::is_directory(enginesDir, errorCode)) {
            watcher_->watchEnginesRoot(enginesDir);
        }
    }
    enginesTimestamp_ = paths.timestamp(fcitx::StandardPathsType::PkgData,
                                        "macishtype/engines");
    // A panel handover changes what composeStatusActions attaches (only
    // kimpanel skips dividers), and the decision was made when the group
    // was last composed — so redo it for every live session.
    uiChangedWatcher_ = instance_->watchEvent(
        fcitx::EventType::UIChanged, fcitx::EventWatcherPhase::Default,
        [this](fcitx::Event &) { recomposeAllStatusActions(); });
    // A context's session goes with it, without running the engine's hooks:
    // whatever they queued would touch the dying context. A context outside
    // any focus group is destroyed without a focus-out, so its session can
    // still be active.
    contextDestroyedWatcher_ = instance_->watchEvent(
        fcitx::EventType::InputContextDestroyed,
        fcitx::EventWatcherPhase::Default, [this](fcitx::Event &event) {
            auto *inputContext =
                static_cast<fcitx::InputContextEvent &>(event).inputContext();
            failurePromptShown_.erase(inputContext);
            failedConstructions_.erase(inputContext);
            keptSessions_.erase(inputContext);
            auto found = sessions_.find(inputContext);
            if (found == sessions_.end()) {
                return;
            }
            MACISHTYPE_INFO() << found->second->engineId()
                              << ": input context destroyed with an active "
                                 "session, which goes with it";
            retireSession(inputContext);
        });
    // Runtime additions are pull-based, matching how any fcitx IM package
    // surfaces: this accept makes configtool show its native "Found
    // updates" banner, whose Update button refreshes the IM list and
    // re-enters listInputMethods. The reload notice announces a folder of
    // the user's as it comes to hold an engine, and its Update Now pulls
    // the same way.
    // Drifted entry fields join the same affordance even though only a
    // restart can apply them; the reload notification names that remedy.
    checkUpdateWatcher_ = instance_->watchEvent(
        fcitx::EventType::CheckUpdate, fcitx::EventWatcherPhase::Default,
        [this](fcitx::Event &event) {
            if (!pendingReloads_.empty() || sawFolderWithoutEngine_ ||
                fcitx::StandardPaths::global().timestamp(
                    fcitx::StandardPathsType::PkgData,
                    "macishtype/engines") > enginesTimestamp_ ||
                entryFieldsStale()) {
                event.accept();
            }
        });
}

InputMethodEngine::~InputMethodEngine() {
    // Package removal (apt, make uninstall) cannot reach per-user files, so
    // the icon links this addon made would outlive it. Detect removal here:
    // the library this process was loaded from is gone from disk. A normal
    // restart or logout keeps the file in place and the links stay.
    std::error_code errorCode;
    if (iconLinks_ && !libraryPath_.empty() &&
        !std::filesystem::exists(libraryPath_, errorCode)) {
        iconLinks_->removeAll();
    }
    // The reload and default-language notices outlive any single reload on
    // purpose, but their callbacks capture this; take them down with the
    // addon. Never load the addon here — only close what an already-running
    // one still holds.
    if (auto *notifications =
            instance_->addonManager().addon("notifications")) {
        for (uint32_t id : {reloadNotice_.id, defaultLanguageNoticeId_}) {
            if (id != 0) {
                notifications->call<fcitx::INotifications::closeNotification>(
                    id);
            }
        }
    }
}

InputMethodEngine::EntryFields
InputMethodEngine::entryFields(const EngineInfo &engine) const {
    auto settings = engineSettings_.find(engine.id);
    return {safeDisplayName(engine), engine.manifest.languageCode,
            settings != engineSettings_.end() &&
                settings->second->hasOptions()};
}

bool InputMethodEngine::entryDrifted(const EngineInfo &engine) const {
    const auto *registered =
        instance_->inputMethodManager().entry(uniqueNameForEngine(engine));
    return registered != nullptr &&
           entryFields(engine) != EntryFields{registered->name(),
                                              registered->languageCode(),
                                              registered->isConfigurable()};
}

bool InputMethodEngine::entryFieldsStale() const {
    return std::any_of(
        engines_.begin(), engines_.end(),
        [this](const EngineInfo &engine) { return entryDrifted(engine); });
}

std::vector<fcitx::InputMethodEntry> InputMethodEngine::listInputMethods() {
    // fcitx re-invokes this on Instance::refresh (the configtool Update
    // button); rescanning here is what lets folders dropped in at runtime
    // join the list without a restart.
    rescanEngineFolders();
    std::vector<fcitx::InputMethodEntry> entries;
    for (const auto &engine : engines_) {
        auto fields = entryFields(engine);
        fcitx::InputMethodEntry entry(uniqueNameForEngine(engine),
                                      fields.displayName, fields.languageCode,
                                      "macishtype");
        entry.setLabel(labelForEngine(engine));
        if (!engine.iconName.empty()) {
            entry.setIcon(engine.iconName);
        }
        entry.setConfigurable(fields.configurable);
        entries.push_back(std::move(entry));
    }
    return entries;
}

void InputMethodEngine::setConfig(const fcitx::RawConfig &raw) {
    config_.load(raw, true);
    fcitx::safeSaveAsIni(config_, "conf/macishtype.conf");
    noticeHotkeyConflicts(config_);
    // Refresh the actions' displayed hotkeys (matching reads config_ live,
    // so it already tracks the new values).
    findInputCodeAction_.setHotkey(config_.findInputCodeKey.value());
    fullwidthAction_.setHotkey(config_.fullwidthToggleKey.value());
    simplifiedAction_.setHotkey(config_.simplifiedToggleKey.value());
    alertSound_.setEnabled(*config_.alertSound);
    // Coalesced for the reason reloadNoticeTimer_ is.
    defaultLanguageNoticeTimer_ = scheduleOneShot(
        instance_->eventLoop(), kNoticeCoalesceMicroseconds, [this] {
            defaultLanguageNoticeTimer_.reset();
            refreshDefaultLanguageNotice();
        });
}

void InputMethodEngine::refreshDefaultLanguageNotice() {
    std::string language(trimmedWhitespace(*config_.defaultEngineLanguage));
    // Saving another option leaves a notice the user dismissed dismissed.
    if (language == noticedLanguage_) {
        return;
    }
    noticedLanguage_ = language;
    auto *notifications = instance_->addonManager().addon("notifications",
                                                          true);
    if (notifications == nullptr) {
        return;
    }
    if (language == defaultLanguage_) {
        if (defaultLanguageNoticeId_ != 0) {
            notifications->call<fcitx::INotifications::closeNotification>(
                defaultLanguageNoticeId_);
            defaultLanguageNoticeId_ = 0;
        }
        return;
    }
    std::vector<std::string> body;
    if (!language.empty() && !isLanguageWithOptionalScript(language)) {
        body.push_back(fcitx::stringutils::replaceAll(
            translated("“%1” is not a language, or a language and script, "
                       "such as zh-Hant, so no engine data matches it."),
            "%1", language));
    }
    body.push_back(translated("Restart fcitx5 to apply it."));
    std::vector<std::string> actions;
    if (instance_->canRestart()) {
        actions = {"restart", translated("Restart Now")};
    }
    defaultLanguageNoticeId_ =
        notifications->call<fcitx::INotifications::sendNotification>(
            "MacishType", defaultLanguageNoticeId_, "input-keyboard",
            translated("Default engine language changed"),
            escapeMarkup(fcitx::stringutils::join(body, "\n")), actions, 0,
            [this](const std::string &action) {
                if (action == "restart") {
                    instance_->restart();
                }
            },
            [this](uint32_t) { defaultLanguageNoticeId_ = 0; });
}

void InputMethodEngine::refreshEngineIcon(EngineInfo &engine) {
    engine.icon = resolveIcon(engine.root, engine.manifest.icon);
    engine.iconName = iconLinks_->install(engine.id, engine.icon);
    if (engine.iconName.empty()) {
        engine.iconName = defaultEngineIcon(engine.type);
    }
}

void InputMethodEngine::rebuildEngineSettings(const EngineInfo &engine) {
    auto settings = std::make_unique<EngineSettings>(
        engine.manifest.settingsSections,
        associatedDictionaryAvailable(engine.manifest.intendedLanguage),
        engine.manifest.candidateWindowHasLayoutDirection);
    if (!settings->hasOptions()) {
        // Nothing configurable: no supported manifest settings, and the
        // manifest fixes the candidate orientation.
        engineSettings_.erase(engine.id);
        return;
    }
    // Manifest defaults live in the options themselves (the constructor
    // defaults, which is also what "reset to default" restores); the
    // persisted user values layer over them.
    fcitx::RawConfig raw;
    fcitx::readAsIni(raw, fcitx::StandardPathsType::PkgConfig,
                     settingsConfigPath(engine.id));
    settings->load(raw, true);
    engineSettings_[engine.id] = std::move(settings);
}

void InputMethodEngine::applyManifest(EngineInfo &engine) {
    rebuildEngineSettings(engine);
    rebuildEngineMenuActions(engine);
    refreshEngineIcon(engine);
}

const fcitx::Configuration *InputMethodEngine::getConfigForInputMethod(
    const fcitx::InputMethodEntry &entry) const {
    auto found = engineSettings_.find(engineIdFromEntry(entry));
    return found != engineSettings_.end() ? found->second.get() : nullptr;
}

void InputMethodEngine::setConfigForInputMethod(
    const fcitx::InputMethodEntry &entry, const fcitx::RawConfig &raw) {
    std::string engineId = engineIdFromEntry(entry);
    auto found = engineSettings_.find(engineId);
    if (found == engineSettings_.end()) {
        return;
    }
    found->second->load(raw, true);
    fcitx::safeSaveAsIni(*found->second, fcitx::StandardPathsType::PkgConfig,
                         settingsConfigPath(engineId));
    // The new values are not pushed to a live engine here: the contract
    // refreshes manifest.settings at session boundaries. They apply the next
    // time the engine activates (changing settings means focusing
    // configtool, so returning to a text field is itself an activate).
    // Settings are engine-wide, so a context of another focus group still
    // composing on the engine sees them from then on too.
}

std::string
InputMethodEngine::subModeIconImpl(const fcitx::InputMethodEntry &entry,
                                   fcitx::InputContext &inputContext) {
    FCITX_UNUSED(inputContext);
    const auto *engine = engineForEntry(entry);
    return engine != nullptr ? engine->iconName : std::string();
}

std::string
InputMethodEngine::subModeLabelImpl(const fcitx::InputMethodEntry &entry,
                                    fcitx::InputContext &inputContext) {
    FCITX_UNUSED(inputContext);
    const auto *engine = engineForEntry(entry);
    return engine != nullptr ? labelForEngine(*engine) : std::string();
}

namespace {

// Sets (or clears, with an empty Text) the load-failure prompt, following
// the same capability dispatch the session uses for real preedit.
void applyPromptPreedit(fcitx::InputContext *inputContext,
                        fcitx::Text preedit) {
    auto &inputPanel = inputContext->inputPanel();
    if (inputContext->capabilityFlags().test(fcitx::CapabilityFlag::Preedit)) {
        inputPanel.setClientPreedit(preedit);
        inputContext->updatePreedit();
    } else {
        inputPanel.setPreedit(preedit);
        inputContext->updateUserInterface(
            fcitx::UserInterfaceComponent::InputPanel);
    }
}

} // namespace

void InputMethodEngine::keyEvent(const fcitx::InputMethodEntry &entry,
                                 fcitx::KeyEvent &keyEvent) {
    trackShiftUse(keyEvent);
    auto *engine = engineForEntry(entry);
    auto found = sessions_.find(keyEvent.inputContext());
    if (found == sessions_.end()) {
        if (engine != nullptr) {
            handleSessionlessKey(*engine, keyEvent);
        }
        return;
    }
    dispatchToSession(engine, *found->second, keyEvent);
}

void InputMethodEngine::trackShiftUse(const fcitx::KeyEvent &keyEvent) {
    // The raw key: normalizing drops Shift from Shift+letter and
    // Shift+symbol. A Shift press cannot start a hold here, as fcitx
    // withholds a Shift_L press bound to AltTriggerKeys (the default) from
    // input methods.
    const fcitx::Key &rawKey = keyEvent.rawKey();
    const bool shiftKey = rawKey.sym() == FcitxKey_Shift_L ||
                          rawKey.sym() == FcitxKey_Shift_R;
    if (!rawKey.states().test(fcitx::KeyState::Shift) ||
        (shiftKey && keyEvent.isRelease())) {
        shiftUsed_ = false;
    } else if (!keyEvent.isRelease() && rawKey.sym() != FcitxKey_space &&
               !isStateOnlyKey(rawKey)) {
        shiftUsed_ = true;
    }
}

void InputMethodEngine::dispatchToSession(const EngineInfo *engine,
                                          EngineSession &session,
                                          fcitx::KeyEvent &keyEvent) {
    const bool typedShiftSpace =
        shiftUsed_ &&
        keyEvent.key().check(FcitxKey_space, fcitx::KeyState::Shift);
    if (engine != nullptr && !keyEvent.isRelease() && !typedShiftSpace) {
        // A held key repeats; only the press itself toggles.
        const bool repeat =
            keyEvent.rawKey().states().test(fcitx::KeyState::Repeat);
        if (keyEvent.key().checkKeyList(config_.fullwidthToggleKey.value()) &&
            fullwidthAvailable(*engine)) {
            keyEvent.filterAndAccept();
            if (!repeat) {
                session.yieldToHost();
                const bool enabled = flipSwitch(fullwidthAction_, engine->id);
                session.showNotice(enabled
                                       ? translated("Full-width characters")
                                       : translated("Half-width characters"),
                                   kToggleNoticeMilliseconds);
            }
            return;
        }
        // Unlike full-width, this toggle leaves the composition alone: the
        // conversion applies when the composition commits.
        if (keyEvent.key().checkKeyList(config_.simplifiedToggleKey.value()) &&
            outputToSimplifiedAvailable(*engine)) {
            keyEvent.filterAndAccept();
            if (!repeat) {
                const bool enabled =
                    flipSwitch(simplifiedAction_, engine->id);
                session.showNotice(
                    enabled ? translated("Simplified Chinese conversion on")
                            : translated("Simplified Chinese conversion off"),
                    kToggleNoticeMilliseconds);
            }
            return;
        }
        // Find Input Code opens its window on the selection, once per press.
        if (keyEvent.key().checkKeyList(config_.findInputCodeKey.value()) &&
            findInputCodeAvailable(*engine)) {
            keyEvent.filterAndAccept();
            if (!repeat) {
                launchFindInputCode(keyEvent.inputContext());
            }
            return;
        }
    }
    session.handleKey(keyEvent, [this, engine] {
        return engine != nullptr && fullwidthActive(*engine);
    });
}

void InputMethodEngine::handleSessionlessKey(EngineInfo &engine,
                                             fcitx::KeyEvent &keyEvent) {
    auto *inputContext = keyEvent.inputContext();
    // Self-heal first: a restored folder reloads its engine without any
    // re-activate on a context the user stayed on (fcitx only activates
    // on focus, IM-switch, and group changes), so the session is rebuilt
    // lazily here. failedEngines_ and failedConstructions_ cache genuine
    // failures, keeping this check cheap on every key of a dead engine.
    bool constructorFailed = failedConstructions_.count(inputContext) != 0;
    if (auto *loaded = constructorFailed ? nullptr : engineFor(engine)) {
        if (auto *session = startSession(engine, loaded, inputContext)) {
            clearFailurePrompt(inputContext);
            dispatchToSession(&engine, *session, keyEvent);
            return;
        }
    }

    // Genuinely dead engine: the macOS host's status-prompt semantics
    // (statusPromptResult) — printable keys are swallowed and show the
    // message in the composing area, Escape/Backspace clear it, modifier
    // combos and non-printing keys pass through while nothing is shown.
    const auto key = keyEvent.key();
    if (isStateOnlyKey(key)) {
        return;
    }
    const bool shown = failurePromptShown_.count(inputContext) != 0;
    if (key.states() & fcitx::KeyStates{fcitx::KeyState::Ctrl,
                                        fcitx::KeyState::Alt,
                                        fcitx::KeyState::Super}) {
        if (shown) {
            keyEvent.filterAndAccept();
        }
        return;
    }
    if (key.sym() == FcitxKey_Escape || key.sym() == FcitxKey_BackSpace) {
        if (!shown) {
            return;
        }
        // Clear on the release so press and release are swallowed alike:
        // clearing on the press would drop `shown`, and the release would
        // then leak to the client as a key with no matching press.
        if (keyEvent.isRelease()) {
            clearFailurePrompt(inputContext);
        }
        keyEvent.filterAndAccept();
        return;
    }
    // Mirrors mac isPrintingCharacter: control range (< 0x21, so space
    // too) and DEL are non-printing; arrows/function keys map to zero.
    const uint32_t unicode = fcitx::Key::keySymToUnicode(key.sym());
    if (unicode >= 0x21 && unicode != 0x7F) {
        if (!keyEvent.isRelease()) {
            showFailurePrompt(inputContext);
        }
        keyEvent.filterAndAccept();
        return;
    }
    if (shown) {
        keyEvent.filterAndAccept();
    }
}

void InputMethodEngine::showFailurePrompt(fcitx::InputContext *inputContext) {
    failurePromptShown_.insert(inputContext);
    fcitx::Text preedit;
    // DontCommit is load-bearing: fcitx commits the client preedit on
    // focus-out before any engine cleanup runs, and the prompt must never
    // land in the user's document.
    std::string message = translated("Engine load failed");
    const auto cursor = static_cast<int>(message.size());
    preedit.append(std::move(message),
                   fcitx::TextFormatFlags{fcitx::TextFormatFlag::Underline,
                                          fcitx::TextFormatFlag::DontCommit});
    // Caret after the message, as macOS places it; unset reads as 0.
    preedit.setCursor(cursor);
    applyPromptPreedit(inputContext, std::move(preedit));
}

void InputMethodEngine::clearFailurePrompt(fcitx::InputContext *inputContext) {
    if (failurePromptShown_.erase(inputContext) == 0) {
        return;
    }
    applyPromptPreedit(inputContext, fcitx::Text());
}

void InputMethodEngine::activate(const fcitx::InputMethodEntry &entry,
                                 fcitx::InputContextEvent &event) {
    auto *inputContext = event.inputContext();
    failedConstructions_.erase(inputContext);
    // Shift may have been released and pressed again while the keys went
    // elsewhere.
    shiftUsed_ = false;
    auto *engine = engineForEntry(entry);
    if (engine == nullptr) {
        return;
    }
    // A session still active here never got its deactivate; the context is
    // alive, so it ends as a by-hand switch would.
    parkSession(inputContext, false);
    // Ahead of engineFor, so this context does not resume or start on the
    // old engine. Usually the reload already happened at the last
    // deactivate; one still waiting means another context's deactivate is
    // late, and that context's session is ended and rebuilt on the new one.
    applyStaleReload(engine->id);
    if (auto *loaded = engineFor(*engine)) {
        startSession(*engine, loaded, inputContext);
    }
}

EngineSession *
InputMethodEngine::startSession(const EngineInfo &engine, InputEngine *loaded,
                                fcitx::InputContext *inputContext) {
    // Settings apply at this session boundary (mirrors macOS re-reading on
    // activate): given before the session's state is made so it observes
    // them, or, for a kept one, before its activate. A JS engine hears them
    // as settingschange, deduplicated, so an unchanged config is a no-op.
    if (auto settings = engineSettings_.find(engine.id);
        settings != engineSettings_.end()) {
        loaded->applySettings(*settings->second);
    }
    std::unique_ptr<EngineSession> session;
    if (auto kept = keptSessions_.find(inputContext);
        kept != keptSessions_.end()) {
        // One kept for another engine has nothing to resume here.
        if (kept->second->engineId() == engine.id) {
            session = std::move(kept->second);
        }
        keptSessions_.erase(kept);
    }
    if (!session) {
        session = createSession(loaded, inputContext);
        if (!session) {
            return nullptr;
        }
    }
    session->activate(associatedSelectionKeys());
    auto *active = (sessions_[inputContext] = std::move(session)).get();
    composeStatusActions(engine, inputContext);
    return active;
}

void InputMethodEngine::composeStatusActions(
    const EngineInfo &engine, fcitx::InputContext *inputContext) {
    // No JS re-entry allowed anywhere below: this runs inside the menu
    // store observer, which fires while engine JS is on the stack.
    auto &statusArea = inputContext->statusArea();
    // Redundant on the activate path (fcitx clears the group itself), but
    // it is what makes mid-session recomposition safe.
    statusArea.clearGroup(fcitx::StatusGroup::InputMethod);

    // A divider waits for an entry to follow it, so none is leading,
    // trailing, or doubled; none is composed under kimpanel, which would
    // draw it as a blank clickable row.
    const bool kimpanel = currentUIIsKimpanel();
    fcitx::Action *pendingDivider = nullptr;
    bool haveEntries = false;
    auto divider = [&](fcitx::Action *action) {
        if (!kimpanel && haveEntries) {
            pendingDivider = action;
        }
    };
    auto attach = [&](fcitx::Action *action) {
        if (pendingDivider != nullptr) {
            statusArea.addAction(fcitx::StatusGroup::InputMethod,
                                 pendingDivider);
            pendingDivider = nullptr;
        }
        statusArea.addAction(fcitx::StatusGroup::InputMethod, action);
        haveEntries = true;
    };

    // Manifest menu items first. resolvedMenu() has dropped the hiddenWhen
    // ones; disabled joins them because fcitx has no enabled concept.
    auto *host = jsHost(engine.id);
    auto menuActions = engineMenuActions_.find(engine.id);
    if (host != nullptr && menuActions != engineMenuActions_.end()) {
        for (const auto &item : host->resolvedMenu()) {
            if (item.index >= menuActions->second.size()) {
                continue;
            }
            fcitx::Action *action = menuActions->second[item.index].get();
            if (item.divider) {
                divider(action);
            } else if (!item.disabled) {
                attach(action);
            }
        }
    }

    // Then the capability entries, behind the host's own divider. Engines
    // declaring the `fullwidthInput` capability get the full-width mode
    // toggle, the stand-in for macOS's Option+key trigger (Alt+key is a
    // shortcut modifier here).
    divider(&capabilityDividerAction_);
    if (fullwidthAvailable(engine)) {
        attach(&fullwidthAction_);
    }
    if (outputToSimplifiedAvailable(engine)) {
        attach(&simplifiedAction_);
    }
    if (findInputCodeAvailable(engine)) {
        attach(&findInputCodeAction_);
    }
}

void InputMethodEngine::recomposeAllStatusActions() {
    for (const auto &[inputContext, session] : sessions_) {
        if (const auto *engine = engineById(session->engineId())) {
            composeStatusActions(*engine, inputContext);
        }
    }
}

void InputMethodEngine::rebuildEngineMenuActions(const EngineInfo &engine) {
    // Destroy first, never build the new set alongside the old one:
    // registerAction refuses a duplicate name, leaving that action
    // unaddressable from every panel. ~Action detaches itself from any
    // status area still showing it.
    engineMenuActions_.erase(engine.id);
    if (engine.manifest.menuItems.empty()) {
        return;
    }
    auto &actions = engineMenuActions_[engine.id];
    for (size_t index = 0; index < engine.manifest.menuItems.size(); index++) {
        const auto &item = engine.manifest.menuItems[index];
        std::unique_ptr<fcitx::Action> action;
        if (item.divider) {
            auto divider = std::make_unique<fcitx::SimpleAction>();
            divider->setSeparator(true);
            action = std::move(divider);
        } else {
            action = std::make_unique<MenuItemAction>(this, engine.id,
                                                      item.key, item.label);
        }
        // Indexed, not keyed: menu keys are free-form and kimpanel's
        // property format is colon-separated.
        std::string name =
            "macishtype-menu-" + engine.id + "-" + std::to_string(index);
        if (!action->registerAction(name,
                                    &instance_->userInterfaceManager())) {
            MACISHTYPE_NOTICE() << "Menu action registration failed: " << name;
        }
        actions.push_back(std::move(action));
    }
}

JsEngineHost::MenuStore
InputMethodEngine::menuStoreForEngine(const EngineInfo &engine) {
    JsEngineHost::MenuStore store;
    fcitx::RawConfig raw;
    fcitx::readAsIni(raw, fcitx::StandardPathsType::PkgConfig,
                     menuConfigPath(engine.id));
    // The whole file, not just the declared keys: the host drops what the
    // manifest no longer declares, and that difference is what makes its
    // seeding rewrite the file without the stale entries.
    for (const auto &name : raw.subItems()) {
        const auto *value = raw.valueByPath(name);
        if (value != nullptr && (*value == "True" || *value == "False")) {
            store.initial[decodeOptionName(name)] = *value == "True";
        }
    }
    store.onChange = [this, engineId = engine.id](
                         const std::vector<std::pair<std::string, bool>>
                             &values) {
        handleMenuValuesChanged(engineId, values);
    };
    return store;
}

void InputMethodEngine::handleMenuValuesChanged(
    const std::string &engineId,
    const std::vector<std::pair<std::string, bool>> &values) {
    // Persist from the callback payload: the first notification fires inside
    // JsEngineHost::load(), before loadedEngines_ holds the engine.
    fcitx::RawConfig raw;
    for (const auto &[key, value] : values) {
        raw.setValueByPath(encodeOptionName(key), value ? "True" : "False");
    }
    fcitx::safeSaveAsIni(raw, fcitx::StandardPathsType::PkgConfig,
                         menuConfigPath(engineId));
    // A value change can alter the attach set through hiddenWhen, so
    // recompose. jsHost, never engineFor — its miss path loads, and the
    // first notification arrives from inside load() itself; that window has
    // no session for this engine either.
    if (jsHost(engineId) == nullptr) {
        return;
    }
    const auto *engine = engineById(engineId);
    if (engine == nullptr) {
        return;
    }
    for (const auto &[inputContext, session] : sessions_) {
        if (session->engineId() == engineId) {
            composeStatusActions(*engine, inputContext);
        }
    }
}

bool InputMethodEngine::menuItemValue(const std::string &engineId,
                                      const std::string &key) {
    auto *host = jsHost(engineId);
    if (host == nullptr) {
        return false;
    }
    return host->menuValue(key).value_or(false);
}

void InputMethodEngine::flipMenuItem(const std::string &engineId,
                                     const std::string &key) {
    auto *host = jsHost(engineId);
    if (host == nullptr) {
        // A parked engine's actions can stay attached (and clickable) until
        // the next activate; the click degrades to a no-op.
        return;
    }
    host->flipMenuValue(key);
}

bool InputMethodEngine::currentUIIsKimpanel() const {
    return instance_->userInterfaceManager().currentUI() == "kimpanel";
}

bool InputMethodEngine::fullwidthActive(const EngineInfo &engine) const {
    return fullwidthAvailable(engine) && fullwidthSwitch_.on(engine.id);
}

void InputMethodEngine::setSwitch(EngineSwitchAction &action,
                                  const std::string &engineId, bool enabled) {
    auto &engineSwitch = action.engineSwitch();
    if (!engineSwitch.set(engineId, enabled)) {
        return;
    }
    MACISHTYPE_INFO() << engineId << ": " << engineSwitch.logLabel()
                      << (enabled ? " on" : " off");
    // Parked contexts too: the tray shows the last focused one, and an
    // engine can write after focus has left.
    for (const auto *sessions : {&sessions_, &keptSessions_}) {
        for (const auto &[inputContext, session] : *sessions) {
            if (session->engineId() == engineId) {
                action.update(inputContext);
            }
        }
    }
}

bool InputMethodEngine::flipSwitch(EngineSwitchAction &action,
                                   const std::string &engineId) {
    auto &engineSwitch = action.engineSwitch();
    setSwitch(action, engineId, !engineSwitch.on(engineId));
    if (auto *host = jsHost(engineId)) {
        host->dispatchToggleChange(engineSwitch.toggleKey());
    }
    return engineSwitch.on(engineId);
}

EngineInfo *
InputMethodEngine::engineForContext(fcitx::InputContext *inputContext) {
    if (inputContext == nullptr) {
        return nullptr;
    }
    const auto *entry = instance_->inputMethodEntry(inputContext);
    return entry != nullptr ? engineForEntry(*entry) : nullptr;
}

void InputMethodEngine::launchFindInputCode(
    fcitx::InputContext *inputContext) {
    const auto *engine = engineForContext(inputContext);
    if (engine == nullptr || !findInputCodeAvailable(*engine)) {
        return;
    }
    lookupService_->setLaunchRequest(engine->id,
                                     resolveLookupQuery(inputContext));
    fcitx::startProcess({findInputCodeProgram()});
}

bool InputMethodEngine::findInputCodeAvailable(const EngineInfo &engine) const {
    std::error_code errorCode;
    return engine.manifest.reverseLookup && lookupService_ != nullptr &&
           std::filesystem::exists(findInputCodeProgram(), errorCode);
}

std::string
InputMethodEngine::resolveLookupQuery(fcitx::InputContext *inputContext) {
    // The client's current selection, read before the window takes focus.
    if (!inputContext->capabilityFlags().test(
            fcitx::CapabilityFlag::SurroundingText)) {
        return {};
    }
    const auto &surrounding = inputContext->surroundingText();
    return surrounding.isValid() ? surrounding.selectedText() : std::string();
}

std::string InputMethodEngine::findInputCodeProgram() const {
    if (libraryPath_.empty()) {
        return {};
    }
    return (libraryPath_.parent_path() / "libexec" /
            "macishtype-find-input-code")
        .string();
}

bool InputMethodEngine::servesLookup(const EngineInfo &engine) const {
    auto failure = failedEngines_.find(engine.id);
    return engine.manifest.reverseLookup &&
           (failure == failedEngines_.end() ||
            failure->second != EngineFailure::FolderGone);
}

EngineInfo *InputMethodEngine::lookupEngine(const std::string &engineId) {
    auto *engine = engineById(engineId);
    return engine != nullptr && servesLookup(*engine) ? engine : nullptr;
}

std::vector<LookupService::EngineRow> InputMethodEngine::lookupEngineList() {
    // In the order the current input method group lists them, as the
    // switcher does; the engines it leaves out follow by folder name.
    const auto &items =
        instance_->inputMethodManager().currentGroup().inputMethodList();
    auto positionInGroup = [&items](const EngineInfo &engine) {
        const std::string name = uniqueNameForEngine(engine);
        return std::find_if(items.begin(), items.end(),
                            [&name](const fcitx::InputMethodGroupItem &item) {
                                return item.name() == name;
                            }) -
               items.begin();
    };
    std::vector<const EngineInfo *> listed;
    for (const auto &engine : engines_) {
        if (servesLookup(engine)) {
            listed.push_back(&engine);
        }
    }
    std::stable_sort(listed.begin(), listed.end(),
                     [&positionInGroup](const EngineInfo *lhs,
                                        const EngineInfo *rhs) {
                         return positionInGroup(*lhs) < positionInGroup(*rhs);
                     });
    std::vector<LookupService::EngineRow> rows;
    for (const auto *engine : listed) {
        rows.emplace_back(engine->id, safeDisplayName(*engine),
                          engine->iconName);
    }
    return rows;
}

InputEngine *InputMethodEngine::loadedEngine(const std::string &engineId) {
    auto found = loadedEngines_.find(engineId);
    return found != loadedEngines_.end() ? found->second.get() : nullptr;
}

JsEngineHost *InputMethodEngine::jsHost(const std::string &engineId) {
    auto *engine = dynamic_cast<JavaScriptEngine *>(loadedEngine(engineId));
    return engine != nullptr ? &engine->host() : nullptr;
}

void InputMethodEngine::unloadLookupEngine(const std::string &engineId) {
    for (const auto *sessions : {&sessions_, &keptSessions_}) {
        for (const auto &[inputContext, session] : *sessions) {
            if (session->engineId() == engineId) {
                return;
            }
        }
    }
    if (auto *loaded = loadedEngine(engineId)) {
        loaded->releaseReverseLookup();
    }
    unloadEngine(engineId);
    MACISHTYPE_INFO() << "Unloaded the engine Find Input Code loaded: "
                      << engineId;
}

void InputMethodEngine::unloadEngine(const std::string &engineId) {
    if (lookupService_) {
        lookupService_->dropEngine(engineId);
    }
    loadedEngines_.erase(engineId);
    // The engine's storage listeners went with it.
    watcher_->unwatchStorage(engineId);
}

void InputMethodEngine::deactivate(const fcitx::InputMethodEntry &entry,
                                   fcitx::InputContextEvent &event) {
    FCITX_UNUSED(entry);
    clearFailurePrompt(event.inputContext());
    // Focus-out is the one deactivation where the committable client
    // preedit is committed before we run; every other (a by-hand
    // input-method switch) leaves the staged prefix for us to commit.
    parkSession(event.inputContext(),
                event.type() == fcitx::EventType::InputContextFocusOut);
}

void InputMethodEngine::parkSession(fcitx::InputContext *inputContext,
                                    bool focusOut) {
    auto found = sessions_.find(inputContext);
    if (found == sessions_.end()) {
        return;
    }
    found->second->deactivate(focusOut);
    std::string engineId = found->second->engineId();
    keptSessions_[inputContext] = std::move(found->second);
    sessions_.erase(found);
    applyStaleReloadIfIdle(engineId);
}

void InputMethodEngine::reset(const fcitx::InputMethodEntry &entry,
                              fcitx::InputContextEvent &event) {
    FCITX_UNUSED(entry);
    auto found = sessions_.find(event.inputContext());
    if (found != sessions_.end()) {
        found->second->resetFromClient();
    }
    clearFailurePrompt(event.inputContext());
}

EngineInfo *InputMethodEngine::engineById(const std::string &engineId) {
    for (auto &engine : engines_) {
        if (engine.id == engineId) {
            return &engine;
        }
    }
    return nullptr;
}

void InputMethodEngine::rescanEngineFolders() {
    // Queued folder events must be pending for the drop below to catch them.
    watcher_->handleEvents();
    // Snapshot before scanning: mtimes have whole-second granularity, so
    // reading the timestamp afterwards could hide a folder that appeared
    // within the recording second forever; an occasional redundant
    // CheckUpdate accept is the cheaper failure.
    int64_t snapshot = fcitx::StandardPaths::global().timestamp(
        fcitx::StandardPathsType::PkgData, "macishtype/engines");
    std::vector<std::filesystem::path> foldersWithoutEngine;
    auto discovered = discoverEngines(languages_, defaultLanguage_,
                                      &foldersWithoutEngine);
    sawFolderWithoutEngine_ = !foldersWithoutEngine.empty();
    // A folder of the user's that holds no engine (being written, or broken)
    // raises no root event when it comes to hold one, so its top level is
    // watched as a folder made later is (see reconcileFoundFolder). The
    // scan fcitx makes at startup arms the ones already there. A listed
    // engine's folder has the engine's own watches.
    for (const auto &folder : foldersWithoutEngine) {
        std::string name = folder.filename().string();
        if (inUserLayer(folder) && engineById(name) == nullptr) {
            watcher_->watchFolder(name, folder);
        }
    }
    for (auto &engine : discovered) {
        auto position = std::lower_bound(
            engines_.begin(), engines_.end(), engine,
            [](const EngineInfo &lhs, const EngineInfo &rhs) {
                return lhs.id < rhs.id;
            });
        if (position != engines_.end() && position->id == engine.id) {
            // Known engines are the per-engine watcher's concern; leaving
            // them untouched keeps loaded engines undisturbed.
            continue;
        }
        if (announcedOnly_ && inUserLayer(engine.root) &&
            foundFolders_.count(engine.id) == 0) {
            // Keeps CheckUpdate live for it, as a folder with no engine does.
            sawFolderWithoutEngine_ = true;
            continue;
        }
        MACISHTYPE_INFO() << "Engine discovered: " << engine.id;
        auto inserted = engines_.insert(position, std::move(engine));
        applyManifest(*inserted);
        watcher_->watchEngine(inserted->id, inserted->root);
        // The folder changes that brought this engine in are what the scan
        // just read; reconciling them would announce it as updated.
        watcher_->dropRootChanges(inserted->id);
    }
    // Every found folder is listed now, except one whose manifest was being
    // written, or which was being replaced, as the scan read it. That one is
    // announced again once it holds an engine.
    for (const auto &[name, displayName] : std::exchange(foundFolders_, {})) {
        settleNoticeLine(name, EngineChange::Added);
    }
    // The Update button applies everything at once: deferred reloads too.
    // Vanished folders are skipped — their teardown belongs to the root
    // reconcile, which may still be inside its debounce window.
    auto pending = std::move(pendingReloads_);
    pendingReloads_.clear();
    for (const auto &engineId : pending) {
        const auto *engine = engineById(engineId);
        std::error_code errorCode;
        if (engine == nullptr ||
            !std::filesystem::is_directory(engine->root, errorCode)) {
            continue;
        }
        reloadEngine(engineId);
    }
    enginesTimestamp_ = snapshot;
}

void InputMethodEngine::reconcileEngineFolder(const std::string &name,
                                              const std::string &changedFile,
                                              bool ownFolder) {
    EngineInfo *engine = engineById(name);
    if (engine == nullptr) {
        reconcileFoundFolder(name);
        return;
    }
    auto resolved = discoverEngine(name, languages_, defaultLanguage_);
    const bool incoming = incomingFolders_.count(name) != 0;
    std::error_code errorCode;
    if (failedEngines_.count(name) == 0 &&
        std::filesystem::is_directory(engine->root, errorCode) &&
        (!resolved || resolved->root == engine->root)) {
        // A live engine still served from its own folder, whatever another
        // layer has under the name short of an engine. One put in its place
        // may still be coming in: what the old one loaded serves until the
        // new one is quiet and holds an engine, so nothing may reload it
        // earlier. Each time the folder goes quiet comes back here, with
        // what changed. An engine that then fails to load is reported as
        // one broken in place is.
        if (changedFile.empty()) {
            if (ownFolder) {
                MACISHTYPE_INFO() << "Engine folder replaced, keeping the "
                                     "loaded version until it holds an "
                                     "engine: "
                                  << name;
                watcher_->watchEngine(name, engine->root, true);
                incomingFolders_.insert(name);
                staleEngines_.erase(name);
                pendingReloads_.erase(name);
                settleNoticeLine(name, EngineChange::UpdatedManually);
            }
            return;
        }
        if (!resolved) {
            resolved = readEngineFolder(name, engine->root, languages_,
                                        defaultLanguage_);
        }
        if (!resolved) {
            return;
        }
    }
    if (!resolved) {
        // No layer holds an engine, but a directory may still exist (a
        // restore-in-progress copy whose manifest or table lands after the
        // folder event, or a higher-layer shadow mid-creation).
        std::filesystem::path existingDir;
        for (const auto &candidate :
             fcitx::StandardPaths::global().locateAll(
                 fcitx::StandardPathsType::PkgData,
                 std::filesystem::path("macishtype/engines") / name)) {
            if (std::filesystem::is_directory(candidate, errorCode)) {
                existingDir = candidate;
                break;
            }
        }
        if (!existingDir.empty()) {
            // Only re-root a FAILED engine (parked when its folder vanished,
            // or one that did not load): re-arm its content watch on the
            // directory so the manifest landing drives recovery. A live or
            // never-activated engine is left untouched — the directory is
            // an incomplete shadow, and repointing root onto it would break
            // a working engine over an unrelated mkdir; its own layer still
            // serves it.
            if (failedEngines_.count(name) != 0) {
                engine->root = existingDir;
                watcher_->watchEngine(engine->id, engine->root);
            }
            return;
        }
        // Folder gone from every layer: tear down like a reload would,
        // then park the engine until the folder returns or fcitx5
        // restarts — its entry cannot leave fcitx's list at runtime.
        endSessionsOf(name);
        unloadEngine(name);
        watcher_->unwatchEngine(name);
        // The engine's icon theme entry deliberately stays. The entry cannot
        // leave fcitx's list, so removing the icon would only turn a stale
        // icon into a missing one; and keeping the file name lets a restored
        // folder just re-point the link, which no panel has to rescan to
        // notice. A folder that never comes back is cleaned up by the sweep
        // on the next start.
        failedEngines_[name] = EngineFailure::FolderGone;
        pendingReloads_.erase(name);
        staleEngines_.erase(name);
        incomingFolders_.erase(name);
        MACISHTYPE_INFO() << "Engine folder removed: " << name;
        noteEngineChange(name, EngineChange::Removed);
        return;
    }
    // Folder back (or the winning layer changed): refresh the cached
    // location before reloading — the old root may be a deleted user-layer
    // path shadowing a still-present system copy — and re-arm the content
    // watch, which died with the old directory. Recovery is deliberately
    // not gated on AutoReloadEngines: reviving a dead engine disturbs
    // nobody's typing, and the removal tip promises it.
    engine->root = resolved->root;
    engine->storageRoot = resolved->storageRoot;
    incomingFolders_.erase(name);
    // The icon is deliberately not copied here: reloadEngine below re-resolves
    // it against the new root, which is also where the icon-theme entry is
    // refreshed.
    watcher_->watchEngine(engine->id, engine->root);
    const std::string file =
        !changedFile.empty() && !incoming ? changedFile
        : resolved->type == EngineType::Cin ? resolved->manifest.entry
                                            : "manifest.json";
    noteEngineChange(engine->id, EngineChange::Updated, file);
    reloadWhenIdle(engine->id, file, false);
}

void InputMethodEngine::reconcileFoundFolder(const std::string &name) {
    // The user layer shadows every other, so a folder there is the one
    // discovery will list.
    auto folder = userEnginesDirectory() / name;
    std::error_code errorCode;
    if (!isValidEngineId(name) ||
        !std::filesystem::is_directory(folder, errorCode)) {
        watcher_->unwatchFolder(name);
        forgetFoundFolder(name);
        return;
    }
    // Newly watched, it comes back here once it is quiet. One announced
    // before was another folder in its place.
    if (watcher_->watchFolder(name, folder)) {
        forgetFoundFolder(name);
        return;
    }
    auto engine = readEngineFolder(name, folder, languages_, defaultLanguage_);
    // Discovery lists an engine whose entry is missing or whose table does
    // not load, to fail when used; that is nothing to announce. An entry in
    // a subfolder is taken on trust, as the watch does not reach there.
    if (!engine || (!engineIsWhole(*engine) &&
                    !entryPath(*engine).has_parent_path())) {
        forgetFoundFolder(name);
        return;
    }
    std::string displayName = safeDisplayName(*engine);
    auto [found, inserted] = foundFolders_.try_emplace(name, displayName);
    if (inserted) {
        MACISHTYPE_INFO() << "Engine folder found, listed at the next update: "
                          << name;
        noteEngineChange(name, EngineChange::Added);
        return;
    }
    // A name that changed reaches a line still showing (a table read while
    // it was still being copied, a manifest edited before the update).
    if (found->second != displayName) {
        found->second = std::move(displayName);
        const auto &changes = reloadNotice_.changes;
        if (std::any_of(changes.begin(), changes.end(),
                        [&name](const NoticeEntry &entry) {
                            return entry.engineId == name &&
                                   entry.change == EngineChange::Added;
                        })) {
            refreshReloadNotice();
        }
    }
}

void InputMethodEngine::forgetFoundFolder(const std::string &name) {
    if (foundFolders_.erase(name) != 0) {
        settleNoticeLine(name, EngineChange::Added);
    }
}

AssociatedSelectionKeys InputMethodEngine::associatedSelectionKeys() const {
    return parseAssociatedSelectionKeys(config_.associatedSelectionKeys.value())
        .value_or(AssociatedSelectionKeys::FollowEngine);
}

EngineInfo *
InputMethodEngine::engineForEntry(const fcitx::InputMethodEntry &entry) {
    std::string_view uniqueName = entry.uniqueName();
    if (uniqueName.size() <= kUniqueNamePrefix.size() ||
        uniqueName.substr(0, kUniqueNamePrefix.size()) != kUniqueNamePrefix) {
        return nullptr;
    }
    std::string_view engineId = uniqueName.substr(kUniqueNamePrefix.size());
    for (auto &engine : engines_) {
        if (engine.id == engineId) {
            return &engine;
        }
    }
    return nullptr;
}

InputEngine *InputMethodEngine::engineFor(EngineInfo &engine) {
    if (auto *loaded = loadedEngine(engine.id)) {
        return loaded;
    }
    if (failedEngines_.count(engine.id) != 0) {
        return nullptr;
    }
    return loadEngine(engine);
}

InputEngine *InputMethodEngine::loadEngine(EngineInfo &engine) {
    if (!applyManifestFromDisk(engine)) {
        return nullptr;
    }
    std::unique_ptr<InputEngine> loaded;
    switch (engine.type) {
    case EngineType::JavaScript:
        loaded = loadJavaScriptEngine(engine);
        break;
    case EngineType::Cin:
        loaded = loadCinEngine(engine);
        break;
    }
    if (!loaded) {
        MACISHTYPE_ERROR() << "Engine failed to load, disabled until it "
                              "changes on disk: "
                           << engine.id;
        failedEngines_[engine.id] = EngineFailure::Load;
        noteEngineChange(engine.id, EngineChange::LoadFailed);
        return nullptr;
    }
    auto [stored, inserted] =
        loadedEngines_.try_emplace(engine.id, std::move(loaded));
    FCITX_UNUSED(inserted);
    return stored->second.get();
}

std::unique_ptr<JavaScriptEngine>
InputMethodEngine::loadJavaScriptEngine(const EngineInfo &engine) {
    auto settings = engineSettings_.find(engine.id);
    // Each `manifest.toggle` key reads and writes the same switch as its
    // hotkey and status-area action while the capability resolves
    // available. Installed before load because engines may read the toggle
    // while their entry module evaluates. Manifest `menu` keys are a separate
    // namespace and never alias it.
    std::map<std::string, JsEngineHost::ToggleDelegate> toggleDelegates;
    for (auto *action : {&fullwidthAction_, &simplifiedAction_}) {
        if (!action->available(engine)) {
            continue;
        }
        toggleDelegates.emplace(
            action->engineSwitch().toggleKey(),
            JsEngineHost::ToggleDelegate{
                [action, engineId = engine.id]() {
                    return action->engineSwitch().on(engineId);
                },
                [this, action, engineId = engine.id](bool enabled) {
                    setSwitch(*action, engineId, enabled);
                },
            });
    }
    auto loaded = JavaScriptEngine::load({
        .engineId = engine.id,
        .engineRoot = engine.root,
        .storageRoot = engine.storageRoot,
        .settingsValuesJson = settings != engineSettings_.end()
                                  ? settings->second->valuesToJson()
                                  : std::string("{}"),
        .manifest = engine.manifest,
        .languages = languages_,
        .toggleDelegates = std::move(toggleDelegates),
        .menuStore = menuStoreForEngine(engine),
        .eventLoop = &hostEventLoop_,
        .intl = intlCache_,
    });
    if (!loaded) {
        return nullptr;
    }
    auto *host = &loaded->host();

    // Storage watches follow the engine's `storage` listener count; the
    // observer replays the state accumulated while the entry module
    // evaluated.
    host->setStorageListeningObserver(
        [this, engineId = engine.id, host](bool active) {
            if (!active) {
                watcher_->unwatchStorage(engineId);
            } else if (host->ensureStorageRoot()) {
                watcher_->watchStorage(engineId, host->storageRoot());
            } else {
                MACISHTYPE_INFO() << "Not watching the storage of " << engineId
                                  << ", the engine folder is gone";
                watcher_->unwatchStorage(engineId);
            }
        });

    // The watcher callback's folder check applies here too: a recovery that
    // lands after an rm -rf, before the root reconcile, must not reload.
    host->setFetchRecoveryObserver(
        [this, engineId = engine.id](const std::string &path) {
            const auto *found = engineById(engineId);
            std::error_code errorCode;
            if (found == nullptr ||
                !std::filesystem::is_directory(found->root, errorCode)) {
                return;
            }
            handleEngineEdit(engineId, path);
        });

    return loaded;
}

std::unique_ptr<CinEngine>
InputMethodEngine::loadCinEngine(const EngineInfo &engine) {
    auto tablePath = containedFile(engine.root, engine.manifest.entry);
    if (tablePath.empty()) {
        MACISHTYPE_ERROR() << "CIN table missing or outside the engine "
                              "folder: "
                           << engine.root / engine.manifest.entry;
        return nullptr;
    }
    std::string error;
    auto loaded =
        CinEngine::load(engine.id, tablePath, engine.manifest.intendedLanguage,
                        coreServices_.fontCoverage(), intlCache_, &error);
    if (!loaded) {
        MACISHTYPE_ERROR() << "CIN table does not load: " << tablePath << ": "
                           << error;
    }
    return loaded;
}

bool InputMethodEngine::outputToSimplifiedAvailable(
    const EngineInfo &engine) const {
    return outputToSimplifiedRequested(engine.manifest.outputToSimplified,
                                       engine.manifest.intendedLanguage) &&
           traditionalToSimplified_.available();
}

bool InputMethodEngine::outputToSimplifiedActive(
    const EngineInfo &engine) const {
    return outputToSimplifiedAvailable(engine) &&
           simplifiedSwitch_.on(engine.id);
}

void InputMethodEngine::convertCommit(fcitx::InputContext *inputContext,
                                      std::string &text) {
    // Every context's commits come through here, most of them other input
    // methods'.
    if (!simplifiedSwitch_.any()) {
        return;
    }
    const EngineInfo *engine = engineForContext(inputContext);
    if (engine == nullptr) {
        return;
    }
    // The committing session's engine over the context's: an activate that
    // ends a session still active for another engine commits its staged text
    // after the context has switched input methods.
    if (auto session = sessions_.find(inputContext);
        session != sessions_.end()) {
        engine = engineById(session->second->engineId());
    }
    if (engine != nullptr && outputToSimplifiedActive(*engine)) {
        text = traditionalToSimplified_.convert(text);
        if (!traditionalToSimplified_.available()) {
            // The transform failed to open, once: take the toggle down where
            // it shows.
            recomposeAllStatusActions();
        }
    }
}

std::unique_ptr<EngineSession>
InputMethodEngine::createSession(InputEngine *loaded,
                                 fcitx::InputContext *inputContext) {
    auto session = std::make_unique<EngineSession>(
        loaded, inputContext, intlCache_, alertSound_, instance_->eventLoop());
    if (session->valid()) {
        return session;
    }
    failedConstructions_[inputContext] = loaded->id();
    return nullptr;
}

std::vector<fcitx::InputContext *>
InputMethodEngine::endSessionsOf(const std::string &engineId) {
    for (auto it = keptSessions_.begin(); it != keptSessions_.end();) {
        it = it->second->engineId() == engineId ? keptSessions_.erase(it)
                                                : std::next(it);
    }
    // Collected first: deactivate runs the engine's hooks and commits.
    std::vector<fcitx::InputContext *> ended;
    for (const auto &[inputContext, session] : sessions_) {
        if (session->engineId() == engineId) {
            ended.push_back(inputContext);
        }
    }
    for (auto *inputContext : ended) {
        sessions_[inputContext]->deactivate(false);
        sessions_.erase(inputContext);
    }
    return ended;
}

std::optional<std::string>
InputMethodEngine::reloadTrigger(const EngineInfo &engine,
                                 const std::set<std::string> &changedPaths) {
    if (auto *host = jsHost(engine.id)) {
        if (auto trigger = host->reloadTrigger(changedPaths)) {
            return trigger;
        }
    } else {
        for (const auto &path : manifestAndEntryPaths(engine)) {
            if (changedPaths.count(path) != 0) {
                return path;
            }
        }
    }
    if (engine.type == EngineType::Cin) {
        std::error_code errorCode;
        auto root = std::filesystem::canonical(engine.root, errorCode);
        for (const auto &path : changedPaths) {
            std::filesystem::path changed(path);
            if (changed.parent_path() == root &&
                isFolderTableName(changed.filename().string())) {
                return path;
            }
        }
    }
    for (const auto &candidate :
         iconCandidatePaths(engine.root, engine.manifest.icon)) {
        if (changedPaths.count(candidate) != 0) {
            return candidate;
        }
    }
    MACISHTYPE_DEBUG() << "Ignoring untracked file change(s) in "
                       << engine.id;
    return std::nullopt;
}

bool InputMethodEngine::engineInUse(const std::string &engineId) const {
    return std::any_of(sessions_.begin(), sessions_.end(),
                       [&engineId](const auto &entry) {
                           return entry.second->engineId() == engineId;
                       });
}

void InputMethodEngine::handleEngineEdit(const std::string &engineId,
                                         const std::string &path) {
    auto file = fileName(path);
    if (!*config_.autoReloadEngines) {
        deferToUpdate(engineId, file);
        return;
    }
    noteEngineChange(engineId, EngineChange::Updated, file);
    reloadWhenIdle(engineId, file, true);
}

void InputMethodEngine::reloadWhenIdle(const std::string &engineId,
                                       const std::string &file, bool gated) {
    // Swapping the engine would end a session mid-typing; the old one keeps
    // serving until no context has it activated, or another context
    // activates it.
    if (engineInUse(engineId)) {
        staleEngines_[engineId] = {file, gated};
        MACISHTYPE_INFO() << "Engine changed on disk, reload deferred while "
                             "a session has it active: "
                          << engineId;
        return;
    }
    reloadEngine(engineId);
}

void InputMethodEngine::deferToUpdate(const std::string &engineId,
                                      const std::string &file) {
    staleEngines_.erase(engineId);
    pendingReloads_.insert(engineId);
    noteEngineChange(engineId, EngineChange::UpdatedManually, file);
    MACISHTYPE_INFO() << "Engine changed on disk, reload deferred to the "
                         "next update: "
                      << engineId;
}

void InputMethodEngine::retireSession(fcitx::InputContext *inputContext) {
    auto found = sessions_.find(inputContext);
    if (found == sessions_.end()) {
        return;
    }
    std::string engineId = found->second->engineId();
    sessions_.erase(found);
    applyStaleReloadIfIdle(engineId);
}

void InputMethodEngine::applyStaleReloadIfIdle(const std::string &engineId) {
    if (staleEngines_.count(engineId) != 0 && !engineInUse(engineId)) {
        applyStaleReload(engineId);
    }
}

void InputMethodEngine::applyStaleReload(const std::string &engineId) {
    auto stale = staleEngines_.find(engineId);
    if (stale == staleEngines_.end()) {
        return;
    }
    // The option may have gone off since the edit was seen.
    if (stale->second.gated && !*config_.autoReloadEngines) {
        std::string file = stale->second.file;
        deferToUpdate(engineId, file);
        return;
    }
    reloadEngine(engineId);
}

void InputMethodEngine::reloadEngine(const std::string &engineId) {
    MACISHTYPE_INFO() << "Engine changed on disk, reloading: " << engineId;
    staleEngines_.erase(engineId);
    // Constructors that failed on the old engine get another try on the new
    // one, at the context's next key.
    for (auto it = failedConstructions_.begin();
         it != failedConstructions_.end();) {
        it = it->second == engineId ? failedConstructions_.erase(it)
                                    : std::next(it);
    }

    auto affected = endSessionsOf(engineId);
    unloadEngine(engineId);

    EngineInfo *engine = engineById(engineId);
    if (engine == nullptr) {
        return;
    }
    // Loading waits for the next session, unless one is waiting already.
    if (affected.empty()) {
        applyManifestFromDisk(*engine);
        return;
    }
    auto *loaded = loadEngine(*engine);
    if (loaded == nullptr) {
        return;
    }
    // A reload rebuilds these sessions outside any activate, and starting
    // them is also what re-attaches their status actions (the old per-engine
    // ones died when applyManifestFromDisk rebuilt them).
    for (auto *inputContext : affected) {
        startSession(*engine, loaded, inputContext);
    }
}

bool InputMethodEngine::applyManifestFromDisk(EngineInfo &engine) {
    // Ahead of the erase below, which can take a vanished folder's restart
    // need with it.
    const bool restartWasNeeded = restartWouldHelp();
    failedEngines_.erase(engine.id);
    // All on-disk state applies, so a deferred edit is served; leaving it
    // would pin CheckUpdate true and force a redundant reload.
    pendingReloads_.erase(engine.id);
    settleNoticeLine(engine.id, EngineChange::UpdatedManually);
    // The manifest and the entry are one disk snapshot, so a folder that no
    // longer holds an engine fails the load; the failed-engine retry path
    // picks it up once it does again. Reading the whole folder also lets an
    // engine change between JS and CIN.
    auto read =
        readEngineFolder(engine.id, engine.root, languages_, defaultLanguage_);
    if (!read) {
        MACISHTYPE_ERROR() << "Engine failed to load, its folder no longer "
                              "holds an engine: "
                           << engine.id;
        failedEngines_[engine.id] = EngineFailure::Load;
        noteEngineChange(engine.id, EngineChange::LoadFailed);
        return false;
    }
    // Manifest edits apply too (settings defaults, modules, candidate
    // window), except the fields fcitx froze at registration — see
    // EntryFields.
    engine.type = read->type;
    engine.manifest = std::move(read->manifest);
    // Even a manifest that kept its old parse result rebuilds all of it:
    // icon file changes count too, served live through the subMode
    // overrides, and persisted settings re-layer over the fresh defaults.
    applyManifest(engine);

    if (entryDrifted(engine)) {
        MACISHTYPE_INFO() << "Entry fields changed, restart fcitx5 to update "
                             "the input method list: "
                          << engine.id;
        // The manifest is applied only now, which can be well after the
        // notice went out; a restart that just became necessary joins it.
        if (!restartWasNeeded) {
            refreshReloadNotice();
        }
    }
    return true;
}

bool InputMethodEngine::restartWouldHelp() const {
    return entryFieldsStale() ||
           std::any_of(failedEngines_.begin(), failedEngines_.end(),
                       [](const auto &failure) {
                           return failure.second == EngineFailure::FolderGone;
                       });
}

void InputMethodEngine::noteEngineChange(const std::string &engineId,
                                         EngineChange change,
                                         const std::string &file) {
    if (!reloadNoticeEnabled()) {
        return;
    }
    auto &changes = reloadNotice_.changes;
    changes.erase(std::remove_if(changes.begin(), changes.end(),
                                 [&engineId](const NoticeEntry &entry) {
                                     return entry.engineId == engineId;
                                 }),
                  changes.end());
    changes.push_back({engineId, change, file});
    refreshReloadNotice();
}

void InputMethodEngine::settleNoticeLine(const std::string &engineId,
                                         EngineChange change) {
    auto &changes = reloadNotice_.changes;
    auto line = std::find_if(changes.begin(), changes.end(),
                             [&](const NoticeEntry &entry) {
                                 return entry.engineId == engineId &&
                                        entry.change == change;
                             });
    if (line == changes.end()) {
        return;
    }
    changes.erase(line);
    refreshReloadNotice();
}

bool InputMethodEngine::reloadNoticeEnabled() {
    return *config_.notifyOnReload &&
           instance_->addonManager().addon("notifications", true) != nullptr;
}

void InputMethodEngine::refreshReloadNotice() {
    if (!reloadNoticeEnabled()) {
        return;
    }
    reloadNoticeTimer_ = scheduleOneShot(
        instance_->eventLoop(), kNoticeCoalesceMicroseconds, [this] {
            reloadNoticeTimer_.reset();
            publishReloadNotice();
        });
}

void InputMethodEngine::publishReloadNotice() {
    // A pressed Update Now closes the notice and clears its lines, so it
    // goes first; what this publish has not shown yet comes after it.
    if (noticeUpdate_) {
        refreshReloadNotice();
        return;
    }
    auto *notifications = instance_->addonManager().addon("notifications",
                                                          true);
    if (notifications == nullptr) {
        return;
    }
    auto nameOf = [this](const std::string &engineId) {
        if (const auto *engine = engineById(engineId)) {
            return safeDisplayName(*engine);
        }
        auto found = foundFolders_.find(engineId);
        return found != foundFolders_.end() ? found->second : engineId;
    };
    // `alone` is the body when the line is the notice's only one, with
    // `summary` as its title; `combined` stands in a multi-line body.
    struct Line {
        std::string summary;
        std::string alone;
        std::string combined;
    };
    std::vector<Line> lines;
    // An update gets a line per engine, since each names its own file.
    for (const auto &entry : reloadNotice_.changes) {
        if (entry.change != EngineChange::Updated &&
            entry.change != EngineChange::UpdatedManually) {
            continue;
        }
        std::string title = fcitx::stringutils::replaceAll(
            translated("“%1” engine updated"), "%1", nameOf(entry.engineId));
        std::string body = fcitx::stringutils::replaceAll(
            entry.change == EngineChange::Updated
                ? translated("Detected a change to %1; reloading "
                             "automatically.")
                : translated("Detected a change to %1. Press Update in the "
                             "input method settings to reload manually."),
            "%1", entry.file);
        lines.push_back({title, body, title + " · " + body});
    }
    // Found folders, failures and removals group their engines into one
    // line each, so a hint has to read right for one and for several.
    auto addGroup = [&](EngineChange kind, const char *lineFormat,
                        const char *hint, const char *groupSummary) {
        std::vector<std::string> names;
        for (const auto &entry : reloadNotice_.changes) {
            if (entry.change == kind) {
                names.push_back(fcitx::stringutils::replaceAll(
                    translated("“%1”"), "%1", nameOf(entry.engineId)));
            }
        }
        if (names.empty()) {
            return;
        }
        std::string line = fcitx::stringutils::replaceAll(
            translated(lineFormat), "%1",
            fcitx::stringutils::join(names, translated(", ")));
        line += " · " + translated(hint);
        lines.push_back({translated(groupSummary), line, line});
    };
    // The hint names the step after the list update too: listing an engine
    // does not add it to an input method group. fcitx5-configtool reads the
    // list as it opens, and nothing reaches a window already open.
    addGroup(EngineChange::Added, "%1 added to the engines folder",
             "After updating, use Add in the input method settings; reopen "
             "the settings if already open",
             "New engine found");
    addGroup(EngineChange::LoadFailed, "%1 failed to load",
             "See the fcitx5 log for details", "Engine load failed");
    addGroup(EngineChange::Removed, "%1 removed from disk",
             "Restore the folder to recover", "Engine removed from disk");
    // The restart line and action speak for every engine, not just this
    // round's: a rename or a vanished folder from an earlier, dismissed
    // notice still needs the restart, and it can stand alone.
    const bool restartHelps = restartWouldHelp();
    if (lines.empty() && !restartHelps) {
        // Every line was settled: nothing is left to show.
        closeReloadNotice(notifications);
        return;
    }
    std::string summary;
    std::vector<std::string> body;
    if (lines.size() == 1) {
        summary = lines.front().summary;
        body.push_back(lines.front().alone);
    } else {
        summary = translated("Engine status changed");
        for (const auto &line : lines) {
            body.push_back(line.combined);
        }
    }
    if (restartHelps) {
        body.push_back(
            translated("Restart fcitx5 to update the input method list"));
    }
    // The update does what configtool's Update does, which is what a found
    // folder or a waiting edit asks for. openSettings is kept for the press:
    // the notice closing clears the lines before the update runs.
    // canRestart() false means restart() would be a no-op, which a button
    // must not promise. Desktops without the actions capability drop both.
    auto noted = [this](EngineChange change) {
        return std::any_of(reloadNotice_.changes.begin(),
                           reloadNotice_.changes.end(),
                           [change](const NoticeEntry &entry) {
                               return entry.change == change;
                           });
    };
    const bool openSettings = noted(EngineChange::Added);
    std::vector<std::string> actions;
    if (openSettings || noted(EngineChange::UpdatedManually)) {
        actions.insert(actions.end(),
                       {"update", openSettings
                                      ? translated("Update and Open Settings")
                                      : translated("Update Now")});
    }
    if (restartHelps && instance_->canRestart()) {
        actions.insert(actions.end(), {"restart", translated("Restart Now")});
    }
    // No timeout: the notice waits to be dismissed, and that dismissal is
    // what ends the round it accumulates.
    reloadNotice_.id =
        notifications->call<fcitx::INotifications::sendNotification>(
            "MacishType", reloadNotice_.id, "input-keyboard", summary,
            escapeMarkup(fcitx::stringutils::join(body, "\n")),
            actions, 0,
            [this, openSettings](const std::string &action) {
                if (action == "restart") {
                    instance_->restart();
                } else if (action == "update") {
                    noticeUpdate_ = scheduleOneShot(
                        instance_->eventLoop(), 0, [this, openSettings] {
                            noticeUpdate_.reset();
                            updateFromNotice(openSettings);
                        });
                }
            },
            [this](uint32_t) { reloadNoticeDismissed(); });
}

void InputMethodEngine::closeReloadNotice(
    fcitx::AddonInstance *notifications) {
    if (reloadNotice_.id != 0) {
        notifications->call<fcitx::INotifications::closeNotification>(
            reloadNotice_.id);
        reloadNotice_.id = 0;
    }
}

void InputMethodEngine::reloadNoticeDismissed() {
    // Changes still waiting on the timer have not been seen, so they stay;
    // only the id goes, so the next send does not try to replace a closed
    // notification.
    reloadNotice_.id = 0;
    if (!reloadNoticeTimer_) {
        reloadNotice_ = {};
    }
}

void InputMethodEngine::updateFromNotice(bool openSettings) {
    // Servers take a notice down once a button on it is pressed, unless it
    // asked to stay (fcitx's notifications addon never does); closing it
    // here keeps any other server in step. The press ends the round as a
    // dismissal would.
    if (auto *notifications =
            instance_->addonManager().addon("notifications")) {
        closeReloadNotice(notifications);
    }
    reloadNoticeDismissed();
    MACISHTYPE_INFO() << "Updating the input method list from the reload "
                         "notice";
    const auto listedBefore = engines_.size();
    announcedOnly_ = true;
    instance_->inputMethodManager().refresh();
    announcedOnly_ = false;
    // Nothing to add when the folder was not whole after all.
    if (openSettings && engines_.size() > listedBefore) {
        MACISHTYPE_INFO() << "Opening the fcitx5 settings to add the engines "
                             "just listed";
        instance_->configure();
    }
    // The round is over, the need for a restart is not.
    if (restartWouldHelp()) {
        refreshReloadNotice();
    }
}

fcitx::AddonInstance *
AddonFactory::create(fcitx::AddonManager *manager) {
    // Before construction: option descriptions translate during member
    // initialization.
    registerTextDomain();
    return new InputMethodEngine(manager->instance());
}

} // namespace MacishType::Fcitx5

FCITX_ADDON_FACTORY_V2(macishtype, MacishType::Fcitx5::AddonFactory)
