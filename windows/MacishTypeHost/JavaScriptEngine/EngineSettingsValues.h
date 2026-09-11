#pragma once

#include <string>

#include "MacishType/Manifest.h"

namespace MacishType::Windows {

// The manifest.settings object the engine observes, built from the schema
// defaults. The enableAssociatedMode system field appears only when the
// host has a dictionary for the engine's language.
std::string
DefaultSettingsValuesJson(const MacishType::ManifestData &manifest,
                          bool associatedAvailable);

// The enableAssociatedMode value those defaults yield.
bool DefaultAssociatedModeEnabled(const MacishType::ManifestData &manifest,
                                  bool associatedAvailable);

} // namespace MacishType::Windows
