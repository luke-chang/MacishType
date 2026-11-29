#include "KeyboardList.h"

#include <objbase.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>

#include "../Common/RegistryKey.h"
#include "../Common/TipProfile.h"
#include "UserRecord.h"

namespace MacishType::Windows {

namespace {

// One key per language, each value named for a keyboard of that language:
// "0404:{CLSID}{profile}" for a text service. This is the list Settings
// shows; the system's own enumeration also returns entries that are in no
// list. The default input method override is a value of the key itself.
constexpr wchar_t c_UserProfileKey[] =
    L"Control Panel\\International\\User Profile";
constexpr wchar_t c_InputMethodOverride[] = L"InputMethodOverride";

// The override SetDefault replaced, for RestoreDefault to put back.
// make.ps1's install and uninstall write and read the same record.
constexpr wchar_t c_DefaultRecord[] = L"inputMethodOverride";
// The override when a removal began, while it named the text service.
constexpr wchar_t c_RemovalDefaultRecord[] =
    L"inputMethodOverrideAtRemoval";

// input.dll and bcp47langs.dll have no import libraries.
using InstallLayoutOrTipFunction = BOOL(WINAPI *)(LPCWSTR profile, DWORD flags);
using SetDefaultLayoutOrTipFunction = BOOL(WINAPI *)(LPCWSTR profile,
                                                     DWORD flags);
// What Set-WinDefaultInputMethodOverride calls; null clears the override.
using SetInputMethodOverrideFunction = HRESULT(WINAPI *)(LPCWSTR profile);
constexpr DWORD c_InstallUninstall = 0x00000001; // ILOT_UNINSTALL

class SystemLibrary {
public:
    explicit SystemLibrary(const wchar_t *name)
        : _module(LoadLibraryExW(name, nullptr,
                                 LOAD_LIBRARY_SEARCH_SYSTEM32)) {}
    ~SystemLibrary() {
        if (_module != nullptr) {
            FreeLibrary(_module);
        }
    }
    SystemLibrary(const SystemLibrary &) = delete;
    SystemLibrary &operator=(const SystemLibrary &) = delete;

    template <typename Function> Function Get(const char *name) const {
        return _module == nullptr ? nullptr
                                  : reinterpret_cast<Function>(
                                        GetProcAddress(_module, name));
    }

private:
    HMODULE _module;
};

std::wstring GuidText(REFGUID guid) {
    wchar_t text[40] = L"";
    StringFromGUID2(guid, text, ARRAYSIZE(text));
    return text;
}

// "0404:{CLSID}{profile}", as the list names the text service.
std::wstring OurProfile() {
    wchar_t language[8] = L"";
    swprintf_s(language, L"%04X:", c_ProfileLangId);
    return language + GuidText(c_TipClsid) + GuidText(c_ProfileGuid);
}

std::wstring UpperCase(std::wstring text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](wchar_t unit) { return std::towupper(unit); });
    return text;
}

bool NamesUs(const std::wstring &text) {
    return UpperCase(text).find(UpperCase(GuidText(c_TipClsid))) !=
           std::wstring::npos;
}

