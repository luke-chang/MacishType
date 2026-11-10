#include "TextServiceSettings.h"

#include <windows.h>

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
    return settings;
}

TextServiceSettings ReadTextServiceSettings() {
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
        return {};
    }
    return ReadTextServiceSettings(key);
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
