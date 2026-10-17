#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../Common/SettingsNames.h"

namespace MacishType::Windows {

// The values under one engine's key.
struct EngineUserSettings {
    bool enabled = SettingsNames::c_EnabledDefault;
    // nullopt leaves the engine's own default.
    std::optional<bool> enableAssociatedMode;
    // The manifestSettings JSON as stored, in UTF-8; the engine checks it
    // against its manifest. Empty when absent.
    std::string manifestSettingsJson;

    bool operator==(const EngineUserSettings &) const = default;
};

// The user's settings as read from the registry, each one already checked:
// a value that is absent or of another type reads as its default.
struct SettingsSnapshot {
    bool engineAlertSounds = SettingsNames::c_EngineAlertSoundsDefault;
    // Engine ids, as the registry holds them.
    std::vector<std::wstring> engineOrder;
    // By the name of the engine's key; only engines with a value set.
    std::vector<std::pair<std::wstring, EngineUserSettings>> engines;

    // The settings for engine `id`, its key matched the way the registry
    // matches names; the defaults when it has none.
    const EngineUserSettings &Engine(std::wstring_view id) const;

    bool operator==(const SettingsSnapshot &) const = default;
};

// nullopt when a settings key exists but cannot be read, which says nothing
// about the values in it.
std::optional<SettingsSnapshot> ReadSettingsSnapshot();

} // namespace MacishType::Windows
