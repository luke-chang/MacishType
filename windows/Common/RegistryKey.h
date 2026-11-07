#pragma once

#include <windows.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "StringConvert.h"

namespace MacishType::Windows {

// Owns an open registry key. Reads are typed and strict: a value of any
// other type reads as absent, so callers treat it like a missing value.
class RegistryKey {
public:
    static constexpr size_t c_MaxKeyNameLength = 255;
    static constexpr size_t c_MaxValueNameLength = 16383;

    RegistryKey() = default;
    explicit RegistryKey(HKEY key) : _key(key) {}
    ~RegistryKey() { Reset(); }
    RegistryKey(RegistryKey &&other) noexcept
        : _key(std::exchange(other._key, nullptr)) {}
    RegistryKey &operator=(RegistryKey &&other) noexcept {
        if (this != &other) {
            Reset();
            _key = std::exchange(other._key, nullptr);
        }
        return *this;
    }
    RegistryKey(const RegistryKey &) = delete;
    RegistryKey &operator=(const RegistryKey &) = delete;

    static RegistryKey Open(HKEY parent, const wchar_t *path, REGSAM access,
                            LSTATUS *status = nullptr) {
        HKEY key = nullptr;
        LSTATUS result = RegOpenKeyExW(parent, path, 0, access, &key);
        if (status != nullptr) {
            *status = result;
        }
        return RegistryKey(result == ERROR_SUCCESS ? key : nullptr);
    }

    // Opens the key, creating it and any missing parents. Every key the
    // call creates takes `options`, REG_OPTION_VOLATILE making them all
    // volatile.
    static RegistryKey Create(HKEY parent, const wchar_t *path, REGSAM access,
                              LSTATUS *status = nullptr,
                              DWORD options = REG_OPTION_NON_VOLATILE) {
        HKEY key = nullptr;
        LSTATUS result = RegCreateKeyExW(parent, path, 0, nullptr, options,
                                         access, nullptr, &key, nullptr);
        if (status != nullptr) {
            *status = result;
        }
        return RegistryKey(result == ERROR_SUCCESS ? key : nullptr);
    }

    HKEY Get() const { return _key; }
    explicit operator bool() const { return _key != nullptr; }

    // Whether the value exists at all, whatever its type.
    bool HasValue(const wchar_t *name) const {
        return RegGetValueW(_key, nullptr, name, RRF_RT_ANY, nullptr, nullptr,
                            nullptr) == ERROR_SUCCESS;
    }

    std::optional<DWORD> ReadDword(const wchar_t *name) const {
        DWORD value = 0;
        DWORD size = sizeof(value);
        if (RegGetValueW(_key, nullptr, name, RRF_RT_REG_DWORD, nullptr,
                         &value, &size) != ERROR_SUCCESS) {
            return std::nullopt;
        }
        return value;
    }

    std::optional<uint64_t> ReadQword(const wchar_t *name) const {
        uint64_t value = 0;
        DWORD size = sizeof(value);
        if (RegGetValueW(_key, nullptr, name, RRF_RT_REG_QWORD, nullptr,
                         &value, &size) != ERROR_SUCCESS) {
            return std::nullopt;
        }
        return value;
    }

    // A REG_SZ only: a REG_EXPAND_SZ reads as absent, not expanded.
    std::optional<std::wstring> ReadString(const wchar_t *name) const {
        std::optional<std::wstring> data =
            ReadText(name, RRF_RT_REG_SZ | RRF_NOEXPAND);
        if (size_t end = data ? data->find(L'\0') : std::wstring::npos;
            end != std::wstring::npos) {
            data->resize(end);
        }
        return data;
    }

    std::optional<std::vector<std::wstring>>
    ReadMultiString(const wchar_t *name) const {
        std::optional<std::wstring> data = ReadText(name, RRF_RT_REG_MULTI_SZ);
        if (!data) {
            return std::nullopt;
        }
        return SplitNulList(*data);
    }

    std::vector<std::wstring> SubkeyNames() const {
        std::vector<std::wstring> names;
        for (DWORD index = 0;; ++index) {
            wchar_t name[c_MaxKeyNameLength + 1];
            DWORD length = ARRAYSIZE(name);
            if (RegEnumKeyExW(_key, index, name, &length, nullptr, nullptr,
                              nullptr, nullptr) != ERROR_SUCCESS) {
                break;
            }
            names.emplace_back(name, length);
        }
        return names;
    }

