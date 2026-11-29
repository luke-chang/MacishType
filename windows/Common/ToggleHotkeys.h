#pragma once

#include <windows.h>

#include <cwchar>
#include <functional>
#include <string_view>

namespace MacishType::Windows {

// The shell's keyboard-switching hotkeys, held as REG_SZ under the key
// below: 1 is Alt+Shift, 2 is Ctrl+Shift, 3 is unassigned, 4 the grave
// accent. All three bind independently, and any of them is enough to take
// the chord. A missing value is the shell's default, the key included: for
// the layout hotkey that is Ctrl+Shift.
inline constexpr wchar_t c_KeyboardLayoutKey[] = L"Keyboard Layout";
inline constexpr wchar_t c_ToggleKey[] = L"Keyboard Layout\\Toggle";
inline constexpr wchar_t c_ToggleCtrlShift[] = L"2";
inline constexpr wchar_t c_ToggleUnassigned[] = L"3";

struct ToggleHotkey {
    const wchar_t *name;
    bool ctrlShiftWhenMissing;
};

inline constexpr ToggleHotkey c_ToggleHotkeys[] = {
    {L"Hotkey", false},
    {L"Language Hotkey", false},
    {L"Layout Hotkey", true},
};

// Whether `hotkey` binds Ctrl+Shift for the user whose hive `user` is.
inline bool BoundToCtrlShift(HKEY user, const ToggleHotkey &hotkey) {
    wchar_t held[8] = L"";
    DWORD size = sizeof(held);
    const LSTATUS status = RegGetValueW(user, c_ToggleKey, hotkey.name,
                                        RRF_RT_REG_SZ, nullptr, held, &size);
    if (status == ERROR_FILE_NOT_FOUND) {
        return hotkey.ctrlShiftWhenMissing;
    }
    return status == ERROR_SUCCESS && wcscmp(held, c_ToggleCtrlShift) == 0;
}

inline bool SystemHoldsCtrlShift(HKEY user) {
    for (const ToggleHotkey &hotkey : c_ToggleHotkeys) {
        if (BoundToCtrlShift(user, hotkey)) {
            return true;
        }
    }
    return false;
}

// The three below keep, in the record (InstallerRecord.h) under
// "ctrlShiftHotkeys", what each hotkey they unassigned held: entries
// "<value name>=<what it held>", empty when it was missing. make.ps1's
// Restore-CtrlShift reads and puts back the same, by the same rule.

// Where they say what they did, and whether it was a failure.
using HotkeyLog = std::function<void(bool failed, std::wstring_view line)>;

// Unassigns the hotkeys that hold Ctrl+Shift for the user whose hive `user`
// is, recording first what each held, and has the shell give the chord up
// at once. A hotkey recorded already keeps its entry, which holds the
// user's own setting. False when the shell keeps the chord: nothing could
// be recorded, or a hotkey could not be unassigned, and then what changed
// is put back.
bool TurnOffSystemCtrlShift(HKEY user, const HotkeyLog &log);

// Puts back what TurnOffSystemCtrlShift recorded, where a hotkey is still
// unassigned; one the user has set since is theirs. Each entry leaves the
// record but one that could not be written back. Whether it put any back.
bool RestoreSystemCtrlShift(HKEY user, const HotkeyLog &log);

// Drops the record, the hotkeys being the user's own again.
void ForgetSystemCtrlShift(HKEY user);

} // namespace MacishType::Windows
