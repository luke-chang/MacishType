#pragma once

#include <optional>
#include <string>

#include "MacishType/JsonValue.h"
#include "MacishType/Manifest.h"

#include "../../Common/JsonReader.h"

namespace MacishType::Windows {

// `value` in jshost's form, whose == compares JSON deeply: what conditions
// evaluate against and what option values are matched with. Objects are
// sorted by key, a repeated key keeping its last value as JSON.parse does.
MacishType::JsonValue ComparableJson(const JsonValue &value);

// Where among `field`'s options the one whose value is `value` (in
// ComparableJson's form) is; nullopt when none is.
std::optional<size_t> OptionIndex(const MacishType::SettingsField &field,
                                  const MacishType::JsonValue &value);

// Whether associated mode is on for an engine: the user's choice `stored`,
// else the default of the manifest's enableAssociatedMode system field. Off
// when the manifest declares no such field or the host has no dictionary
// for the language.
bool ResolvedAssociatedMode(const MacishType::ManifestData &manifest,
                            bool associatedAvailable,
                            std::optional<bool> stored);

// The manifest.settings object the engine observes, its fields in
// declaration order: the value `storedJson` (the engine's manifestSettings
// object) holds for a field when it fits the field, else the field's
// default. The enableAssociatedMode system field carries `associatedMode`,
// and is left out when that is nullopt (no dictionary for the language).
// `engineId` names the engine in the log.
std::string SettingsValuesJson(const MacishType::ManifestData &manifest,
                               const std::string &storedJson,
                               std::optional<bool> associatedMode,
                               const std::string &engineId);

// What an engine reads of the user's settings: ResolvedAssociatedMode, and
// SettingsValuesJson with it when the host has a dictionary.
struct ResolvedEngineSettings {
    bool associatedMode = false;
    std::string valuesJson;
};
ResolvedEngineSettings
ResolveEngineSettings(const MacishType::ManifestData &manifest,
                      bool associatedAvailable,
                      std::optional<bool> storedAssociatedMode,
                      const std::string &storedJson,
                      const std::string &engineId);

} // namespace MacishType::Windows
