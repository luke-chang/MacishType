#include "InstallerRecord.h"

#include "RegistryKey.h"
#include "SettingsNames.h"

namespace MacishType::Windows::InstallerRecord {

namespace {

const wchar_t *RecordPath() {
    static const std::wstring path = std::wstring(SettingsNames::c_RootPath) +
                                     L"\\" + SettingsNames::c_InstallerPath;
    return path.c_str();
}

bool IsEmpty(HKEY key) {
    DWORD values = 0;
    DWORD subkeys = 0;
    return RegQueryInfoKeyW(key, nullptr, nullptr, nullptr, &subkeys, nullptr,
                            nullptr, &values, nullptr, nullptr, nullptr,
                            nullptr) == ERROR_SUCCESS &&
           values == 0 && subkeys == 0;
}

} // namespace

std::vector<std::wstring> Read(HKEY user, const wchar_t *name) {
    const RegistryKey record =
        RegistryKey::Open(user, RecordPath(), KEY_QUERY_VALUE);
    if (!record) {
        return {};
    }
    return record.ReadMultiString(name).value_or(std::vector<std::wstring>());
}

bool Write(HKEY user, const wchar_t *name,
           const std::vector<std::wstring> &values) {
    const RegistryKey record =
        RegistryKey::Create(user, RecordPath(), KEY_SET_VALUE);
    return record && record.WriteMultiString(name, values) == ERROR_SUCCESS;
}

void Delete(HKEY user, const wchar_t *name) {
    const RegistryKey record =
        RegistryKey::Open(user, RecordPath(), KEY_SET_VALUE | KEY_QUERY_VALUE);
    if (!record) {
        return;
    }
    record.DeleteValue(name);
    if (!IsEmpty(record.Get())) {
        return;
    }
    RegDeleteKeyW(user, RecordPath());
    // The settings key too, when the record was all it held.
    bool rootEmpty = false;
    {
        const RegistryKey root =
            RegistryKey::Open(user, SettingsNames::c_RootPath, KEY_QUERY_VALUE);
        rootEmpty = root && IsEmpty(root.Get());
    }
    if (rootEmpty) {
        RegDeleteKeyW(user, SettingsNames::c_RootPath);
    }
}

} // namespace MacishType::Windows::InstallerRecord
