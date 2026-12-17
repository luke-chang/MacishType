#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <quickjs.h>

#include "MacishType/EngineHost.h"
#include "MacishType/Intl.h"

#include "../InputEngine.h"
#include "EngineDiscovery.h"

namespace MacishType::Windows {

class FullwidthStore;
class SimplifiedOutput;
class JsEngineState;

// The manifest was read at discovery, so identity and configuration never
// wait for the runtime; that loads on the engine's first session or lookup or
// a reload, and `statusChanged` hears whenever LoadStatus changes, and from
// every Unload.
// `watchStorage`, given for an engine whose storage no folder watch covers,
// hears the storage root once the runtime has storage listeners, and an
// empty path once it has none or is unloaded. `fetchRecovered`, given for
// an engine whose folder is watched, hears when fetches that failed resolve
// now: the first of their paths, each the canonical engine folder joined
// with the relative path the fetch asked for. It may destroy the engine.
// `fullwidth` backs manifest.toggle.fullwidthInput for an engine that
// declares fullwidthInput, and `simplified` manifest.toggle.outputToSimplified
// for an engine it offers the conversion to; both must outlive the engine.
class JavaScriptEngine : public InputEngine {
public:
    using StorageWatchHook =
        std::function<void(const std::filesystem::path &root)>;
    using FetchRecoveryHook = std::function<void(const std::string &path)>;
    using StatusHook = std::function<void(const JavaScriptEngine &)>;

    JavaScriptEngine(JsEngineInfo info, MacishType::HostEventLoop *loop,
                     MacishType::IntlCache *intl, FullwidthStore *fullwidth,
                     SimplifiedOutput *simplified,
                     std::vector<std::string> languages,
                     StatusHook statusChanged,
                     StorageWatchHook watchStorage,
                     FetchRecoveryHook fetchRecovered);
    ~JavaScriptEngine() override;
    JavaScriptEngine(const JavaScriptEngine &) = delete;
    JavaScriptEngine &operator=(const JavaScriptEngine &) = delete;

    // Loads the runtime unless it is loaded already or failed to; returns
    // whether it is loaded. The manifest is read again first, so it and the
    // entry come from one disk snapshot; one that no longer parses, or now
    // targets another language, fails the load, and the engine keeps its
    // identity.
    bool EnsureLoaded() override;
    // Drops the runtime and records the engine as failed for `error`: its
    // manifest no longer parses or now targets another language, or its
    // folder cannot be read. That keeps EnsureLoaded from loading again.
    // Every session on the engine must be gone first.
    void Unload(std::string error);
    // Tells `watchStorage` to stop, for the catalog to call before it drops
    // the engine: a destructor cannot, the watcher going first at shutdown.
    void StopStorageWatch() { SetStorageListening(false); }
    EngineLayer Layer() const { return _info.layer; }
    const std::string &Folder() const { return _info.folder; }

    // The changed path that calls for a reload, if any: the manifest
    // always; with the module loaded, what the runtime read or a fetch
    // found; for an engine whose load failed, any one, unless its manifest
    // is what failed; else, with nothing loaded, the entry.
    // `changedPaths` are canonical, in UTF-8, as jshost records its own.
    // Called once per batch of changes: each call also has the runtime
    // recheck the fetches that failed, off the loop thread. Those that
    // resolve count as found from then on, and later reach `fetchRecovered`.
    std::optional<std::string>
    ReloadTrigger(const std::set<std::string> &changedPaths);
    // Files changed in the engine's storage, for its storage listeners.
    void HandleStorageChanges(const std::set<std::string> &changedPaths);

    // Whether the module loaded. An instance that failed to construct
    // leaves it loaded, though the status then reads failed.
    bool HasRuntime() const { return _host != nullptr; }

