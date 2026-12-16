#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <fcitx-config/configuration.h>
#include <fcitx-config/option.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/key.h>
#include <fcitx-utils/signals.h>
#include <fcitx/action.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addoninstance.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/inputmethodentry.h>
#include <fcitx/instance.h>

#include <MacishType/EngineHost.h>
#include <MacishType/HostSeams.h>
#include <MacishType/Intl.h>
#include <MacishType/TraditionalToSimplified.h>

#include "AlertSound.h"
#include "CoreAdapters.h"
#include "EngineDiscovery.h"
#include "EngineSettings.h"
#include "EngineWatcher.h"
#include "IconLinks.h"
#include "InputEngine.h"
#include "LookupService.h"
#include "Session.h"
#include "SoundTheme.h"

namespace MacishType::Fcitx5 {

// Runtime enum entries for the selection-keys picker; the tokens are the
// wire values written to the addon config.
inline FieldAnnotation associatedSelectionKeysAnnotation() {
    FieldAnnotation annotation;
    annotation.enumTokens = {"followEngine", "numbers", "shiftNumbers"};
    annotation.enumLabels = {translated("Follow engine"),
                             translated("Number keys"),
                             translated("Shift + number keys")};
    return annotation;
}

FCITX_CONFIGURATION(
    MacishTypeConfig,
    // configtool renders options in declaration order: typing behavior first,
    // then engine maintenance, with the reload toggle above its notification,
    // then the hotkeys in the order of their status-area actions.
    PickerOption associatedSelectionKeys{
        this, "AssociatedSelectionKeys",
        translated("Associated word selection keys"),
        std::string("followEngine"), fcitx::NoConstrain<std::string>{},
        fcitx::DefaultMarshaller<std::string>{},
        associatedSelectionKeysAnnotation()};
    fcitx::OptionWithAnnotation<bool, fcitx::ToolTipAnnotation> alertSound{
        this, "AlertSound",
        translated("Allow engines to play the alert sound"), true, {}, {},
        fcitx::ToolTipAnnotation(translated(
            "Engines decide when to play it. Which sound it is, and whether "
            "it is heard at all, follows the desktop's sound settings."))};
    fcitx::OptionWithAnnotation<std::string, fcitx::ToolTipAnnotation>
        defaultEngineLanguage{
            this, "DefaultEngineLanguage",
            translated("Default engine language"), std::string("zh-Hant"),
            {}, {},
            fcitx::ToolTipAnnotation(translated(
                "The language of engines that declare none, such as CIN "
                "tables: a language, or a language and script, such as "
                "zh-Hant, en or ja. Empty leaves them without a language. "
                "Takes effect after fcitx5 restarts."))};
    fcitx::Option<bool> autoReloadEngines{
        this, "AutoReloadEngines",
        translated("Auto-reload an engine when its files change"), true};
    fcitx::Option<bool> notifyOnReload{
        this, "NotifyOnReload",
        translated("Notify on engine folder changes"), true};
    // Toggles full-width characters for engines that declare fullwidthInput,
    // ending whatever the engine has up first. Empty clears it (the
    // status-area action still toggles).
    fcitx::KeyListOption fullwidthToggleKey{
        this, "FullwidthToggleKey", translated("Use Full-Width Characters"),
        {fcitx::Key("Shift+space")}, fcitx::KeyListConstrain()};
    // Toggles Simplified Chinese output for engines where outputToSimplified
    // is available. The default is fcitx's own conversion hotkey. Empty
    // clears it (the status-area action still toggles).
    fcitx::KeyListOption simplifiedToggleKey{
        this, "SimplifiedToggleKey",
        translated("Convert to Simplified Chinese"),
        {fcitx::Key("Control+Shift+F")}, fcitx::KeyListConstrain()};
    // Hotkey that opens the Find Input Code window, seeded with the selected
    // text. Empty clears it (status-area action still triggers). Default
    // Ctrl+Alt+L (GNOME's screen lock is Super+L, so no conflict there);
    // the modifier spells out as "Control" — fcitx drops the "Ctrl" alias.
    fcitx::KeyListOption findInputCodeKey{
        this, "FindInputCodeKey", translated("Find Input Code"),
        {fcitx::Key("Control+Alt+L")}, fcitx::KeyListConstrain()};);

FCITX_CONFIGURATION(EngineSwitchState,
                    fcitx::Option<std::vector<std::string>> engines{
                        this, "Engines", "Engines"};);

// A host-owned per-engine switch (full-width, Simplified output), shared by
// every context and persisted as the ids of the engines it is on for. An
// engine that loses the capability keeps its entry, so the user's choice
// survives a manifest edit. Engines see it as the manifest.toggle key
// `toggleKey`.
class EngineSwitch {
public:
    EngineSwitch(const char *path, const char *toggleKey,
                 const char *logLabel)
        : path_(path), toggleKey_(toggleKey), logLabel_(logLabel) {}

