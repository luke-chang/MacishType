#include "SystemHotkeys.h"

#include <windows.h>

#include <cwchar>

namespace MacishType::Windows {

namespace {

// The shell's keyboard-switching hotkeys, held as REG_SZ under the key
// below: 1 is Alt+Shift, 2 is Ctrl+Shift, 3 is unassigned, 4 the grave
// accent. All three bind independently, and any of them is enough to take
// the chord. A missing value is the shell's default, the key included: for
// the layout hotkey that is Ctrl+Shift.
constexpr wchar_t c_ToggleKey[] = L"Keyboard Layout\\Toggle";
constexpr wchar_t c_CtrlShift[] = L"2";

bool BoundToCtrlShift(const wchar_t *valueName, bool byDefault) {
    wchar_t held[8] = L"";
    DWORD size = sizeof(held);
    LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, c_ToggleKey, valueName,
                                  RRF_RT_REG_SZ, nullptr, held, &size);
    if (status == ERROR_FILE_NOT_FOUND) {
        return byDefault;
    }
    return status == ERROR_SUCCESS && wcscmp(held, c_CtrlShift) == 0;
}

} // namespace

bool SystemHoldsCtrlShift() {
    return BoundToCtrlShift(L"Hotkey", false) ||
           BoundToCtrlShift(L"Language Hotkey", false) ||
           BoundToCtrlShift(L"Layout Hotkey", true);
}

} // namespace MacishType::Windows
