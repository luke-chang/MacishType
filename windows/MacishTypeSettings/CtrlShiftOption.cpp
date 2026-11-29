#include "CtrlShiftOption.h"

#include <string_view>

#include "../Common/Log.h"
#include "../Common/SettingsNames.h"
#include "../Common/SettingsWatch.h"
#include "../Common/StringConvert.h"
#include "../Common/TextServiceSettings.h"
#include "../Common/ToggleHotkeys.h"
#include "SettingsWriter.h"

namespace MacishType::Windows {

namespace {

// Changes to the user's own Windows settings, kept in the channel.
void LogHotkeys(bool failed, std::wstring_view line) {
    if (failed) {
        MACISHTYPE_ERROR() << "settings: " << Narrow(line);
    } else {
        MACISHTYPE_NOTICE() << "settings: " << Narrow(line);
    }
}

// The TIPs' tooltips name the chord, and the taskbar keeps its copy of a
// tooltip until told.
bool WriteSwitch(bool on) {
    bool written =
        WriteTextServiceBool(SettingsNames::c_CtrlShiftCyclesEngines, on,
                             SettingsNames::c_CtrlShiftCyclesEnginesDefault);
    if (written) {
        PostMessageW(HWND_BROADCAST, TextServiceSettingsChangedMessage(), 0, 0);
    }
    return written;
}

} // namespace

bool TakeOverCtrlShift() {
    if (!TurnOffSystemCtrlShift(HKEY_CURRENT_USER, LogHotkeys)) {
        return false;
    }
    if (WriteSwitch(true)) {
        return true;
    }
    RestoreSystemCtrlShift(HKEY_CURRENT_USER, LogHotkeys);
    return false;
}

bool GiveBackCtrlShift() {
    bool written = WriteSwitch(false);
    RestoreSystemCtrlShift(HKEY_CURRENT_USER, LogHotkeys);
    return written;
}

void SettleCtrlShiftSwitch() {
    if (!ReadTextServiceSettings().ctrlShiftCyclesEngines ||
        !SystemHoldsCtrlShift(HKEY_CURRENT_USER)) {
        return;
    }
    MACISHTYPE_NOTICE() << "settings: the system holds Ctrl+Shift again, so "
                           "changing engines with it is turned off";
    ForgetSystemCtrlShift(HKEY_CURRENT_USER);
    WriteSwitch(false);
}

LSTATUS WatchToggleHotkeys(RegistryKey &key, HANDLE event) {
    // The parent of c_ToggleKey, its subtree included: the hotkeys' own key
    // need not be there. Opened again when the request finds it deleted.
    LSTATUS status = ERROR_SUCCESS;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!key) {
            key = RegistryKey::Open(HKEY_CURRENT_USER, c_KeyboardLayoutKey,
                                    KEY_NOTIFY, &status);
            if (!key) {
                return status;
            }
        }
        status = RegNotifyChangeKeyValue(key.Get(), TRUE, c_SettingsNotifyFilter,
                                         event, TRUE);
        if (status != ERROR_KEY_DELETED) {
            return status;
        }
        key = RegistryKey();
    }
    return status;
}

} // namespace MacishType::Windows