    const char *toggleKey() const { return toggleKey_; }
    const char *logLabel() const { return logLabel_; }
    void load();
    bool any() const { return !state_.engines->empty(); }
    bool on(const std::string &engineId) const;
    // Turns the engine's switch on or off and saves it; false when it
    // already was.
    bool set(const std::string &engineId, bool enabled);

private:
    const char *path_;
    const char *toggleKey_;
    const char *logLabel_;
    EngineSwitchState state_;
};

class CinEngine;
class InputMethodEngine;
class JavaScriptEngine;

// One manifest-declared menu toggle as a status-area action. State travels
// as a checkbox icon pair rather than a checkable action: the icon is the
// only channel every panel both renders and keeps current (kimpanel has no
// checked field, and the AppIndicator client never refreshes one).
//
// A parked engine's action can stay attached and clickable until the next
// activate, so reads go through the addon each time, never a cached
// engine pointer.
class MenuItemAction final : public fcitx::Action {
public:
    MenuItemAction(InputMethodEngine *engine, std::string engineId,
                   std::string key, std::string label)
        : engine_(engine), engineId_(std::move(engineId)),
          key_(std::move(key)), label_(std::move(label)) {}

    // The label travels verbatim from the manifest, never rewritten.
    std::string shortText(fcitx::InputContext *) const override {
        return label_;
    }
    std::string icon(fcitx::InputContext *) const override;
    void activate(fcitx::InputContext *inputContext) override;

private:
    InputMethodEngine *engine_;
    std::string engineId_;
    std::string key_;
    std::string label_;
};

// An EngineSwitch as a status-area action, one for every engine: the
// context's input method says whose state it shows and flips. State travels
// as the same checkbox icon pair as MenuItemAction, for the same reason.
class EngineSwitchAction final : public fcitx::Action {
public:
    using Check = bool (InputMethodEngine::*)(const EngineInfo &) const;

    // `label` is an untranslated msgid.
    EngineSwitchAction(InputMethodEngine *engine, EngineSwitch &engineSwitch,
                       const char *label, Check available)
        : engine_(engine), engineSwitch_(engineSwitch), label_(label),
          available_(available) {}

    EngineSwitch &engineSwitch() const { return engineSwitch_; }
    bool available(const EngineInfo &engine) const;

    std::string shortText(fcitx::InputContext *) const override;
    std::string icon(fcitx::InputContext *inputContext) const override;
    void activate(fcitx::InputContext *inputContext) override;

private:
    InputMethodEngine *engine_;
    EngineSwitch &engineSwitch_;
    const char *label_;
    Check available_;
};

class InputMethodEngine final : public fcitx::InputMethodEngineV2 {
public:
    explicit InputMethodEngine(fcitx::Instance *instance);
    ~InputMethodEngine() override;

