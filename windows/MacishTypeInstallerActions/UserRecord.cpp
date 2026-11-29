#include "UserRecord.h"

#include "../Common/InstallerRecord.h"

namespace MacishType::Windows {

RegistryKey CurrentUserHive(REGSAM access) {
    HKEY root = nullptr;
    if (RegOpenCurrentUser(access, &root) != ERROR_SUCCESS) {
        return RegistryKey();
    }
    return RegistryKey(root);
}

std::vector<std::wstring> ReadRecord(const wchar_t *name) {
    const RegistryKey user = CurrentUserHive(KEY_READ);
    return user ? InstallerRecord::Read(user.Get(), name)
                : std::vector<std::wstring>();
}

bool WriteRecord(const wchar_t *name, const std::vector<std::wstring> &values) {
    const RegistryKey user = CurrentUserHive(KEY_READ | KEY_WRITE);
    return user && InstallerRecord::Write(user.Get(), name, values);
}

void DeleteRecord(const wchar_t *name) {
    const RegistryKey user = CurrentUserHive(KEY_READ | KEY_WRITE);
    if (user) {
        InstallerRecord::Delete(user.Get(), name);
    }
}

} // namespace MacishType::Windows
