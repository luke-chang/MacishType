#pragma once

#include <windows.h>

#include <functional>
#include <optional>
#include <string>

#include "RegistryKey.h"

// The checks a stored setting goes through, whoever reads it: a value that
// is there but unusable reads as absent, and the reader may hear why.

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

} // namespace MacishType::Windows
