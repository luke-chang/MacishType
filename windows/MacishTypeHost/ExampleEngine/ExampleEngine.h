#pragma once

#include "../InputEngine.h"

namespace MacishType::Windows {

// Native reference engine. Plain a-z composes (uppercased marked text),
// Space commits the first candidate, Backspace shrinks, Escape resets;
// composing eats stray input, idle passes it through.
class ExampleEngine : public InputEngine {
public:
    std::string Id() const override { return "example"; }

    std::string Label() const override { return "例"; }

    std::string Name() const override { return "Example"; }

    EngineHandleResult HandleKey(const EngineContext &context,
                                 EngineState &state, const WebKeyEvent &event,
                                 const CandidateWindowState &window) override;

    bool AssociatedModeEnabled() const override {
        return _associatedModeEnabled;
    }
    void ApplyUserSettings(const EngineUserSettings &settings) override;

private:
    std::vector<Candidate> LookupCandidates(const std::string &marked) const;
    std::vector<EngineAction> ComposingActions(std::string marked) const;

    bool _associatedModeEnabled = true;
};

} // namespace MacishType::Windows
