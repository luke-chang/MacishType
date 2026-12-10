#pragma once

#include <memory>
#include <string>

#include <MacishType/EngineHost.h>

#include "InputEngine.h"

namespace MacishType::Fcitx5 {

// An engine written against the JS contract, run by jshost. What only JS
// engines have (manifest menu and toggles, storage, the files a reload
// watches) the addon reaches through host().
class JavaScriptEngine final : public InputEngine {
public:
    // Null when the module fails to load.
    static std::unique_ptr<JavaScriptEngine>
    load(JsEngineHost::LoadParams params);

    JsEngineHost &host() { return *host_; }

    std::unique_ptr<EngineState> createState() override;
    void activate(EngineState &state) override;
    void deactivate(EngineState &state) override;
    void compositionEnded(EngineState &state) override;

    EngineHandleResult handleKey(const EngineContext &context,
                                 EngineState &state, const WebKeyEvent &key,
                                 const fcitx::Key &rawKey,
                                 const CandidateWindowState &window) override;
    std::optional<EngineHandleResult>
    handleAssociatedKey(const EngineContext &context, EngineState &state,
                        const WebKeyEvent &key, const fcitx::Key &rawKey,
                        const CandidateWindowState &window) override;
    EngineHandleResult
    candidateConfirmed(const EngineContext &context, EngineState &state,
                       const Candidate &candidate, int absoluteIndex,
                       const CandidateWindowState &window) override;
    EngineHandleResult
    candidateSelectionChanged(const EngineContext &context, EngineState &state,
                              const Candidate &candidate, int absoluteIndex,
                              const CandidateWindowState &window) override;

    CandidateWindowConfig windowConfiguration() const override;
    std::optional<AssociatedIndexLabels>
    associatedModeIndexLabels() const override;
    bool associatedModeEnabled() const override;
    std::vector<std::string>
    associatedFollowups(const std::string &heldText) override;

    void applySettings(const EngineSettings &settings) override;

    void incrementActive() override;
    void decrementActive() override;

    uint64_t
    prepareReverseLookup(std::function<void(bool ready)> onReady) override;
    void cancelReverseLookupWait(uint64_t token) override;
    std::vector<ReverseCode>
    reverseLookup(const std::string &character) override;
    void releaseReverseLookup() override;

private:
    explicit JavaScriptEngine(std::unique_ptr<JsEngineHost> host);

    // Runs `hook` with `event` (consumed), collecting the mutators it calls.
    EngineHandleResult invokeHook(const char *hook, EngineState &state,
                                  JSValue event);
    // The contract event for a key or candidate hook; either may be null.
    JSValue makeEvent(const EngineContext &context, const WebKeyEvent *key,
                      const Candidate *candidate, int absoluteIndex,
                      const CandidateWindowState &window);

    std::unique_ptr<JsEngineHost> host_;
};

} // namespace MacishType::Fcitx5
