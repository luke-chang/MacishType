#include "PreferredLanguages.h"

#include <windows.h>

#include "../../Common/StringConvert.h"

namespace MacishType::Windows {

std::vector<std::string> PreferredLanguages() {
    constexpr DWORD flags = MUI_LANGUAGE_NAME | MUI_MERGE_SYSTEM_FALLBACK |
                            MUI_MERGE_USER_FALLBACK;
    ULONG count = 0;
    ULONG size = 0;
    if (!GetThreadPreferredUILanguages(flags, &count, nullptr, &size) ||
        size == 0) {
        return {};
    }
    std::wstring buffer(size, L'\0');
    if (!GetThreadPreferredUILanguages(flags, &count, buffer.data(),
                                       &size)) {
        return {};
    }
    std::vector<std::string> languages;
    for (const std::wstring &language : SplitNulList(buffer)) {
        languages.push_back(Narrow(language));
    }
    return languages;
}

} // namespace MacishType::Windows