    std::vector<fcitx::InputMethodEntry> listInputMethods() override;
    // Panels consult these live, unlike the registration-time entry
    // fields, so manifest label and icon edits apply on hot reload.
    std::string subModeIconImpl(const fcitx::InputMethodEntry &entry,
                                fcitx::InputContext &inputContext) override;
    std::string subModeLabelImpl(const fcitx::InputMethodEntry &entry,
                                 fcitx::InputContext &inputContext) override;

    // Addon-wide options (the "Add-ons" page in configtool).
    const fcitx::Configuration *getConfig() const override {
        return &config_;
    }
    void setConfig(const fcitx::RawConfig &raw) override;

    // Per input method settings composed from the engine's manifest
    // schema (the gear next to a selected input method).
    const fcitx::Configuration *
    getConfigForInputMethod(const fcitx::InputMethodEntry &entry) const
        override;
    void setConfigForInputMethod(const fcitx::InputMethodEntry &entry,
                                 const fcitx::RawConfig &raw) override;
    void keyEvent(const fcitx::InputMethodEntry &entry,
                  fcitx::KeyEvent &keyEvent) override;
    void activate(const fcitx::InputMethodEntry &entry,
                  fcitx::InputContextEvent &event) override;
    void deactivate(const fcitx::InputMethodEntry &entry,
                    fcitx::InputContextEvent &event) override;
    void reset(const fcitx::InputMethodEntry &entry,
               fcitx::InputContextEvent &event) override;

private:
    // The status-area actions' virtuals resolve state through the private
    // read/flip surfaces below.
    friend class MenuItemAction;
    friend class EngineSwitchAction;
    friend class LookupService;

