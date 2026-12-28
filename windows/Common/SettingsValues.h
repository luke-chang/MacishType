#pragma once

#include <windows.h>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "RegistryKey.h"
#include "StringConvert.h"

// The checks a stored setting goes through, whoever reads it: a value that
// is there but unusable reads as absent, and the reader may hear why. And
// the write of one kept only while it differs from its default.

namespace MacishType::Windows {

// Told of each value read as its default although present: its name, and
// what is wrong with it (", not a REG_SZ", " = 20000").
using IgnoredSetting =
    std::function<void(const wchar_t *name, const std::string &problem)>;

// A REG_DWORD from `min` to `max`; nullopt for anything else.
inline std::optional<DWORD> ReadDwordInRange(const RegistryKey &key,
                                             const wchar_t *name, DWORD min,
                                             DWORD max,
                                             const IgnoredSetting &ignored) {
    std::optional<DWORD> value = key.ReadDword(name);
    if (value && *value >= min && *value <= max) {
        return value;
    }
    if (value && ignored) {
        ignored(name, " = " + std::to_string(*value));
    } else if (ignored && key.HasValue(name)) {
        ignored(name, ", not a REG_DWORD");
    }
    return std::nullopt;
}

// A REG_DWORD of 0 or 1; nullopt for anything else.
inline std::optional<bool> ReadBool(const RegistryKey &key,
                                    const wchar_t *name,
                                    const IgnoredSetting &ignored) {
    std::optional<DWORD> value = ReadDwordInRange(key, name, 0, 1, ignored);
    return value ? std::optional<bool>(*value == 1) : std::nullopt;
}

// Writes REG_DWORD `name` in the key at `path` under `root`, deleting it when
// it is the default, which makes no key just to hold nothing.
inline LSTATUS WriteDwordUnlessDefault(HKEY root, const std::wstring &path,
                                       const wchar_t *name, DWORD value,
                                       DWORD defaultValue) {
    LSTATUS status = ERROR_SUCCESS;
    if (value != defaultValue) {
        RegistryKey key =
            RegistryKey::Create(root, path.c_str(), KEY_SET_VALUE, &status);
        return key ? key.WriteDword(name, value) : status;
    }
    RegistryKey key =
        RegistryKey::Open(root, path.c_str(), KEY_SET_VALUE, &status);
    if (key) {
        return key.DeleteValue(name);
    }
    return status == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : status;
}

// A REG_SZ; nullopt for anything else.
inline std::optional<std::wstring>
ReadStringValue(const RegistryKey &key, const wchar_t *name,
                const IgnoredSetting &ignored) {
    std::optional<std::wstring> value = key.ReadString(name);
    if (!value && ignored && key.HasValue(name)) {
        ignored(name, ", not a REG_SZ");
    }
    return value;
}

// A choice of a setting stored as a REG_SZ, and how the registry spells it.
template <typename Choice>
using NamedChoice = std::pair<Choice, std::wstring_view>;

template <typename Choice, size_t Count>
constexpr std::wstring_view
ChoiceName(const NamedChoice<Choice> (&names)[Count], Choice choice) {
    for (const auto &[candidate, name] : names) {
        if (candidate == choice) {
            return name;
        }
    }
    return {};
}

// nullopt for a spelling that names no choice; names match exactly.
template <typename Choice, size_t Count>
constexpr std::optional<Choice>
ParseChoice(const NamedChoice<Choice> (&names)[Count],
            std::wstring_view stored) {
    for (const auto &[choice, name] : names) {
        if (stored == name) {
            return choice;
        }
    }
    return std::nullopt;
}

// A REG_SZ spelling one of `names`; nullopt for anything else.
template <typename Choice, size_t Count>
std::optional<Choice> ReadChoice(const RegistryKey &key, const wchar_t *name,
                                 const NamedChoice<Choice> (&names)[Count],
                                 const IgnoredSetting &ignored) {
    std::optional<std::wstring> stored = ReadStringValue(key, name, ignored);
    if (!stored) {
        return std::nullopt;
    }
    std::optional<Choice> choice = ParseChoice(names, *stored);
    if (!choice && ignored) {
        ignored(name, " = " + Narrow(*stored));
    }
    return choice;
}

} // namespace MacishType::Windows
