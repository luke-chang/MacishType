#pragma once

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <MacishType/AssociatedDictionary.h>
#include <MacishType/CinTable.h>
#include <MacishType/Manifest.h>

#include "FontCoverage.h"
#include "InputEngine.h"

namespace MacishType::Fcitx5 {

// The settings a CIN engine offers, rendered like a manifest's: associated
// words, live candidates (only for a table that allows them), and the
// character set.
std::vector<SettingsSection> cinSettingsSections(bool previewable);

// A .cin table, typed by the host itself. When the table allows it and the
// user has not turned it off, candidates show as the code is typed and a
// label key picks one; otherwise a code is typed in full and converted with
// Space or an end key, and the candidates come after.
class CinEngine final : public InputEngine {
public:
    // nullptr, with `error` saying why, when the table does not load.
    static std::unique_ptr<CinEngine>
    load(std::string id, const std::filesystem::path &tablePath,
         std::string language, FontconfigCoverageProvider &coverage,
         IntlCache &intl, std::string *error);

    std::unique_ptr<EngineState> createState() override;
    EngineHandleResult handleKey(const EngineContext &context,
                                 EngineState &state, const WebKeyEvent &key,
                                 const fcitx::Key &rawKey,
                                 const CandidateWindowState &window) override;
    bool shouldFlushStagedBeforeHandling(
        const EngineContext &context, const EngineState &state,
        const WebKeyEvent &key,
        const CandidateWindowState &window) const override;
    EngineHandleResult
    candidateConfirmed(const EngineContext &context, EngineState &state,
                       const Candidate &candidate, int absoluteIndex,
                       const CandidateWindowState &window) override;
    EngineHandleResult
    candidateSelectionChanged(const EngineContext &context, EngineState &state,
                              const Candidate &candidate, int absoluteIndex,
                              const CandidateWindowState &window) override;

    CandidateWindowConfig windowConfiguration() const override;
    std::string associatedSelectionKeyConflicts() const override;
    bool associatedModeEnabled() const override;
    std::vector<std::string>
    associatedFollowups(const std::string &heldText) override;

    void applySettings(const EngineSettings &settings) override;

    void incrementActive() override;
    void decrementActive() override;
    uint64_t
    prepareReverseLookup(std::function<void(bool ready)> onReady) override;
    std::vector<ReverseCode>
    reverseLookup(const std::string &character) override;
    void releaseReverseLookup() override;

private:
    enum class CharacterSet { Standard, Displayable, Full };
    struct State;

    CinEngine(std::string id, CinTable table, std::string language,
              FontconfigCoverageProvider &coverage, IntlCache &intl);

    bool previews() const;
    std::vector<std::string> candidatesFor(const std::string &code) const;
    // The code as it reads now: with its candidates when previewing.
    std::vector<EngineAction> render(const State &state) const;
    // The character `key` adds to the code; nullopt, leaving the code as it
    // is, when it types no code key or the code is full.
    std::optional<std::string_view> appendCodeKey(State &state,
                                                  const WebKeyEvent &key) const;
    std::vector<EngineAction> convert(State &state, bool byEndKey) const;
    EngineHandleResult handleIdle(State &state, const WebKeyEvent &key) const;
    EngineHandleResult handlePreview(State &state, const WebKeyEvent &key,
                                     const CandidateWindowState &window) const;
    EngineHandleResult handleComposing(State &state,
                                       const WebKeyEvent &key) const;
    EngineHandleResult handleSelecting(State &state, const WebKeyEvent &key,
                                       const CandidateWindowState &window) const;

    CinTable table_;
    std::string language_;
    FontconfigCoverageProvider &coverage_;
    IntlCache &intl_;
    AssociatedDictionary::Handle associatedDictionary_;
    bool previewCandidates_ = true;
    CharacterSet characterSet_ = CharacterSet::Displayable;
    bool vertical_ = false;
    int activeCount_ = 0;
};

} // namespace MacishType::Fcitx5