    // The addon-wide associated-mode policy, as sessions consume it.
    AssociatedSelectionKeys associatedSelectionKeys() const;
    EngineInfo *engineForEntry(const fcitx::InputMethodEntry &entry);
    EngineInfo *engineById(const std::string &engineId);
    // Lazily loads an engine; a load failure is remembered so a broken
    // engine does not re-load on every focus change.
    InputEngine *engineFor(EngineInfo &engine);
    // Loads an engine that is not loaded, re-reading its folder first: the
    // module or table is read from disk now, so the manifest is too. A
    // loaded engine keeps the manifest it was loaded with.
    InputEngine *loadEngine(EngineInfo &engine);
    // The JS module of `engine` with the addon wired in (toggles, menu
    // store, storage and fetch-recovery observers); null when it fails.
    std::unique_ptr<JavaScriptEngine>
    loadJavaScriptEngine(const EngineInfo &engine);
    // The table of `engine`; null when it does not load.
    std::unique_ptr<CinEngine> loadCinEngine(const EngineInfo &engine);
    // Re-reads the engine's folder and applies its manifest, except the
    // fields fcitx froze at registration (see EntryFields). Applying what is
    // on disk answers an edit left for the Update button and clears a
    // recorded load failure; false when the folder no longer holds an
    // engine, which fails the engine's load.
    bool applyManifestFromDisk(EngineInfo &engine);
    // Null when the engine cannot set up a session (a JS constructor threw,
    // or the host stopped running it after a watchdog kill), which is
    // recorded so the context's keys show the failure prompt instead of
    // trying again.
    std::unique_ptr<EngineSession>
    createSession(InputEngine *loaded, fcitx::InputContext *inputContext);
    // Gives the engine its settings, then resumes the context's kept session
    // or constructs one, activates it and attaches its status actions. Null
    // when the constructor failed.
    EngineSession *startSession(const EngineInfo &engine, InputEngine *loaded,
                                fcitx::InputContext *inputContext);
    // Ends every session on the engine. Active ones are deactivated,
    // committing their staged prefix (no focus-out has auto-committed
    // anything), and their contexts returned; kept ones just go.
    std::vector<fcitx::InputContext *>
    endSessionsOf(const std::string &engineId);
    // Merges engine folders that appeared since the last scan into
    // engines_ and applies deferred reloads; runs at the head of
    // listInputMethods so fcitx's refresh (the configtool Update button, or
    // the reload notice's Update Now) picks up runtime additions — the
    // pull-based onboarding path.
    void rescanEngineFolders();
    // Root-watch receiver: reconciles one engines/<name> folder against
    // disk state — vanished => defunct with feedback, present-and-known =>
    // re-resolve the winning layer and reload, present-and-unknown =>
    // reconcileFoundFolder. `changedFile` is what the reload notice names;
    // a folder-level event, which gives none, names what decides whether
    // the folder serves an engine again: its manifest, or a CIN engine's
    // table. `ownFolder` tells a folder-level event on the engine's folder
    // from one on another layer's folder of the name.
    void reconcileEngineFolder(const std::string &name,
                               const std::string &changedFile = {},
                               bool ownFolder = true);
    // A folder of the user's that no engine has: announced once it holds
    // one, its top level watched until then, since a copy makes the folder
    // before its manifest or table. Listing it is still left to the
    // pull-based path. Other layers are left alone: what lands there comes
    // with a package the user installed.
    void reconcileFoundFolder(const std::string &name);
    // Folder `name` stopped holding an engine before it was listed. Takes
    // its line off the notice.
    void forgetFoundFolder(const std::string &name);
    // keyEvent path for a context without an active session: rebuilds one
    // lazily when the engine loads and the context's constructor has not
    // failed (the only recovery path for a context that stayed on a restored
    // engine), otherwise renders the load-failure prompt, mirroring the
    // macOS host's status prompt semantics.
    void handleSessionlessKey(EngineInfo &engine, fcitx::KeyEvent &keyEvent);
    void trackShiftUse(const fcitx::KeyEvent &keyEvent);
    // Hands a key to the context's active session, unless it is one of the
    // host's hotkeys (full-width, Simplified output, Find Input Code), which
    // the host takes for itself, checked in the order the settings list
    // them. Shift+Space typed while shiftUsed_ is set is an ordinary key
    // whichever hotkey it is bound to.
    void dispatchToSession(const EngineInfo *engine, EngineSession &session,
                           fcitx::KeyEvent &keyEvent);
    void showFailurePrompt(fcitx::InputContext *inputContext);
    void clearFailurePrompt(fcitx::InputContext *inputContext);
    // Composes the engine's InputMethod status group: capability actions
    // first (the fcitx convention of shared module actions before
    // engine-own ones), then the manifest menu items. Re-entrant, since a
    // menu value change recomposes mid-session. MUST NOT call back into JS:
    // it runs inside the menu store observer, which can fire while engine
    // JS is on the stack (a manifest.menu self-write).
    void composeStatusActions(const EngineInfo &engine,
                              fcitx::InputContext *inputContext);
    // The same for every active session.
    void recomposeAllStatusActions();
    void rebuildEngineMenuActions(const EngineInfo &engine);
    // Menu-value persistence, in macishtype/menu/<engineId>.conf.
    JsEngineHost::MenuStore menuStoreForEngine(const EngineInfo &engine);
    void handleMenuValuesChanged(
        const std::string &engineId,
        const std::vector<std::pair<std::string, bool>> &values);
    bool menuItemValue(const std::string &engineId, const std::string &key);
    void flipMenuItem(const std::string &engineId, const std::string &key);
    bool currentUIIsKimpanel() const;
    bool fullwidthAvailable(const EngineInfo &engine) const {
        return engine.manifest.fullwidthInput;
    }
    bool fullwidthActive(const EngineInfo &engine) const;
    // The engine the context's current input method serves, if it is ours.
    EngineInfo *engineForContext(fcitx::InputContext *inputContext);
    // Opens the Find Input Code window on the context's engine, seeded with
    // the client's selection.
    void launchFindInputCode(fcitx::InputContext *inputContext);
    std::string resolveLookupQuery(fcitx::InputContext *inputContext);
    // The window's executable, beside this addon's library; empty when that
    // is unknown.
    std::string findInputCodeProgram() const;
    // Whether the engine offers Find Input Code: it declares the capability,
    // and there is a DBus surface and a window to serve it. Otherwise the
    // hotkey is not taken and the status area leaves the action out.
    bool findInputCodeAvailable(const EngineInfo &engine) const;
    // LookupService's view of the engines: the ones it serves (declaring the
    // capability, with a folder on disk), and the loaded ones.
    bool servesLookup(const EngineInfo &engine) const;
    EngineInfo *lookupEngine(const std::string &engineId);
    std::vector<LookupService::EngineRow> lookupEngineList();
    InputEngine *loadedEngine(const std::string &engineId);
    // The JS host of a loaded JS engine, else null.
    JsEngineHost *jsHost(const std::string &engineId);
    // Unloads an engine loaded only for a lookup, unless a session has
    // started on it since.
    void unloadLookupEngine(const std::string &engineId);
    // Every engine is unloaded through here, so what holds on to one (the
    // Find Input Code lookups) lets go first, and its storage watch goes.
    void unloadEngine(const std::string &engineId);