    std::string Id() const override;
    std::string Label() const override;
    std::string Name() const override;
    EngineLoadStatus LoadStatus() const override { return _loadStatus; }
    std::string IntendedLanguage() const override;
    bool AssociatedModeEnabled() const override;
    bool FullwidthInput() const override;
    std::optional<bool> OutputToSimplifiedDeclared() const override;
    void ToggleChanged(const std::string &key) override;
    std::vector<EngineMenuItem> MenuItems() const override;
    void SetMenuItem(const std::string &key, bool on) override;
    bool ReverseLookup() const override;
    uint64_t
    PrepareReverseLookup(std::function<void(bool ready)> onReady) override;
    void CancelReverseLookupWait(uint64_t token) override;
    std::vector<ReverseCode>
    ReverseLookupCodes(const std::string &character) override;
    void HoldReverseLookup() override;
    void ReleaseReverseLookup() override;
    void UnloadAfterLookup() override;
    void ApplyUserSettings(const EngineUserSettings &settings) override;
    void ApplySettingsWhileIdle() override;
    CandidateWindowConfiguration WindowConfiguration() const override;
    std::optional<AssociatedIndexLabels>
    AssociatedModeIndexLabels() const override;
    std::optional<int> CandidateFontSize() const override;

    std::unique_ptr<EngineState> CreateState() override;
    bool HasInstance(const EngineState &state) const override;
    void Activate(EngineState &state) override;
    void Deactivate(EngineState &state) override;
    void CompositionEnded(EngineState &state) override;

    EngineHandleResult HandleKey(const EngineContext &context,
                                 EngineState &state, const WebKeyEvent &event,
                                 const CandidateWindowState &window) override;
    EngineHandleResult
    HandleAssociatedKey(const EngineContext &context, EngineState &state,
                        const WebKeyEvent &event,
                        const CandidateWindowState &window) override;
    EngineHandleResult
    CandidateConfirmed(const EngineContext &context, EngineState &state,
                       const Candidate *candidate, int absoluteIndex,
                       const CandidateWindowState &window) override;
    EngineHandleResult
    CandidateSelectionChanged(const EngineContext &context, EngineState &state,
                              const Candidate &candidate, int absoluteIndex,
                              const CandidateWindowState &window) override;

private:
    // Takes `info` as what the engine is, the id aside, and derives the
    // rest from it.
    void Adopt(JsEngineInfo info);
    // Derives what the engine runs with from the user's settings.
    void ResolveSettings();
    // Takes the manifest on disk, for the load about to start; false, the
    // engine unloaded as failed, when it cannot.
    bool RereadManifest();
    // Records how the last load or instance went, telling the catalog when
    // that changed.
    void SetLoadStatus(EngineLoadStatus status);
    // Records whether the runtime has storage listeners, telling
    // `_watchStorage` when that changed.
    void SetStorageListening(bool listening);
    JsEngineState *Instance(EngineState &state) const;
    void ReportUnavailable();
    // `argument` is consumed.
    EngineHandleResult InvokeHook(const char *hook, JsEngineState &instance,
                                  JSValue argument);
    // The contract event for a key or candidate hook; either may be null.
    JSValue MakeEvent(const EngineContext &context, const WebKeyEvent *key,
                      const Candidate *candidate, int absoluteIndex,
                      const CandidateWindowState &window);

    JsEngineInfo _info;
    std::string _id;
    MacishType::IntlCache *_intl;
    FullwidthStore *_fullwidth;
    SimplifiedOutput *_simplified;
    std::vector<std::string> _languages;
    MacishType::HostEventLoop *_hostLoop;
    bool _associatedAvailable = false;
    // What the user stored, as EngineUserSettings holds it.
    std::optional<bool> _storedAssociatedMode;
    std::string _storedSettingsJson;
    bool _associatedEnabled = false;
    // The manifest.settings values the next session boundary pushes.
    std::string _settingsJson;
    // Sessions between their Activate and Deactivate.
    int _activeSessions = 0;
    std::unique_ptr<MacishType::JsEngineHost> _host;
    EngineLoadStatus _loadStatus;
    StatusHook _statusChanged;
    bool _reportedUnavailable = false;
    // Whether the runtime has storage listeners, as it last reported.
    bool _storageListening = false;
    StorageWatchHook _watchStorage;
    FetchRecoveryHook _fetchRecovered;
    // Set by Unload: only a manifest change can mend such a failure.
    bool _manifestFailed = false;
};

} // namespace MacishType::Windows
