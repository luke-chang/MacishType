#include "SettingsStore.h"

#include "../Common/Log.h"
#include "../Common/RegistryKey.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

namespace Names = SettingsNames;

namespace {

// A REG_DWORD of 0 or 1; anything else is the default.
bool ReadBool(const RegistryKey &key, const wchar_t *name, bool fallback) {
    std::optional<DWORD> value = key.ReadDword(name);
    if (value == 0u || value == 1u) {
        return *value == 1;
    }
    if (value) {
        MACISHTYPE_NOTICE() << "settings: ignoring " << Narrow(name) << " = "
                            << *value;
    } else if (key.HasValue(name)) {
        MACISHTYPE_NOTICE() << "settings: ignoring " << Narrow(name)
                            << ", not a REG_DWORD";
    }
    return fallback;
}

} // namespace

std::optional<SettingsSnapshot> ReadSettingsSnapshot() {
    SettingsSnapshot settings;
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey root = RegistryKey::Open(HKEY_CURRENT_USER, Names::c_RootPath,
                                         KEY_READ, &status);
    if (!root) {
        if (status == ERROR_FILE_NOT_FOUND) {
            return settings;
        }
        MACISHTYPE_ERROR() << "cannot read the settings key, error "
                           << status;
        return std::nullopt;
    }
    settings.engineAlertSounds = ReadBool(root, Names::c_EngineAlertSounds,
                                          settings.engineAlertSounds);
    return settings;
}

} // namespace MacishType::Windows
