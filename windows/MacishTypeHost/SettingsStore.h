#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "MacishType/IndexLabels.h"

#include "../Common/SettingsNames.h"
#include "../Common/TextServiceSettings.h"

namespace MacishType::Windows {

// The values under one engine's key.
struct EngineUserSettings {
    // nullopt leaves EngineEnabledByDefault; read it through
    // SettingsSnapshot::EngineEnabled, as a test of the optional asks only
    // whether a value is stored.
    std::optional<bool> enabled;
    // nullopt leaves the engine's own default.
    std::optional<bool> enableAssociatedMode;
    int candidateWindowFontSize =
        SettingsNames::c_CandidateWindowFontSizeDefault;
    // The manifestSettings JSON as stored, in UTF-8; the engine checks it
    // against its manifest. Empty when absent.
    std::string manifestSettingsJson;

    bool operator==(const EngineUserSettings &) const = default;
};

// The user's settings as read from the registry, each one already checked:
// a value that is absent or of another type reads as its default.
struct SettingsSnapshot {
    bool engineAlertSounds = SettingsNames::c_EngineAlertSoundsDefault;
    bool autoReloadOnEngineModified =
        SettingsNames::c_AutoReloadOnEngineModifiedDefault;
    bool notifyOnEngineModified =
        SettingsNames::c_NotifyOnEngineModifiedDefault;
    AssociatedSelectionKeys associatedModeSelectionKeys =
        AssociatedSelectionKeys::FollowEngine;
    // Engine ids, as the registry holds them.
    std::vector<std::wstring> engineOrder;
    // From the text service key, which the TIP and the host read for
    // themselves where they act on it: here for the settings app to show,
    // and to notice a change made elsewhere.
    TextServiceSettings textService;
    // By the name of the engine's key; only engines with a value set.
    std::vector<std::pair<std::wstring, EngineUserSettings>> engines;

    // The settings for engine `id`, its key matched the way the registry
    // matches names; the defaults when it has none.
    const EngineUserSettings &Engine(std::wstring_view id) const;
    bool EngineEnabled(std::wstring_view id) const;

    bool operator==(const SettingsSnapshot &) const = default;
};

// The path of engine `id`'s key under HKEY_CURRENT_USER.
std::wstring EngineKeyFullPath(std::wstring_view id);

// nullopt when a settings key exists but cannot be read, which says nothing
// about the values in it.
std::optional<SettingsSnapshot> ReadSettingsSnapshot();

// The menu values the host stored for engine `engineId` (manifestMenu),
// read when the engine loads rather than with the snapshot: the host writes
// them itself. Damaged entries are skipped, and the seeding that follows
// writes any declared item they held back over them. nullopt when the
// engine's key exists but cannot be read.
std::optional<std::map<std::string, bool>>
ReadManifestMenu(std::wstring_view engineId);

// Replaces the stored values with `values`; a failure is only logged.
void WriteManifestMenu(std::wstring_view engineId,
                       const std::vector<std::pair<std::string, bool>> &values);

// The ids of the engines whose Simplified Chinese output the host stored as
// on (outputToSimplified), as their keys are named; nullopt when a settings
// key that exists cannot be read, which says nothing about the values in it.
std::optional<std::vector<std::wstring>> ReadSimplifiedOutputEngines();

// Stores engine `id`'s Simplified Chinese output; false when that failed,
// which is logged.
bool WriteSimplifiedOutput(std::wstring_view id, bool on);

// Stores whether engine `id` is on, for the settings app's switch and the
// host's notification alike; false when that failed, which is logged.
bool WriteEngineEnabled(std::wstring_view id, bool enabled);

// The engine id stored as lastUsedEngine; empty when there is none or it
// cannot be read.
std::string ReadLastUsedEngine();

// Stores `id` as lastUsedEngine; false when that failed, which is logged.
bool WriteLastUsedEngine(std::string_view id);

// Stores `state` (UTF-8 JSON) as lastUsedEngineState; false when that
// failed, which is logged.
bool WriteLastUsedEngineState(std::string_view state);

// What EditEngineIdList does with a list it cannot read.
enum class UnreadableList {
    // Leaves it as it is and answers ERROR_INVALID_DATA.
    Keep,
    // Replaces a value of another type, edited as an empty list; one that
    // cannot be read for any other reason is kept.
    ReplaceOtherType,
};

// Rewrites the list of engine ids `name` in the key at `path` below
// HKEY_CURRENT_USER as `edit` leaves it, deleting it once empty; `edit`
// says whether it changed anything, and nothing is written otherwise. A
// missing list starts empty; one that cannot be read goes as `unreadable`
// says.
LSTATUS EditEngineIdList(
    const std::wstring &path, const wchar_t *name, UnreadableList unreadable,
    const std::function<bool(std::vector<std::wstring> &)> &edit);

// Takes engine `id` out of a list of engine ids, matched as engineOrder
// matches them; how many went.
size_t EraseEngineId(std::vector<std::wstring> &ids, std::wstring_view id);

// Deletes engine `id`'s key and takes it out of engineOrder and
// fullwidthEngines, for an engine whose folder is gone; a failure is only
// logged.
void ForgetEngineSettings(std::wstring_view id);

// Every engine id the settings hold anything for, an engine key of no values
// included; one in more than one of the keys, engineOrder and
// fullwidthEngines comes more than once. What cannot be read is left out.
std::vector<std::wstring> EngineIdsInSettings();

// The reload counters (Runtime\Requests), by value name as stored.
using ReloadRequests = std::map<std::wstring, uint64_t>;

// Empty when the key is absent; nullopt when it exists but cannot be read
// whole. A value of another type is skipped: the settings app writes these,
// not the user.
std::optional<ReloadRequests> ReadReloadRequests();

} // namespace MacishType::Windows
