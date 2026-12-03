#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "MacishType/IndexLabels.h"
#include "MacishType/Manifest.h"

#include "../Common/TextServiceSettings.h"

namespace MacishType::Windows {

// Each writes one setting the user changed. A value equal to its default is
// deleted instead, so the setting follows the default should it change.
// Keys open afresh each time, and a write that changes part of a value
// reads that value from the registry first. False when the write failed,
// which is logged.

// A root REG_DWORD 0 or 1, such as engineAlertSounds.
bool WriteRootBool(const wchar_t *name, bool value, bool defaultValue);
bool WriteSelectionKeys(AssociatedSelectionKeys keys);
bool WriteDefaultInputMode(DefaultInputMode mode);
bool WriteAlphanumericModeKey(AlphanumericModeKey key);
// A REG_DWORD 0 or 1 under the text service key, such as
// shiftSpaceTogglesFullwidth.
bool WriteTextServiceBool(const wchar_t *name, bool value, bool defaultValue);
// For a text service setting that running TIPs act on as it changes: tells
// them when `written`, which it passes on.
bool BroadcastIfWritten(bool written);
// `shown` is every engine listed, in the order the user gave them.
bool WriteEngineOrder(const std::vector<std::wstring> &shown);
bool WriteEngineEnabled(const std::wstring &id, bool enabled);
bool WriteAssociatedMode(const std::wstring &id, bool on, bool defaultValue);
bool WriteFontSize(const std::wstring &id, int size);
// `valueJson` goes into the engine's manifestSettings under `field`'s key.
bool WriteManifestSetting(const std::wstring &id,
                          const MacishType::SettingsField &field,
                          const std::string &valueJson);
// Counts the engine's reload counter (SettingsNames.h) up by one; the value
// written, or nullopt when the write failed, which is logged.
std::optional<uint64_t> WriteReloadRequest(const std::wstring &id);

} // namespace MacishType::Windows
