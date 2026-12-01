#include "TextServiceSettings.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <string>

#include "AccessControl.h"
#include "Log.h"
#include "RegistryKey.h"
#include "StringConvert.h"

namespace MacishType::Windows {

namespace Names = SettingsNames;

const std::wstring &TextServiceKeyPath() {
    static const std::wstring path =
        std::wstring(Names::c_RootPath) + L'\\' + Names::c_TextServicePath;
    return path;
}

TextServiceSettings ReadTextServiceSettings(const RegistryKey &key,
                                            const IgnoredSetting &ignored) {
    TextServiceSettings settings;
    const wchar_t *name = Names::c_AlphanumericModeKey;
    if (std::optional<std::wstring> stored =
            ReadStringValue(key, name, ignored)) {
        if (std::optional<AlphanumericModeKey> choice =
                ParseAlphanumericModeKey(*stored)) {
            settings.alphanumericModeKey = *choice;
        } else if (ignored) {
            ignored(name, " = " + Narrow(*stored));
        }
    }
    settings.holdLimitMilliseconds =
        ReadDwordInRange(key, Names::c_AlphanumericModeKeyHoldLimit, 0,
                         Names::c_AlphanumericModeKeyHoldLimitMax, ignored)
            .value_or(settings.holdLimitMilliseconds);
    settings.shiftSpaceTogglesFullwidth =
        ReadBool(key, Names::c_ShiftSpaceTogglesFullwidth, ignored)
            .value_or(settings.shiftSpaceTogglesFullwidth);
    settings.ctrlShiftCyclesEngines =
        ReadBool(key, Names::c_CtrlShiftCyclesEngines, ignored)
            .value_or(settings.ctrlShiftCyclesEngines);
    return settings;
}

namespace {

// Null when it cannot be opened, which a missing key is quiet about.
RegistryKey OpenTextServiceKey() {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key =
        RegistryKey::Open(HKEY_CURRENT_USER, TextServiceKeyPath().c_str(),
                          KEY_QUERY_VALUE, &status);
    if (!key) {
        // Access denied means the key lacks its grant to sandboxes. Once
        // per process: the TIP reads it on every tap.
        static std::atomic_flag reported;
        if (status != ERROR_FILE_NOT_FOUND && !reported.test_and_set()) {
            MACISHTYPE_ERROR() << "cannot read the text service key, error "
                               << status;
        }
    }
    return key;
}

} // namespace

TextServiceSettings ReadTextServiceSettings() {
    RegistryKey key = OpenTextServiceKey();
    return key ? ReadTextServiceSettings(key) : TextServiceSettings();
}

bool TogglesFullwidth(const WebKeyEvent &event, bool shiftUsed) {
    return !shiftUsed && IsFullwidthToggle(event) &&
           ReadTextServiceSettings().shiftSpaceTogglesFullwidth;
}

bool FullwidthState::EngineOn(std::string_view id) const {
    std::wstring name = Widen(id);
    return std::ranges::any_of(engines, [&name](const std::wstring &entry) {
        return SameIgnoringCase(entry, name);
    });
}

FullwidthState ReadFullwidthState() {
    FullwidthState state;
    if (RegistryKey key = OpenTextServiceKey()) {
        state.engines = key.ReadMultiString(Names::c_FullwidthEngines)
                            .value_or(std::vector<std::wstring>());
        state.alphanumeric =
            key.ReadDword(Names::c_AlphanumericFullwidth).value_or(0) == 1;
    }
    return state;
}

unsigned int TextServiceSettingsChangedMessage() {
    constexpr wchar_t c_Name[] = L"MacishTypeTextServiceSettingsChanged";
    static const UINT message = RegisterWindowMessageW(c_Name);
    return message;
}

void EnsureTextServiceKey() {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key =
        RegistryKey::Create(HKEY_CURRENT_USER, TextServiceKeyPath().c_str(),
                            READ_CONTROL | WRITE_DAC, &status);
    GrantResult result =
        key ? GrantAccess(key.Get(), SE_REGISTRY_KEY, KEY_READ,
                          {WinBuiltinAnyPackageSid, WinRestrictedCodeSid})
            : GrantResult{static_cast<DWORD>(status), "RegCreateKeyExW"};
    if (result.error != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "cannot open the text service key to sandboxed "
                           << "processes, " << result.failedCall << " error "
                           << result.error;
    }
}

} // namespace MacishType::Windows
