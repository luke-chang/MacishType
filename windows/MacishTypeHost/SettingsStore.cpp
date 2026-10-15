#include "SettingsStore.h"

#include "../Common/Log.h"
#include "../Common/RegistryKey.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

namespace Names = SettingsNames;

namespace {

// A REG_DWORD of 0 or 1; anything else is the default. `where` names the
// key for the log when it is not the root.
bool ReadBool(const RegistryKey &key, const wchar_t *name, bool fallback,
              const std::wstring &where = {}) {
    std::optional<DWORD> value = key.ReadDword(name);
    if (value == 0u || value == 1u) {
        return *value == 1;
    }
    auto label = [&] {
        return Narrow(where.empty() ? name : where + L'\\' + name);
    };
    if (value) {
        MACISHTYPE_NOTICE() << "settings: ignoring " << label() << " = "
                            << *value;
    } else if (key.HasValue(name)) {
        MACISHTYPE_NOTICE() << "settings: ignoring " << label()
                            << ", not a REG_DWORD";
    }
    return fallback;
}

std::vector<std::wstring> ReadEngineOrder(const RegistryKey &root) {
    std::optional<std::vector<std::wstring>> ids =
        root.ReadMultiString(Names::c_EngineOrder);
    if (!ids && root.HasValue(Names::c_EngineOrder)) {
        MACISHTYPE_NOTICE() << "settings: ignoring engineOrder, not a "
                               "REG_MULTI_SZ";
    }
    return ids.value_or(std::vector<std::wstring>());
}

// nullopt when a key that exists cannot be read: that says nothing about
// which engines are off, and taking it as none would turn them all on.
std::optional<std::vector<std::wstring>>
ReadDisabledEngines(const RegistryKey &root) {
    std::vector<std::wstring> disabled;
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey engines = RegistryKey::Open(root.Get(), Names::c_EnginesPath,
                                            KEY_READ, &status);
    if (!engines) {
        if (status == ERROR_FILE_NOT_FOUND) {
            return disabled;
        }
        MACISHTYPE_ERROR() << "cannot read the engines key, error " << status;
        return std::nullopt;
    }
    for (const std::wstring &id : engines.SubkeyNames()) {
        RegistryKey engine =
            RegistryKey::Open(engines.Get(), id.c_str(), KEY_READ, &status);
        if (!engine) {
            // One deleted after the listing is simply gone.
            if (status == ERROR_FILE_NOT_FOUND) {
                continue;
            }
            MACISHTYPE_ERROR() << "cannot read engine key " << Narrow(id)
                               << ", error " << status;
            return std::nullopt;
        }
        if (!ReadBool(engine, Names::c_Enabled, Names::c_EnabledDefault,
                      std::wstring(Names::c_EnginesPath) + L'\\' + id)) {
            disabled.push_back(id);
        }
    }
    return disabled;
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
    settings.engineOrder = ReadEngineOrder(root);
    std::optional<std::vector<std::wstring>> disabled =
        ReadDisabledEngines(root);
    if (!disabled) {
        return std::nullopt;
    }
    settings.disabledEngines = std::move(*disabled);
    return settings;
}

} // namespace MacishType::Windows
