#pragma once

#include "../InputEngine.h"

namespace MacishType::Windows {

// Direct input: every key is declined so it reaches the application
// untouched. Modeled as an engine so mode switching and cycling treat
// alphanumeric like any other list member.
class AlphanumericEngine : public InputEngine {
public:
    std::string Id() const override { return "alphanumeric"; }

    std::string Label() const override { return "A"; }

    EngineHandleResult HandleKey(const EngineContext &context,
                                 EngineState &state, const WebKeyEvent &event,
                                 const CandidateWindowState &window) override;
};

} // namespace MacishType::Windows
