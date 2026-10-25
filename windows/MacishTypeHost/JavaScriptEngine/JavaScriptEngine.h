#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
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
// reload, and `loadStatusChanged` hears whenever LoadStatus changes.
class JavaScriptEngine : public InputEngine {
public:
    JavaScriptEngine(JsEngineInfo info, MacishType::HostEventLoop *loop,
                     MacishType::IntlCache *intl,
                     std::vector<std::string> languages,
                     std::function<void()> loadStatusChanged);
    ~JavaScriptEngine() override;
    JavaScriptEngine(const JavaScriptEngine &) = delete;
    JavaScriptEngine &operator=(const JavaScriptEngine &) = delete;

    // Loads the runtime unless it is loaded already or failed to; returns
    // whether it is loaded.
    bool EnsureLoaded();
    // Drops the runtime and records the engine as failed for `error`, which
    // keeps EnsureLoaded from loading again. Every session on the engine
    // must be gone first.
    void Unload(std::string error);
    const std::filesystem::path &Root() const { return _info.root; }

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
    // Derives what the engine runs with from the user's settings.
    void ResolveSettings();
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
    bool _associatedAvailable;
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
    std::function<void()> _loadStatusChanged;
    bool _reportedUnavailable = false;
};

} // namespace MacishType::Windows