std::vector<std::wstring> ValueNames(const RegistryKey &key) {
    std::vector<std::wstring> names;
    std::wstring name(RegistryKey::c_MaxValueNameLength + 1, L'\0');
    for (DWORD index = 0;; ++index) {
        DWORD length = static_cast<DWORD>(name.size());
        if (RegEnumValueW(key.Get(), index, name.data(), &length, nullptr,
                          nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
            return names;
        }
        names.emplace_back(name.data(), length);
    }
}

// Whether a value under a language's key names a keyboard: "0404:..."
// rather than one of the key's other values.
bool IsKeyboardName(const std::wstring &name) {
    return name.size() > 5 && name[4] == L':' &&
           std::all_of(name.begin(), name.begin() + 4,
                       [](wchar_t unit) { return std::iswxdigit(unit); });
}

// The keyboard of `language` with the lowest order, leaving ours out. Empty
// when there is none.
std::wstring FirstKeyboardOf(const RegistryKey &profile,
                             const std::wstring &language) {
    const RegistryKey keyboards =
        RegistryKey::Open(profile.Get(), language.c_str(), KEY_QUERY_VALUE);
    if (!keyboards) {
        return {};
    }
    std::wstring first;
    DWORD firstOrder = MAXDWORD;
    std::wstring name(RegistryKey::c_MaxValueNameLength + 1, L'\0');
    for (DWORD index = 0;; ++index) {
        DWORD length = static_cast<DWORD>(name.size());
        DWORD type = REG_NONE;
        DWORD order = 0;
        DWORD size = sizeof(order);
        const LSTATUS status = RegEnumValueW(
            keyboards.Get(), index, name.data(), &length, nullptr, &type,
            reinterpret_cast<BYTE *>(&order), &size);
        if (status == ERROR_MORE_DATA) {
            continue;
        }
        if (status != ERROR_SUCCESS) {
            break;
        }
        const std::wstring keyboard(name.data(), length);
        if (type == REG_DWORD && IsKeyboardName(keyboard) &&
            order < firstOrder && !NamesUs(keyboard)) {
            first = keyboard;
            firstOrder = order;
        }
    }
    return first;
}

// The first keyboard of the first language in the list that has one besides
// ours. Empty when there is none.
std::wstring FirstKeyboard(const RegistryKey &profile) {
    const std::optional<std::vector<std::wstring>> languages =
        profile ? profile.ReadMultiString(L"Languages") : std::nullopt;
    if (!languages) {
        return {};
    }
    for (const std::wstring &language : *languages) {
        std::wstring first = FirstKeyboardOf(profile, language);
        if (!first.empty()) {
            return first;
        }
    }
    return {};
}

// Whether every call succeeded.
bool InstallEach(const InstallSession &session,
                 const std::vector<std::wstring> &profiles, DWORD flags,
                 const wchar_t *done, const wchar_t *failed) {
    const SystemLibrary input(L"input.dll");
    const auto install =
        input.Get<InstallLayoutOrTipFunction>("InstallLayoutOrTip");
    if (install == nullptr) {
        session.Log(L"could not reach InstallLayoutOrTip: " +
                    ErrorText(GetLastError()));
        return false;
    }
    bool all = true;
    for (const std::wstring &profile : profiles) {
        const bool succeeded = install(profile.c_str(), flags) != FALSE;
        all = all && succeeded;
        session.Log((succeeded ? done : failed) + profile);
    }
    return all;
}

RegistryKey UserProfile() {
    const RegistryKey user = CurrentUserHive(KEY_READ);
    return user ? RegistryKey::Open(user.Get(), c_UserProfileKey, KEY_READ)
                : RegistryKey();
}

// Empty when there is none.
std::wstring OverrideOf(const RegistryKey &profile) {
    return profile ? profile.ReadString(c_InputMethodOverride).value_or(L"")
                   : std::wstring();
}

// What Set-WinDefaultInputMethodOverride does: sets the override, or clears
// it when `profile` is empty, then makes `keyboard` the default keyboard.
// Whether the override took.
bool SetOverride(const InstallSession &session, const std::wstring &profile,
                 const std::wstring &keyboard) {
    const SystemLibrary languages(L"bcp47langs.dll");
    const auto setOverride = languages.Get<SetInputMethodOverrideFunction>(
        "SetInputMethodOverride");
    const HRESULT hr =
        setOverride == nullptr
            ? E_NOTIMPL
            : setOverride(profile.empty() ? nullptr : profile.c_str());
    if (FAILED(hr)) {
        session.Log(L"could not set the default input method override: " +
                    HresultText(hr));
        return false;
    }
    session.Log(profile.empty()
                    ? std::wstring(L"cleared the default input method override")
                    : L"set the default input method override: " + profile);
    if (keyboard.empty()) {
        return true;
    }
    const SystemLibrary input(L"input.dll");
    const auto setDefault =
        input.Get<SetDefaultLayoutOrTipFunction>("SetDefaultLayoutOrTip");
    session.Log((setDefault != nullptr && setDefault(keyboard.c_str(), 0)
                     ? L"made the default keyboard: "
                     : L"could not make the default keyboard: ") +
                keyboard);
    return true;
}

} // namespace

