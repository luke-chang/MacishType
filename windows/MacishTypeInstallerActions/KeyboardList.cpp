#include "KeyboardList.h"

#include <objbase.h>

#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

#include "../Common/RegistryKey.h"
#include "../Common/TipProfile.h"

namespace MacishType::Windows {

namespace {

// One key per language, each value named for a keyboard of that language:
// "0404:{CLSID}{profile}" for a text service. This is the list Settings
// shows; the system's own enumeration also returns entries that are in no
// list.
constexpr wchar_t c_UserProfileKey[] =
    L"Control Panel\\International\\User Profile";

using InstallLayoutOrTipFunction = BOOL(WINAPI *)(LPCWSTR profile, DWORD flags);

std::wstring UpperCase(std::wstring text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](wchar_t unit) { return std::towupper(unit); });
    return text;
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

// Every entry of this text service in the list of the user this thread
// runs as.
std::vector<std::wstring> ListedProfiles() {
    std::vector<std::wstring> listed;
    HKEY userRoot = nullptr;
    if (RegOpenCurrentUser(KEY_READ, &userRoot) != ERROR_SUCCESS) {
        return listed;
    }
    const RegistryKey user(userRoot);
    const RegistryKey profile =
        RegistryKey::Open(user.Get(), c_UserProfileKey, KEY_READ);
    if (!profile) {
        return listed;
    }
    wchar_t clsid[40] = L"";
    StringFromGUID2(c_TipClsid, clsid, ARRAYSIZE(clsid));
    const std::wstring ours = UpperCase(clsid);
    for (const std::wstring &language : profile.SubkeyNames()) {
        const RegistryKey keyboards =
            RegistryKey::Open(profile.Get(), language.c_str(), KEY_QUERY_VALUE);
        if (!keyboards) {
            continue;
        }
        for (std::wstring &name : ValueNames(keyboards)) {
            if (UpperCase(name).find(ours) != std::wstring::npos) {
                listed.push_back(std::move(name));
            }
        }
    }
    return listed;
}

} // namespace

void EnableListed(const InstallSession &session) {
    const std::vector<std::wstring> listed = ListedProfiles();
    if (listed.empty()) {
        return;
    }
    // input.dll has no import library.
    HMODULE input =
        LoadLibraryExW(L"input.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    auto install = input == nullptr
                       ? nullptr
                       : reinterpret_cast<InstallLayoutOrTipFunction>(
                             GetProcAddress(input, "InstallLayoutOrTip"));
    if (install == nullptr) {
        session.Log(L"could not reach InstallLayoutOrTip: " +
                    ErrorText(GetLastError()));
    } else {
        for (const std::wstring &profile : listed) {
            session.Log((install(profile.c_str(), 0)
                             ? L"enabled in the keyboard list: "
                             : L"could not enable in the keyboard list: ") +
                        profile);
        }
    }
    if (input != nullptr) {
        FreeLibrary(input);
    }
}

} // namespace MacishType::Windows
