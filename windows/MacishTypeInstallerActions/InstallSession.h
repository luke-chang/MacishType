#pragma once

#include <windows.h>

#include <msi.h>
#include <msiquery.h>

#include <cwchar>
#include <string>
#include <string_view>
#include <vector>

#include "../Common/StringConvert.h"

namespace MacishType::Windows {

// What a custom action is handed. An action that runs from the installation
// script sees no property but CustomActionData, which carries its fields
// separated by '|', a character no path holds.
class InstallSession {
public:
    explicit InstallSession(MSIHANDLE install) : _install(install) {}

    // One line in the installer's own log.
    void Log(std::wstring_view message) const;

    std::wstring Property(const wchar_t *name) const;
    void SetProperty(const wchar_t *name, const std::wstring &value) const;

    std::vector<std::wstring> ActionData() const;
    // A property's fields, separated as CustomActionData's are.
    std::vector<std::wstring> PropertyFields(const wchar_t *name) const;

    // Has the installation end with a restart: Windows Installer asks for
    // one, makes it when there is no user interface, and reports it as
    // pending (3010) when REBOOT holds it back.
    bool RequestRestart() const;

private:
    MSIHANDLE _install;
};

// A choice's property, or its field in CustomActionData: chosen when it
// holds anything but "0".
inline bool Chosen(std::wstring_view value) {
    return !value.empty() && value != L"0";
}

inline std::wstring HresultText(HRESULT result) {
    wchar_t text[16] = L"";
    swprintf_s(text, L"0x%08lX", static_cast<unsigned long>(result));
    return text;
}

} // namespace MacishType::Windows