    bool outputToSimplifiedAvailable(const EngineInfo &engine) const;
    bool outputToSimplifiedActive(const EngineInfo &engine) const;
    // The CommitFilter hook: converts what a context commits while its
    // engine's Simplified output is on. Covers fcitx's own focus-out commit
    // of the staged prefix too; a client that commits on unfocus itself
    // (ClientUnfocusCommit) takes the preedit as shown, out of our reach.
    void convertCommit(fcitx::InputContext *inputContext, std::string &text);
    // Both refresh the action in the engine's contexts. setSwitch tells the
    // engine nothing, as its own manifest.toggle write needs. flipSwitch is a
    // user flip (the hotkey or the status-area action): it tells the engine
    // through togglechange and returns the state the engine's listener left.
    void setSwitch(EngineSwitchAction &action, const std::string &engineId,
                   bool enabled);
    bool flipSwitch(EngineSwitchAction &action, const std::string &engineId);

    // Scopes hot reloads to relevant changes, mirroring the macOS host's
    // tracked-file set: while an engine is live, only files it expressed
    // interest in (plus the icon candidates) count. Without a loaded JS
    // engine there is no such record, and the next load reads every file
    // afresh anyway, so only the manifest, the entry and the icon candidates
    // count, and for a CIN engine any other table in the folder, which
    // changes whether it holds one. (A failed engine takes any change, through
    // reconcileEngineFolder.) Returns the path that triggers the reload; a
    // failed fetch that resolves now is found later, off the main loop, and
    // comes through the JS host's fetch recovery observer instead.
    std::optional<std::string>
    reloadTrigger(const EngineInfo &engine,
                  const std::set<std::string> &changedPaths);
    // A change to `path`, which the engine reads: reloads it, or leaves that
    // to the user's Update, as AutoReloadEngines says.
    void handleEngineEdit(const std::string &engineId,
                          const std::string &path);
    // Whether a context has an active session on the engine.
    bool engineInUse(const std::string &engineId) const;
    // Reloads now, or once no context has the engine activated, or at its
    // next activate. `gated` marks an edit, whose deferred reload still
    // follows AutoReloadEngines when it comes due; `file` is what a notice
    // for it names.
    void reloadWhenIdle(const std::string &engineId, const std::string &file,
                        bool gated);
    // Applies the reload reloadWhenIdle left waiting for the engine, if any.
    void applyStaleReload(const std::string &engineId);
    // The same, once no context has an active session on the engine; for
    // the paths that end one.
    void applyStaleReloadIfIdle(const std::string &engineId);
    // Leaves the reload to the user's Update, announcing it as such.
    void deferToUpdate(const std::string &engineId, const std::string &file);
    // Deactivates the context's active session, if any, keeps it for the
    // context's next activate, and applies a reload that was waiting for it.
    void parkSession(fcitx::InputContext *inputContext, bool focusOut);
    // Drops the context's active session without running its hooks, and
    // applies a reload that was waiting for it.
    void retireSession(fcitx::InputContext *inputContext);
    // Re-resolves the engine's icon from disk and refreshes what panels are
    // served for it. The single mutation point for EngineInfo::icon/iconName
    // after discovery.
    void refreshEngineIcon(EngineInfo &engine);
    // (Re)composes the engine's fcitx configuration from its manifest
    // settings schema and layers the persisted user values over the
    // manifest defaults.
    void rebuildEngineSettings(const EngineInfo &engine);
    // Derives what the addon keeps from the engine's current manifest: its
    // settings, its menu actions and its icon.
    void applyManifest(EngineInfo &engine);
    // Hot reload: applies the on-disk manifest and unloads the engine, which
    // the next session loads afresh. Contexts that still have the engine
    // activated (the Update button's reload, or an activate that came before
    // another context's deactivate) get a new session on the newly loaded
    // engine at once; kept sessions just go.
    void reloadEngine(const std::string &engineId);
    // Updated and UpdatedManually are noted when the change is detected,
    // naming the file; Added when a folder of the user's comes to hold an
    // engine nobody has listed yet; the other two when they happen.
    enum class EngineChange {
        Updated,
        UpdatedManually,
        Added,
        LoadFailed,
        Removed
    };
    void noteEngineChange(const std::string &engineId, EngineChange change,
                          const std::string &file = {});
    // Drops the engine's line of kind `change`, whose request was just
    // answered (UpdatedManually, Added) or no longer stands.
    void settleNoticeLine(const std::string &engineId, EngineChange change);
    // Republishes the notice without a new line of its own, for a restart
    // that became necessary or a line that was settled.
    void refreshReloadNotice();
    bool reloadNoticeEnabled();
    void publishReloadNotice();
    // Takes the notice off the screen, if it is up.
    void closeReloadNotice(fcitx::AddonInstance *notifications);
    // The user is done with the notice: its id goes, and so does the round
    // it gathered, unless changes not yet shown are waiting on the timer.
    void reloadNoticeDismissed();
    // The notice's update button: dismisses the notice, then does what the
    // configtool Update button does; with `openSettings`, opens the fcitx5
    // settings if that listed an engine. Runs from a loop turn of its own,
    // never inside the notifications addon's action callback (see
    // noticeUpdate_).
    void updateFromNotice(bool openSettings);
    bool restartWouldHelp() const;
    // Offers a restart while the default engine language setting differs
    // from the one this process discovered engines with.
    void refreshDefaultLanguageNotice();

