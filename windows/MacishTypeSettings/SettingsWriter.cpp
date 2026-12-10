#include "SettingsWriter.h"

#include <windows.h>

#include "../Common/JsonReader.h"
#include "../Common/Log.h"
#include "../Common/RegistryKey.h"
#include "../Common/SettingsNames.h"
#include "../Common/StringConvert.h"
#include "../MacishTypeHost/EngineOrder.h"
#include "../MacishTypeHost/JavaScriptEngine/EngineId.h"
#include "../MacishTypeHost/JavaScriptEngine/EngineSettingsValues.h"
#include "../MacishTypeHost/SettingsStore.h"
#include "SettingsEdits.h"

namespace MacishType::Windows {

namespace Names = SettingsNames;

namespace {

constexpr REGSAM c_WriteAccess = KEY_QUERY_VALUE | KEY_SET_VALUE;

// Opens the key at `path`, making it when `create`, and has `change` write
// value `name` in it. Without `create`, a key that is not there has nothing
// to change.
template <typename Change>
bool Update(const std::wstring &path, const wchar_t *name, bool create,
            Change change) {
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey key =
        create ? RegistryKey::Create(HKEY_CURRENT_USER, path.c_str(),
                                     c_WriteAccess, &status)
               : RegistryKey::Open(HKEY_CURRENT_USER, path.c_str(),
                                   c_WriteAccess, &status);
    if (key) {
        status = change(key);
    } else if (!create && status == ERROR_FILE_NOT_FOUND) {
        status = ERROR_SUCCESS;
    }
    if (status != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "settings: cannot write " << Narrow(path)
                           << '\\' << Narrow(name) << ", error " << status;
    }
    return status == ERROR_SUCCESS;
}

// A REG_DWORD, deleted when it is the default; a bool is 0 or 1.
bool WriteDword(const std::wstring &path, const wchar_t *name, DWORD value,
                DWORD defaultValue) {
    bool remove = value == defaultValue;
    return Update(path, name, !remove, [&](const RegistryKey &key) {
        return remove ? key.DeleteValue(name) : key.WriteDword(name, value);
    });
}

// A REG_SZ, deleted when it is the default.
bool WriteString(const std::wstring &path, const wchar_t *name,
                 const std::wstring &value, bool isDefault) {
    return Update(path, name, !isDefault, [&](const RegistryKey &key) {
        return isDefault ? key.DeleteValue(name) : key.WriteString(name, value);
    });
}

bool SameJson(const std::string &left, const std::string &right) {
    JsonValue leftValue;
    JsonValue rightValue;
    return ParseJson(left, &leftValue) && ParseJson(right, &rightValue) &&
           ComparableJson(leftValue) == ComparableJson(rightValue);
}

} // namespace

bool WriteRootBool(const wchar_t *name, bool value, bool defaultValue) {
    return WriteDword(Names::c_RootPath, name, value, defaultValue);
}

bool WriteSelectionKeys(AssociatedSelectionKeys keys) {
    return WriteString(Names::c_RootPath, Names::c_AssociatedModeSelectionKeys,
                       Widen(associatedSelectionKeysName(keys)),
                       keys == AssociatedSelectionKeys::FollowEngine);
}

// The text service key's values: sandboxed TIPs read them too, so the
// key's grant to them comes first.
bool WriteDefaultInputMode(DefaultInputMode mode) {
    EnsureTextServiceKey();
    return WriteString(TextServiceKeyPath(), Names::c_DefaultInputMode,
                       std::wstring(ChoiceName(c_DefaultInputModeNames, mode)),
                       mode == c_DefaultInputModeDefault);
}

bool WriteAlphanumericModeKey(AlphanumericModeKey key) {
    EnsureTextServiceKey();
    return WriteString(
        TextServiceKeyPath(), Names::c_AlphanumericModeKey,
        std::wstring(ChoiceName(c_AlphanumericModeKeyNames, key)),
        key == c_AlphanumericModeKeyDefault);
}

bool WriteTextServiceBool(const wchar_t *name, bool value, bool defaultValue) {
    EnsureTextServiceKey();
    return WriteDword(TextServiceKeyPath(), name, value, defaultValue);
}

bool BroadcastIfWritten(bool written) {
    if (written) {
        BroadcastTextServiceSettingsChanged();
    }
    return written;
}

bool WriteEngineOrder(const std::vector<std::wstring> &shown) {
    const wchar_t *name = Names::c_EngineOrder;
    return Update(Names::c_RootPath, name, true, [&](const RegistryKey &key) {
        return key.WriteMultiString(
            name, ArrangedEngineOrder(
                      key.ReadMultiString(name).value_or(
                          std::vector<std::wstring>()),
                      shown));
    });
}

bool WriteEngineEnabled(const std::wstring &id, bool enabled) {
    return WriteDword(EngineKeyFullPath(id), Names::c_Enabled, enabled,
                      EngineEnabledByDefault(id));
}

bool WriteAssociatedMode(const std::wstring &id, bool on, bool defaultValue) {
    return WriteDword(EngineKeyFullPath(id), Names::c_EnableAssociatedMode,
                      on, defaultValue);
}

bool WriteFontSize(const std::wstring &id, int size) {
    return WriteDword(EngineKeyFullPath(id), Names::c_CandidateWindowFontSize,
                      static_cast<DWORD>(size),
                      Names::c_CandidateWindowFontSizeDefault);
}

bool WriteManifestSetting(const std::wstring &id,
                          const MacishType::SettingsField &field,
                          const std::string &valueJson) {
    const wchar_t *name = Names::c_ManifestSettings;
    std::optional<std::string> value;
    if (!SameJson(valueJson, field.defaultJson)) {
        value = valueJson;
    }
    return Update(EngineKeyFullPath(id), name, value.has_value(),
                  [&](const RegistryKey &key) {
                      std::string json = WithManifestSetting(
                          Narrow(key.ReadString(name).value_or(L"")),
                          field.key, value);
                      return json == "{}"
                                 ? key.DeleteValue(name)
                                 : key.WriteString(name, Widen(json));
                  });
}

std::optional<uint64_t> WriteReloadRequest(const std::wstring &id) {
    // The root first, without the volatile flag, which would otherwise make
    // it volatile too.
    LSTATUS status = ERROR_SUCCESS;
    RegistryKey root = RegistryKey::Create(
        HKEY_CURRENT_USER, Names::c_RootPath, KEY_CREATE_SUB_KEY, &status);
    RegistryKey requests =
        root ? RegistryKey::Create(root.Get(), Names::c_RequestsPath,
                                   c_WriteAccess, &status,
                                   REG_OPTION_VOLATILE)
             : RegistryKey();
    uint64_t value = 0;
    if (requests) {
        value = requests.ReadQword(id.c_str()).value_or(0) + 1;
        status = value < Names::c_RequestLimit
                     ? requests.WriteQword(id.c_str(), value)
                     : ERROR_ARITHMETIC_OVERFLOW;
    }
    if (status != ERROR_SUCCESS) {
        MACISHTYPE_ERROR() << "settings: cannot request a reload of "
                           << Narrow(id) << ", error " << status;
        return std::nullopt;
    }
    return value;
}

} // namespace MacishType::Windows
