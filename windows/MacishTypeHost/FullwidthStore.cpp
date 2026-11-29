#include "FullwidthStore.h"

#include <windows.h>

#include <string>
#include <utility>
#include <vector>

#include "../Common/Log.h"
#include "../Common/RegistryKey.h"
#include "../Common/StringConvert.h"
#include "InputEngine.h"
#include "SettingsStore.h"

namespace MacishType::Windows {

void FullwidthStore::Reload() { _state = ReadFullwidthState(); }

bool FullwidthStore::On(const InputEngine &engine) const {
    return engine.FullwidthInput() && _state.EngineOn(engine.Id());
}

bool FullwidthStore::Toggle(const InputEngine &engine) {
    if (!engine.FullwidthInput()) {
        return false;
    }
    std::wstring id = Widen(engine.Id());
    bool on = false;
    std::vector<std::wstring> stored;
    EnsureTextServiceKey();
    // From the key rather than the copy, which the settings watch may not
    // have brought up to date yet. A value of another type is replaced:
    // nothing reads it either.
    LSTATUS status = EditEngineIdList(
        TextServiceKeyPath(), SettingsNames::c_FullwidthEngines,
        UnreadableList::ReplaceOtherType,
        [&](std::vector<std::wstring> &ids) {
            on = EraseEngineId(ids, id) == 0;
            if (on) {
                ids.push_back(id);
            }
            stored = ids;
            return true;
        });
    if (status != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "cannot store the full-width mode of "
                           << engine.Id() << ", error " << status;
        return false;
    }
    _state.engines = std::move(stored);
    MACISHTYPE_INFO() << engine.Id() << ": full-width " << (on ? "on" : "off");
    PostMessageW(HWND_BROADCAST, TextServiceSettingsChangedMessage(), 0, 0);
    return true;
}

bool FullwidthStore::ToggleAlphanumeric() {
    constexpr const wchar_t *c_Name = SettingsNames::c_AlphanumericFullwidth;
    EnsureTextServiceKey();
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key =
        RegistryKey::Open(HKEY_CURRENT_USER, TextServiceKeyPath().c_str(),
                          KEY_QUERY_VALUE | KEY_SET_VALUE, &status);
    // From the key rather than the copy, as for an engine.
    bool on = false;
    if (key) {
        on = key.ReadDword(c_Name).value_or(0) != 1;
        status = on ? key.WriteDword(c_Name, 1) : key.DeleteValue(c_Name);
    }
    if (status != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "cannot store the alphanumeric full-width "
                           << "mode, error " << status;
        return false;
    }
    _state.alphanumeric = on;
    MACISHTYPE_INFO() << "alphanumeric: full-width " << (on ? "on" : "off");
    PostMessageW(HWND_BROADCAST, TextServiceSettingsChangedMessage(), 0, 0);
    return true;
}

} // namespace MacishType::Windows
