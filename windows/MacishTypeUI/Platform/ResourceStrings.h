#pragma once

#include <windows.h>

#include <string>
#include <string_view>

namespace MacishType::Windows {

// A string from the executable's string tables, of any length; empty when
// it has none. LoadStringW picks the table's language from the thread's
// preferred UI languages, then the user's.
inline std::wstring LoadResourceString(unsigned int id) {
    const wchar_t *text = nullptr;
    int length = LoadStringW(GetModuleHandleW(nullptr), id,
                             reinterpret_cast<LPWSTR>(&text), 0);
    if (length <= 0 || text == nullptr) {
        return {};
    }
    return std::wstring(text, static_cast<size_t>(length));
}

// `format` with its "%1" replaced by `argument`. `at`, when given, receives
// where the argument starts, or npos when the format has no "%1".
inline std::wstring FormatString(std::wstring_view format,
                                 std::wstring_view argument,
                                 size_t *at = nullptr) {
    std::wstring text(format);
    size_t position = text.find(L"%1");
    if (position != std::wstring::npos) {
        text.replace(position, 2, argument);
    }
    if (at != nullptr) {
        *at = position;
    }
    return text;
}

} // namespace MacishType::Windows
