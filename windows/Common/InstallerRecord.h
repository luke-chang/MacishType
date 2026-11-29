#pragma once

#include <windows.h>

#include <string>
#include <vector>

// The record of what was changed in a user's own Windows settings, for a
// removal to put back, under that user's settings key
// (SettingsNames::c_InstallerPath). Each value is a multi-string. `user` is
// the root of the user's hive: in a custom action, the impersonated user's,
// which HKEY_CURRENT_USER is not.

namespace MacishType::Windows::InstallerRecord {

std::vector<std::wstring> Read(HKEY user, const wchar_t *name);
bool Write(HKEY user, const wchar_t *name,
           const std::vector<std::wstring> &values);
// Takes the record's key away once it holds nothing, and the settings key
// with it when that holds nothing else.
void Delete(HKEY user, const wchar_t *name);

} // namespace MacishType::Windows::InstallerRecord
