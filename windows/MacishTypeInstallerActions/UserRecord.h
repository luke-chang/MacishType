#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "../Common/RegistryKey.h"

// The hive of the user a custom action runs as, and the record in it
// (Common\InstallerRecord.h): what an installation changed in that user's
// own Windows settings, for the removal to put back. make.ps1's install and
// uninstall write and read the same.

namespace MacishType::Windows {

// HKEY_CURRENT_USER of the user this thread runs as, which the predefined
// handle is not once the thread impersonates.
RegistryKey CurrentUserHive(REGSAM access);

// InstallerRecord's, in that hive.
std::vector<std::wstring> ReadRecord(const wchar_t *name);
bool WriteRecord(const wchar_t *name, const std::vector<std::wstring> &values);
void DeleteRecord(const wchar_t *name);

} // namespace MacishType::Windows
