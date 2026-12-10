#pragma once

#include <optional>
#include <string>

namespace MacishType {

// Effective candidate window behavior: the engine/manifest overlay
// resolved against the contract defaults.
struct CandidateWindowConfig {
    std::string indexLabels = "1234567890";
    int pageSize = 9;
    bool vertical = false;
    bool handleNavigationKeys = true;
    bool handleIndexLabelKeys = true;
    bool indexLabelDigitsRequireShift = false;
};

// The per-publish candidate window options that passed validation; an
// absent field keeps the session's base configuration.
struct CandidateWindowOverrides {
    std::optional<int> pageSize;
    std::optional<std::string> indexLabels;
    std::optional<bool> vertical;
    std::optional<bool> handleNavigationKeys;
    std::optional<bool> handleIndexLabelKeys;
    std::optional<bool> indexLabelDigitsRequireShift;
};

// Lays a publish's overrides over a resolved window configuration.
inline void
applyCandidateWindowOverrides(CandidateWindowConfig &config,
                              const CandidateWindowOverrides &overrides) {
    if (overrides.pageSize) {
        config.pageSize = *overrides.pageSize;
    }
    if (overrides.indexLabels) {
        config.indexLabels = *overrides.indexLabels;
    }
    if (overrides.vertical) {
        config.vertical = *overrides.vertical;
    }
    if (overrides.handleNavigationKeys) {
        config.handleNavigationKeys = *overrides.handleNavigationKeys;
    }
    if (overrides.handleIndexLabelKeys) {
        config.handleIndexLabelKeys = *overrides.handleIndexLabelKeys;
    }
    if (overrides.indexLabelDigitsRequireShift) {
        config.indexLabelDigitsRequireShift =
            *overrides.indexLabelDigitsRequireShift;
    }
}

} // namespace MacishType
