#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

// UTF-8 <-> UTF-16: the pipe speaks UTF-8, Win32 speaks wide.

namespace MacishType::Windows {

inline std::wstring Widen(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    int units = MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                                    static_cast<int>(utf8.size()), nullptr, 0);
    if (units <= 0) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(units), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                        static_cast<int>(utf8.size()), wide.data(), units);
    return wide;
}

// As Widen, for text shown on one line: each line break becomes a space.
inline std::wstring WidenLine(std::string_view utf8) {
    std::wstring line = Widen(utf8);
    size_t end = 0;
    for (size_t i = 0; i < line.size(); i++) {
        wchar_t unit = line[i];
        if (unit == L'\r' && line[i + 1] == L'\n') {
            continue;
        }
        bool breaks = (unit >= L'\n' && unit <= L'\r') || unit == L'\x85' ||
                      unit == L'\x2028' || unit == L'\x2029';
        line[end++] = breaks ? L' ' : unit;
    }
    line.resize(end);
    return line;
}

inline std::string Narrow(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                                    static_cast<int>(wide.size()), nullptr, 0,
                                    nullptr, nullptr);
    if (bytes <= 0) {
        return {};
    }
    std::string utf8(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(),
                        static_cast<int>(wide.size()), utf8.data(), bytes,
                        nullptr, nullptr);
    return utf8;
}

// The strings of a NUL-separated list an empty string ends: REG_MULTI_SZ,
// and the MUI language lists.
inline std::vector<std::wstring> SplitNulList(std::wstring_view list) {
    std::vector<std::wstring> strings;
    while (!list.empty() && list.front() != L'\0') {
        size_t end = list.find(L'\0');
        strings.emplace_back(list.substr(0, end));
        if (end == std::wstring_view::npos) {
            break;
        }
        list.remove_prefix(end + 1);
    }
    return strings;
}

// Ordinal comparison without regard to case, the way NTFS and the registry
// compare names.
inline bool SameIgnoringCase(std::wstring_view first,
                             std::wstring_view second) {
    return CompareStringOrdinal(first.data(), static_cast<int>(first.size()),
                                second.data(), static_cast<int>(second.size()),
                                TRUE) == CSTR_EQUAL;
}

// Orders names as SameIgnoringCase matches them, for map keys.
struct LessIgnoringCase {
    bool operator()(std::wstring_view first, std::wstring_view second) const {
        return CompareStringOrdinal(
                   first.data(), static_cast<int>(first.size()), second.data(),
                   static_cast<int>(second.size()), TRUE) == CSTR_LESS_THAN;
    }
};

// A Win32 error code as the logs show it.
inline std::wstring ErrorText(DWORD error) {
    return L"error " + std::to_wstring(error);
}

} // namespace MacishType::Windows
