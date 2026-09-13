#include "SystemHotkeys.h"

#include <windows.h>

#include <cwchar>

namespace MacishType::Windows {

namespace {

// The shell's keyboard-switching hotkeys, held as REG_SZ under the key
// below: 1 is Alt+Shift, 2 is Ctrl+Shift, 3 is unassigned, 4 the grave
// accent. All three bind independently, and any of them is enough to take
// the chord.
constexpr wchar_t c_ToggleKey[] = L"Keyboard Layout\\Toggle";
constexpr wchar_t c_CtrlShift[] = L"2";

bool BoundToCtrlShift(const wchar_t *valueName) {
    wchar_t held[8] = L"";
    DWORD size = sizeof(held);
    if (RegGetValueW(HKEY_CURRENT_USER, c_ToggleKey, valueName,
                     RRF_RT_REG_SZ, nullptr, held, &size) !=
        ERROR_SUCCESS) {
        return false;
    }
    return wcscmp(held, c_CtrlShift) == 0;
}

} // namespace

bool SystemHoldsCtrlShift() {
    return BoundToCtrlShift(L"Hotkey") ||
           BoundToCtrlShift(L"Language Hotkey") ||
           BoundToCtrlShift(L"Layout Hotkey");
}

} // namespace MacishType::Windows
