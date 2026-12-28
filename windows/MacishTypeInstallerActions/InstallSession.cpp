#include "InstallSession.h"

namespace MacishType::Windows {

void InstallSession::Log(std::wstring_view message) const {
    // The text goes in as a field, so nothing in it is read as a format.
    PMSIHANDLE record = MsiCreateRecord(1);
    MsiRecordSetStringW(record, 0, L"MacishType: [1]");
    MsiRecordSetStringW(record, 1, std::wstring(message).c_str());
    MsiProcessMessage(_install, INSTALLMESSAGE_INFO, record);
}

std::wstring InstallSession::Property(const wchar_t *name) const {
    wchar_t none[1] = L"";
    DWORD length = 0;
    if (MsiGetPropertyW(_install, name, none, &length) != ERROR_MORE_DATA) {
        return {};
    }
    std::wstring value(length + 1, L'\0');
    length = static_cast<DWORD>(value.size());
    if (MsiGetPropertyW(_install, name, value.data(), &length) !=
        ERROR_SUCCESS) {
        return {};
    }
    value.resize(length);
    return value;
}

void InstallSession::SetProperty(const wchar_t *name,
                                 const std::wstring &value) const {
    MsiSetPropertyW(_install, name, value.c_str());
}

bool InstallSession::RequestRestart() const {
    return MsiSetMode(_install, MSIRUNMODE_REBOOTATEND, TRUE) == ERROR_SUCCESS;
}

std::vector<std::wstring> InstallSession::ActionData() const {
    return PropertyFields(L"CustomActionData");
}

std::vector<std::wstring>
InstallSession::PropertyFields(const wchar_t *name) const {
    const std::wstring data = Property(name);
    std::vector<std::wstring> fields;
    size_t start = 0;
    while (true) {
        size_t end = data.find(L'|', start);
        if (end == std::wstring::npos) {
            fields.push_back(data.substr(start));
            return fields;
        }
        fields.push_back(data.substr(start, end - start));
        start = end + 1;
    }
}

} // namespace MacishType::Windows