std::vector<std::wstring> ListedEntries() {
    std::vector<std::wstring> listed;
    const RegistryKey user = CurrentUserHive(KEY_READ);
    const RegistryKey profile =
        user ? RegistryKey::Open(user.Get(), c_UserProfileKey, KEY_READ)
             : RegistryKey();
    if (!profile) {
        return listed;
    }
    for (const std::wstring &language : profile.SubkeyNames()) {
        const RegistryKey keyboards =
            RegistryKey::Open(profile.Get(), language.c_str(), KEY_QUERY_VALUE);
        if (!keyboards) {
            continue;
        }
        for (std::wstring &name : ValueNames(keyboards)) {
            if (NamesUs(name)) {
                listed.push_back(std::move(name));
            }
        }
    }
    return listed;
}

void EnableListed(const InstallSession &session) {
    const std::vector<std::wstring> listed = ListedEntries();
    if (!listed.empty()) {
        InstallEach(session, listed, 0, L"enabled in the keyboard list: ",
                    L"could not enable in the keyboard list: ");
    }
}

bool AddToList(const InstallSession &session) {
    return InstallEach(session, {OurProfile()}, 0,
                       L"added to the keyboard list: ",
                       L"could not add to the keyboard list: ");
}

void RemoveEntries(const InstallSession &session,
                   const std::vector<std::wstring> &entries) {
    InstallEach(session, entries, c_InstallUninstall,
                L"taken off the keyboard list: ",
                L"could not take off the keyboard list: ");
}

void AddBack(const InstallSession &session,
             const std::vector<std::wstring> &profiles) {
    InstallEach(session, profiles, 0, L"put back in the keyboard list: ",
                L"could not put back in the keyboard list: ");
}

bool CanSetDefault() {
    const SystemLibrary languages(L"bcp47langs.dll");
    return languages.Get<SetInputMethodOverrideFunction>(
               "SetInputMethodOverride") != nullptr;
}

void SetDefault(const InstallSession &session) {
    // The override it replaces is recorded before anything changes. One
    // naming the text service already came from an earlier installation,
    // whose record holds the user's own.
    const std::wstring earlier = OverrideOf(UserProfile());
    if (!NamesUs(earlier)) {
        if (earlier.empty()) {
            DeleteRecord(c_DefaultRecord);
        } else if (!WriteRecord(c_DefaultRecord, {earlier})) {
            session.Log(L"left the default input method alone: could not "
                        L"record the one it replaces");
            return;
        }
    }
    const std::wstring ours = OurProfile();
    SetOverride(session, ours, ours);
}

bool RecordDefaultForRemoval() {
    const std::wstring current = OverrideOf(UserProfile());
    if (NamesUs(current)) {
        return WriteRecord(c_RemovalDefaultRecord, {current});
    }
    DeleteRecord(c_RemovalDefaultRecord);
    return true;
}

void PutBackDefaultAfterRemoval(const InstallSession &session) {
    const std::vector<std::wstring> record =
        ReadRecord(c_RemovalDefaultRecord);
    if (!record.empty() && OverrideOf(UserProfile()).empty()) {
        SetOverride(session, record.front(), record.front());
    }
    DeleteRecord(c_RemovalDefaultRecord);
}

void RestoreDefault(const InstallSession &session) {
    const std::vector<std::wstring> replaced = ReadRecord(c_DefaultRecord);
    const RegistryKey profile = UserProfile();
    // Taking the text service off the list may have cleared the override
    // since the removal began.
    if (!ReadRecord(c_RemovalDefaultRecord).empty() ||
        NamesUs(OverrideOf(profile))) {
        // As the cmdlet clearing the override leaves it, without one to put
        // back. What fails stays recorded, for a later removal.
        const bool done =
            replaced.empty()
                ? SetOverride(session, L"", FirstKeyboard(profile))
                : SetOverride(session, replaced.front(), replaced.front());
        if (!done) {
            return;
        }
    }
    DeleteRecord(c_DefaultRecord);
    DeleteRecord(c_RemovalDefaultRecord);
}

} // namespace MacishType::Windows