    // Every REG_QWORD value, by name, each read with its listing; nullopt
    // when the listing fails partway, with `status` saying why.
    std::optional<std::map<std::wstring, uint64_t>>
    QwordValues(LSTATUS *status = nullptr) const {
        std::map<std::wstring, uint64_t> values;
        std::wstring name(c_MaxValueNameLength + 1, L'\0');
        for (DWORD index = 0;; ++index) {
            DWORD length = static_cast<DWORD>(name.size());
            DWORD type = REG_NONE;
            uint64_t data = 0;
            DWORD size = sizeof(data);
            LSTATUS result =
                RegEnumValueW(_key, index, name.data(), &length, nullptr,
                              &type, reinterpret_cast<BYTE *>(&data), &size);
            if (result == ERROR_NO_MORE_ITEMS) {
                return values;
            }
            // Data longer than a QWORD's: some other value.
            if (result == ERROR_MORE_DATA) {
                continue;
            }
            if (result != ERROR_SUCCESS) {
                if (status != nullptr) {
                    *status = result;
                }
                return std::nullopt;
            }
            if (type == REG_QWORD && size == sizeof(data)) {
                values.emplace(std::wstring(name.data(), length), data);
            }
        }
    }

    LSTATUS WriteString(const wchar_t *name, const std::wstring &value) const {
        return RegSetValueExW(
            _key, name, 0, REG_SZ, reinterpret_cast<const BYTE *>(value.c_str()),
            static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    }

    LSTATUS WriteDword(const wchar_t *name, DWORD value) const {
        return RegSetValueExW(_key, name, 0, REG_DWORD,
                              reinterpret_cast<const BYTE *>(&value),
                              sizeof(value));
    }

    LSTATUS WriteQword(const wchar_t *name, uint64_t value) const {
        return RegSetValueExW(_key, name, 0, REG_QWORD,
                              reinterpret_cast<const BYTE *>(&value),
                              sizeof(value));
    }

    // Each string NUL-terminated, the list ended by one more NUL.
    LSTATUS WriteMultiString(const wchar_t *name,
                             const std::vector<std::wstring> &values) const {
        std::wstring data;
        for (const std::wstring &value : values) {
            data += value;
            data += L'\0';
        }
        data += L'\0';
        return RegSetValueExW(_key, name, 0, REG_MULTI_SZ,
                              reinterpret_cast<const BYTE *>(data.c_str()),
                              static_cast<DWORD>(data.size() * sizeof(wchar_t)));
    }

    // Success when the value is already gone.
    LSTATUS DeleteValue(const wchar_t *name) const {
        LSTATUS status = RegDeleteValueW(_key, name);
        return status == ERROR_FILE_NOT_FOUND ? ERROR_SUCCESS : status;
    }

    // Deletes `subkey` and everything under it; this key needs DELETE,
    // KEY_ENUMERATE_SUB_KEYS and KEY_QUERY_VALUE. ERROR_FILE_NOT_FOUND when
    // there is no such key, which tells a caller nothing was deleted.
    LSTATUS DeleteTree(const wchar_t *subkey) const {
        return RegDeleteTreeW(_key, subkey);
    }

private:
    // The value's data in UTF-16 units, its terminating NULs included.
    std::optional<std::wstring> ReadText(const wchar_t *name,
                                         DWORD flags) const {
        DWORD size = 0;
        if (RegGetValueW(_key, nullptr, name, flags, nullptr, nullptr,
                         &size) != ERROR_SUCCESS) {
            return std::nullopt;
        }
        std::wstring buffer;
        LSTATUS status = ERROR_SUCCESS;
        // A write between the size query and the read can grow the value;
        // the read then reports the size it needs.
        do {
            buffer.resize((size + sizeof(wchar_t) - 1) / sizeof(wchar_t));
            size = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
            status = RegGetValueW(_key, nullptr, name, flags, nullptr,
                                  buffer.data(), &size);
        } while (status == ERROR_MORE_DATA);
        if (status != ERROR_SUCCESS) {
            return std::nullopt;
        }
        buffer.resize(size / sizeof(wchar_t));
        return buffer;
    }

    void Reset() {
        if (_key != nullptr) {
            RegCloseKey(_key);
            _key = nullptr;
        }
    }

    HKEY _key = nullptr;
};

} // namespace MacishType::Windows
