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

class JsEngineState;

// The manifest was read at discovery, so identity and configuration never
// wait for the runtime; that loads on the engine's first session or a
// reload, and `statusChanged` hears whenever LoadStatus or Stale changes.
// `fetchRecovered`, given for an engine whose folder is watched, hears when
// fetches that failed resolve now: the first of their paths, each the
// canonical engine folder joined with the relative path the fetch asked
// for. It may destroy the engine.
class JavaScriptEngine : public InputEngine {
public:
    using FetchRecoveryHook = std::function<void(const std::string &path)>;

    JavaScriptEngine(JsEngineInfo info, MacishType::HostEventLoop *loop,
                     MacishType::IntlCache *intl,
                     std::vector<std::string> languages,
                     std::function<void()> statusChanged,
                     FetchRecoveryHook fetchRecovered);
    ~JavaScriptEngine() override;
    JavaScriptEngine(const JavaScriptEngine &) = delete;
    JavaScriptEngine &operator=(const JavaScriptEngine &) = delete;

    // Loads the runtime unless it is loaded already or failed to; returns
    // whether it is loaded. The manifest is read again first, so it and the
    // entry come from one disk snapshot; one that no longer parses, or now
    // targets another language, fails the load, and the engine keeps its
    // identity.
    bool EnsureLoaded();
    // Drops the runtime and records the engine as failed for `error`: its
    // manifest no longer parses or now targets another language, or its
    // folder cannot be read. That keeps EnsureLoaded from loading again,
    // and clears Stale. Every session on the engine must be gone first.
    void Unload(std::string error);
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
    // Files changed in the engine's _storage, for its storage listeners.
    void HandleStorageChanges(const std::set<std::string> &changedPaths);

    // Set once the engine's files changed in a way that calls for a reload
    // the engine waits for: the session using it to end, or, with
    // automatic reloads off, a request. A replacement starts clear.
    bool Stale() const { return _stale; }
    void MarkStale();
    // Whether the module loaded. An instance that failed to construct
    // leaves it loaded, though the status then reads failed.
    bool HasRuntime() const { return _host != nullptr; }

    std::string Id() const override;
    std::string Label() const override;
    std::string Name() const override;
    EngineLoadStatus LoadStatus() const override { return _loadStatus; }
    std::string IntendedLanguage() const override;
    bool AssociatedModeEnabled() const override;
    void ApplyUserSettings(const EngineUserSettings &settings) override;
    CandidateWindowConfiguration WindowConfiguration() const override;
    std::optional<AssociatedIndexLabels>
    AssociatedModeIndexLabels() const override;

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
    std::function<void()> _statusChanged;
    bool _reportedUnavailable = false;
    // Whether the runtime has storage listeners, as it last reported.
    bool _storageListening = false;
    FetchRecoveryHook _fetchRecovered;
    bool _stale = false;
    // Set by Unload: only a manifest change can mend such a failure.
    bool _manifestFailed = false;
};

} // namespace MacishType::Windows
