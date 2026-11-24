#include "UserRecord.h"

#include "../Common/SettingsNames.h"

namespace MacishType::Windows {

namespace {

std::wstring RecordPath() {
    return std::wstring(SettingsNames::c_RootPath) + L"\\" +
           SettingsNames::c_InstallerPath;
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

RegistryKey CurrentUserHive(REGSAM access) {
    HKEY root = nullptr;
    if (RegOpenCurrentUser(access, &root) != ERROR_SUCCESS) {
        return RegistryKey();
    }
    return RegistryKey(root);
}

std::vector<std::wstring> ReadRecord(const wchar_t *name) {
    const RegistryKey user = CurrentUserHive(KEY_READ);
    const RegistryKey record =
        user ? RegistryKey::Open(user.Get(), RecordPath().c_str(),
                                 KEY_QUERY_VALUE)
             : RegistryKey();
    if (!record) {
        return {};
    }
    return record.ReadMultiString(name).value_or(std::vector<std::wstring>());
}

bool WriteRecord(const wchar_t *name, const std::vector<std::wstring> &values) {
    const RegistryKey user = CurrentUserHive(KEY_READ | KEY_WRITE);
    const RegistryKey record =
        user ? RegistryKey::Create(user.Get(), RecordPath().c_str(),
                                   KEY_SET_VALUE)
             : RegistryKey();
    return record && record.WriteMultiString(name, values) == ERROR_SUCCESS;
}

void DeleteRecord(const wchar_t *name) {
    const RegistryKey user = CurrentUserHive(KEY_READ | KEY_WRITE);
    if (!user) {
        return;
    }
    const RegistryKey record = RegistryKey::Open(
        user.Get(), RecordPath().c_str(), KEY_SET_VALUE | KEY_QUERY_VALUE);
    if (!record) {
        return;
    }
    record.DeleteValue(name);
    if (!IsEmpty(record.Get())) {
        return;
    }
    RegDeleteKeyW(user.Get(), RecordPath().c_str());
    // The settings key too, when the record was all it held.
    bool rootEmpty = false;
    {
        const RegistryKey root = RegistryKey::Open(
            user.Get(), SettingsNames::c_RootPath, KEY_QUERY_VALUE);
        rootEmpty = root && IsEmpty(root.Get());
    }
    if (rootEmpty) {
        RegDeleteKeyW(user.Get(), SettingsNames::c_RootPath);
    }
}

} // namespace MacishType::Windows
