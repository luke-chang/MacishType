#pragma once

#include <optional>
#include <string>
#include <vector>

#include "../Common/SettingsNames.h"

namespace MacishType::Windows {

// The user's settings as read from the registry, each one already checked:
// a value that is absent or of another type reads as its default.
struct SettingsSnapshot {
    bool engineAlertSounds = SettingsNames::c_EngineAlertSoundsDefault;
    // Engine ids, as the registry holds them.
    std::vector<std::wstring> engineOrder;
    // The ids of the engines turned off.
    std::vector<std::wstring> disabledEngines;

    bool operator==(const SettingsSnapshot &) const = default;
};

// nullopt when a settings key exists but cannot be read, which says nothing
// about the values in it.
std::optional<SettingsSnapshot> ReadSettingsSnapshot();

} // namespace MacishType::Windows
