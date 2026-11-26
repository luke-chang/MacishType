#pragma once

#include <windows.h>

#include <string>
#include <vector>

#include "../Common/RegistryKey.h"

// The hive of the user a custom action runs as, and the installer's record
// in it: what an installation changed in that user's own Windows settings,
// for the removal to put back. Each value is a multi-string; make.ps1's
// install and uninstall write and read the same.

namespace MacishType::Windows {

// HKEY_CURRENT_USER of the user this thread runs as, which the predefined
// handle is not once the thread impersonates.
RegistryKey CurrentUserHive(REGSAM access);

std::vector<std::wstring> ReadRecord(const wchar_t *name);
bool WriteRecord(const wchar_t *name, const std::vector<std::wstring> &values);
// Takes the record's key away once it holds nothing, and the settings key
// with it when that holds nothing else.
void DeleteRecord(const wchar_t *name);

} // namespace MacishType::Windows
