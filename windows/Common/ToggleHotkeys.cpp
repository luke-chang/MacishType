#include "ToggleHotkeys.h"

#include <algorithm>
#include <string>
#include <vector>

#include "InstallerRecord.h"
#include "RegistryKey.h"
#include "StringConvert.h"

namespace MacishType::Windows {

namespace {

constexpr wchar_t c_Record[] = L"ctrlShiftHotkeys";

// SPI_SETLANGTOGGLE has the shell read the hotkeys again; writing them
// alone leaves it on what it read at sign-in.
void ReloadHotkeys(const HotkeyLog &log) {
    if (!SystemParametersInfoW(SPI_SETLANGTOGGLE, 0, nullptr, 0)) {
        log(true, L"could not have the shell read the hotkeys again: " +
                      ErrorText(GetLastError()));
    }
}

} // namespace

bool TurnOffSystemCtrlShift(HKEY user, const HotkeyLog &log) {
    std::vector<const wchar_t *> bound;
    for (const ToggleHotkey &hotkey : c_ToggleHotkeys) {
        if (BoundToCtrlShift(user, hotkey)) {
            bound.push_back(hotkey.name);
        }
    }
    if (bound.empty()) {
        return true;
    }
    const RegistryKey toggle = RegistryKey::Create(
        user, c_ToggleKey, KEY_QUERY_VALUE | KEY_SET_VALUE);
    if (!toggle) {
        log(true, L"could not open the keyboard switching hotkeys");
        return false;
    }
    // Written before anything changes, so whatever changes can be put back.
    std::vector<std::wstring> record = InstallerRecord::Read(user, c_Record);
    for (const wchar_t *name : bound) {
        const std::wstring prefix = std::wstring(name) + L"=";
        bool recorded =
            std::ranges::any_of(record, [&prefix](const std::wstring &entry) {
                return entry.starts_with(prefix);
            });
        // Bound to Ctrl+Shift, it held "2" unless it was missing.
        if (!recorded) {
            record.push_back(prefix +
                             (toggle.HasValue(name) ? c_ToggleCtrlShift : L""));
        }
    }
    if (!InstallerRecord::Write(user, c_Record, record)) {
        log(true, L"left the hotkeys alone: could not record them");
        return false;
    }
    bool unassigned = true;
    for (const wchar_t *name : bound) {
        const LSTATUS status = toggle.WriteString(name, c_ToggleUnassigned);
        if (status == ERROR_SUCCESS) {
            log(false, L"unassigned " + std::wstring(name));
        } else {
            log(true, L"could not unassign " + std::wstring(name) + L": " +
                          ErrorText(static_cast<DWORD>(status)));
            unassigned = false;
        }
    }
    if (!unassigned) {
        RestoreSystemCtrlShift(user, log);
        return false;
    }
    ReloadHotkeys(log);
    return true;
}

bool RestoreSystemCtrlShift(HKEY user, const HotkeyLog &log) {
    const std::vector<std::wstring> record = InstallerRecord::Read(user, c_Record);
    if (record.empty()) {
        return false;
    }
    LSTATUS opened = ERROR_SUCCESS;
    const RegistryKey toggle = RegistryKey::Open(
        user, c_ToggleKey, KEY_QUERY_VALUE | KEY_SET_VALUE, &opened);
    if (opened == ERROR_FILE_NOT_FOUND) {
        // Taken away since, with nothing left to put back in it.
        log(false, L"no keyboard switching hotkeys to restore");
        InstallerRecord::Delete(user, c_Record);
        return false;
    }
    if (!toggle) {
        log(true, L"could not open the keyboard switching hotkeys: " +
                      ErrorText(static_cast<DWORD>(opened)));
        return false;
    }
    std::vector<std::wstring> left;
    bool restored = false;
    for (const std::wstring &entry : record) {
        const size_t separator = entry.find(L'=');
        if (separator == std::wstring::npos) {
            continue;
        }
        const std::wstring name = entry.substr(0, separator);
        const std::wstring held = entry.substr(separator + 1);
        if (toggle.ReadString(name.c_str()) != c_ToggleUnassigned) {
            log(false, L"left as the user set it: " + name);
            continue;
        }
        const LSTATUS status = held.empty()
                                   ? toggle.DeleteValue(name.c_str())
                                   : toggle.WriteString(name.c_str(), held);
        if (status == ERROR_SUCCESS) {
            log(false, L"restored " + name);
            restored = true;
        } else {
            log(true, L"could not restore " + name + L": " +
                          ErrorText(static_cast<DWORD>(status)));
            left.push_back(entry);
        }
    }
    if (left.empty()) {
        InstallerRecord::Delete(user, c_Record);
    } else {
        InstallerRecord::Write(user, c_Record, left);
    }
    if (restored) {
        ReloadHotkeys(log);
    }
    return restored;
}

void ForgetSystemCtrlShift(HKEY user) {
    InstallerRecord::Delete(user, c_Record);
}

} // namespace MacishType::Windows
