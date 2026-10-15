#pragma once

#include <optional>

#include "../Common/SettingsNames.h"

namespace MacishType::Windows {

// The user's settings as read from the registry, each one already checked:
// a value that is absent or of another type reads as its default.
struct SettingsSnapshot {
    bool engineAlertSounds = SettingsNames::c_EngineAlertSoundsDefault;

    bool operator==(const SettingsSnapshot &) const = default;
};

// nullopt when the settings key exists but cannot be read, which says
// nothing about the values in it.
std::optional<SettingsSnapshot> ReadSettingsSnapshot();

} // namespace MacishType::Windows
