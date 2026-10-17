#include "SettingsStore.h"

#include "../Common/Log.h"
#include "../Common/RegistryKey.h"
#include "../Common/StringConvert.h"

namespace MacishType::Windows {

namespace Names = SettingsNames;

namespace {

// How the log names a value: `where` is its key's path below the root,
// empty for the root itself.
std::string ValueLabel(const std::wstring &where, const wchar_t *name) {
    return Narrow(where.empty() ? name : where + L'\\' + name);
}

// A REG_DWORD of 0 or 1; nullopt for anything else.
std::optional<bool> ReadBool(const RegistryKey &key, const wchar_t *name,
                             const std::wstring &where = {}) {
    std::optional<DWORD> value = key.ReadDword(name);
    if (value == 0u || value == 1u) {
        return *value == 1;
    }
    if (value) {
        MACISHTYPE_NOTICE() << "settings: ignoring " << ValueLabel(where, name)
                            << " = " << *value;
    } else if (key.HasValue(name)) {
        MACISHTYPE_NOTICE() << "settings: ignoring " << ValueLabel(where, name)
                            << ", not a REG_DWORD";
    }
    return std::nullopt;
}

// A REG_SZ in UTF-8; empty for anything else.
std::string ReadString(const RegistryKey &key, const wchar_t *name,
                       const std::wstring &where) {
    std::optional<std::wstring> value = key.ReadString(name);
    if (!value && key.HasValue(name)) {
        MACISHTYPE_NOTICE() << "settings: ignoring " << ValueLabel(where, name)
                            << ", not a REG_SZ";
    }
    return value ? Narrow(*value) : std::string();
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
// the engines' settings, and taking it as none would turn every engine back
// on.
std::optional<std::vector<std::pair<std::wstring, EngineUserSettings>>>
ReadEngineSettings(const RegistryKey &root) {
    std::vector<std::pair<std::wstring, EngineUserSettings>> engines;
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey enginesKey = RegistryKey::Open(
        root.Get(), Names::c_EnginesPath, KEY_READ, &status);
    if (!enginesKey) {
        if (status == ERROR_FILE_NOT_FOUND) {
            return engines;
        }
        MACISHTYPE_ERROR() << "cannot read the engines key, error " << status;
        return std::nullopt;
    }
    for (const std::wstring &id : enginesKey.SubkeyNames()) {
        RegistryKey engine = RegistryKey::Open(enginesKey.Get(), id.c_str(),
                                               KEY_READ, &status);
        if (!engine) {
            // One deleted after the listing is simply gone.
            if (status == ERROR_FILE_NOT_FOUND) {
                continue;
            }
            MACISHTYPE_ERROR() << "cannot read engine key " << Narrow(id)
                               << ", error " << status;
            return std::nullopt;
        }
        std::wstring where = std::wstring(Names::c_EnginesPath) + L'\\' + id;
        EngineUserSettings settings;
        settings.enabled = ReadBool(engine, Names::c_Enabled, where)
                               .value_or(Names::c_EnabledDefault);
        settings.enableAssociatedMode =
            ReadBool(engine, Names::c_EnableAssociatedMode, where);
        settings.manifestSettingsJson =
            ReadString(engine, Names::c_ManifestSettings, where);
        // A key that sets nothing but defaults, or holds only what the host
        // writes, adds no record.
        if (settings != EngineUserSettings()) {
            engines.emplace_back(id, std::move(settings));
        }
    }
    return engines;
}

} // namespace

const EngineUserSettings &
SettingsSnapshot::Engine(std::wstring_view id) const {
    static const EngineUserSettings c_Defaults;
    for (const auto &[name, settings] : engines) {
        if (SameIgnoringCase(name, id)) {
            return settings;
        }
    }
    return c_Defaults;
}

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
    settings.engineAlertSounds = ReadBool(root, Names::c_EngineAlertSounds)
                                     .value_or(settings.engineAlertSounds);
    settings.engineOrder = ReadEngineOrder(root);
    std::optional<std::vector<std::pair<std::wstring, EngineUserSettings>>>
        engines = ReadEngineSettings(root);
    if (!engines) {
        return std::nullopt;
    }
    settings.engines = std::move(*engines);
    return settings;
}

} // namespace MacishType::Windows