    // The entry fields fcitx freezes when it first accepts an input method:
    // its list only ever grows at runtime, so nothing can update a
    // registered entry. Label and icon escape this through the subMode
    // overrides, which panels consult live.
    struct EntryFields {
        std::string displayName;
        std::string languageCode;
        bool configurable = false;

        bool operator!=(const EntryFields &other) const {
            return displayName != other.displayName ||
                   languageCode != other.languageCode ||
                   configurable != other.configurable;
        }
    };
    // The single producer of those fields, so the entry handed to fcitx and
    // the drift comparison cannot disagree.
    EntryFields entryFields(const EngineInfo &engine) const;
    // False while fcitx has not registered the engine yet.
    bool entryDrifted(const EngineInfo &engine) const;
    bool entryFieldsStale() const;

    fcitx::Instance *instance_;
    // Installs the core seams process-wide on construction; declared before
    // everything that already needs them (config_ option labels call
    // translated(), discovery parses manifests).
    CoreServices coreServices_;
    HostEventLoop hostEventLoop_;
    AlertSound alertSound_;
    // After alertSound_ so it is destroyed first: its portal callbacks
    // reach into that object.
    SoundTheme soundTheme_;
    // One per process, shared by every loaded engine and by the sessions that
    // segment marked text; declared before both so it outlives them.
    IntlCache intlCache_;
    MacishTypeConfig config_;
    // The default engine language setting as discovery read it at startup.
    std::string defaultLanguage_;
    // The setting refreshDefaultLanguageNotice last spoke about.
    std::string noticedLanguage_;
    uint32_t defaultLanguageNoticeId_ = 0;
    std::unique_ptr<fcitx::EventSourceTime> defaultLanguageNoticeTimer_;
    std::vector<std::string> languages_;
    std::vector<EngineInfo> engines_;
    // Present for every engine that declares settings sections (it also
    // produces the values pushed to the JS side); hasOptions() decides
    // whether the entry is configurable.
    std::map<std::string, std::unique_ptr<EngineSettings>> engineSettings_;
    // Manifest menu actions per engine id, in declaration order (dividers
    // included as separator SimpleActions), indexed by ResolvedMenuItem's
    // declaration index. Always rebuilt alongside the engine's settings.
    std::map<std::string, std::vector<std::unique_ptr<fcitx::Action>>>
        engineMenuActions_;
    // Before the sessions, which hold on to their engine.
    std::map<std::string, std::unique_ptr<InputEngine>> loadedEngines_;
    // Engines that failed to load or whose folder vanished, and why: one
    // whose folder vanished keeps its entry in fcitx's list until a restart,
    // which keeps the restart action on offer.
    enum class EngineFailure { Load, FolderGone };
    std::map<std::string, EngineFailure> failedEngines_;
    // A context is in at most one of these. Active sessions are between the
    // engine's activate and deactivate; a kept one waits with its state for
    // the context's next activate, and goes when the context goes, starts a
    // session on another engine, or the engine reloads.
    std::map<fcitx::InputContext *, std::unique_ptr<EngineSession>> sessions_;
    std::map<fcitx::InputContext *, std::unique_ptr<EngineSession>>
        keptSessions_;
    // Contexts whose engine constructor failed, with that engine's id;
    // retried at the context's next activate or when the engine reloads.
    std::map<fcitx::InputContext *, std::string> failedConstructions_;
    std::unique_ptr<EngineWatcher> watcher_;
    // Installs engine icons into the user's hicolor theme so panels can be
    // served a theme name; see IconLinks.h for why a name beats a path.
    std::unique_ptr<IconLinks> iconLinks_;
    // Where this addon's library was loaded from; empty when unknown. The
    // destructor's uninstall probe.
    std::filesystem::path libraryPath_;
    // Find Input Code status-area action (present only on capability engines)
    // and its Activated connection.
    fcitx::SimpleAction findInputCodeAction_;
    fcitx::ScopedConnection findInputCodeConn_;
    // The window's DBus surface; null when fcitx has no bus to export it on,
    // which takes Find Input Code off the status area and its hotkey. After
    // loadedEngines_ and the sessions, so it goes first.
    std::unique_ptr<LookupService> lookupService_;
    // The host-owned switches and their status-area actions (attached only
    // where available). The state files sit under macishtype/state/ because
    // macishtype/<name>.conf belongs to an engine named <name>.
    EngineSwitch fullwidthSwitch_{"macishtype/state/fullwidth.conf",
                                  "fullwidthInput", "full-width"};
    EngineSwitchAction fullwidthAction_{
        this, fullwidthSwitch_, "Use Full-Width Characters",
        &InputMethodEngine::fullwidthAvailable};
    EngineSwitch simplifiedSwitch_{"macishtype/state/simplified.conf",
                                   "outputToSimplified",
                                   "Simplified Chinese output"};
    EngineSwitchAction simplifiedAction_{
        this, simplifiedSwitch_, "Convert to Simplified Chinese",
        &InputMethodEngine::outputToSimplifiedAvailable};
    // Sets the manifest menu items apart from the capability entries.
    fcitx::SimpleAction capabilityDividerAction_;
    TraditionalToSimplified traditionalToSimplified_{intlCache_};
    // Declared after what it reads, so it disconnects first.
    fcitx::ScopedConnection commitFilterConnection_;
    // Engines whose on-disk edits await the user's pull (AutoReloadEngines
    // off); served by the Update button (rescanEngineFolders) or by the
    // engine's next load, whichever comes first.
    std::set<std::string> pendingReloads_;
    // Engines whose on-disk change arrived while a context had them
    // activated; reloaded once none has, or at the next activate (see
    // reloadWhenIdle).
    struct StaleReload {
        std::string file;
        bool gated = true;
    };
    std::map<std::string, StaleReload> staleEngines_;
    // Live engines whose folder was replaced by one that holds no engine yet
    // or is still being copied.
    std::set<std::string> incomingFolders_;
    // The single reload notice: every engine change since the user last
    // dismissed it, in update order, each engine once with its latest
    // change. Replaced in place on every publish.
    struct NoticeEntry {
        std::string engineId;
        EngineChange change;
        std::string file;
    };
    struct ReloadNotice {
        uint32_t id = 0;
        std::vector<NoticeEntry> changes;
    };
    ReloadNotice reloadNotice_;
    // Publishing is coalesced through this one-shot timer. fcitx's
    // notifications addon learns a notification's global id only when the
    // DBus reply lands; a replace issued before that cannot target the
    // previous notification and strands it on screen instead. Non-null
    // while a publish is pending.
    std::unique_ptr<fcitx::EventSourceTime> reloadNoticeTimer_;
    // A press on Update Now, put off until the notifications addon has
    // returned from the action callback: it runs that callback with the
    // notice's own record live, which closing the notice would free.
    std::unique_ptr<fcitx::EventSourceTime> noticeUpdate_;
    // Folders of the user's that came to hold an engine while fcitx5 runs
    // and have not been listed yet, by id, with the engine's display name
    // for the notice. Each is announced once.
    std::map<std::string, std::string> foundFolders_;
    // Set while Update Now scans: a folder of the user's not announced yet
    // may still be coming in, and fcitx would freeze what it reads as now.
    bool announcedOnly_ = false;
    // CheckUpdate baseline: max mtime across the engines layers at the
    // last scan. Recorded only after the user layer is created and the
    // root watches are armed (a directory created afterwards would read
    // as a permanent pending update).
    int64_t enginesTimestamp_ = 0;
    // Whether the last scan skipped a validly-named folder holding no engine
    // (a new engine mid-authoring). Keeps CheckUpdate live — engines/ mtime
    // does not change when the folder is fixed in place, so without this the
    // update affordance would vanish after the first scan and the fixed
    // engine would never surface until a restart.
    bool sawFolderWithoutEngine_ = false;
    std::unique_ptr<fcitx::HandlerTableEntry<fcitx::EventHandler>>
        checkUpdateWatcher_;
    // Which menu items get attached depends on the active UI (kimpanel
    // renders no separators), so a panel handover has to recompose.
    std::unique_ptr<fcitx::HandlerTableEntry<fcitx::EventHandler>>
        uiChangedWatcher_;
    std::unique_ptr<fcitx::HandlerTableEntry<fcitx::EventHandler>>
        contextDestroyedWatcher_;
    // Contexts currently showing the load-failure prompt, so Escape/
    // Backspace know whether there is anything to clear.
    std::set<fcitx::InputContext *> failurePromptShown_;
    // The Shift held now has already gone with a key other than Space, a
    // modifier or a lock key.
    bool shiftUsed_ = false;
};

class AddonFactory : public fcitx::AddonFactory {
public:
    fcitx::AddonInstance *create(fcitx::AddonManager *manager) override;
};

} // namespace MacishType::Fcitx5
