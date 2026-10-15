#pragma once

#include <windows.h>

#include <optional>
#include <utility>

namespace MacishType::Windows {

// Owns an open registry key. Reads are typed and strict: a value of any
// other type reads as absent, so callers treat it like a missing value.
class RegistryKey {
public:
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

    // Opens the key, creating it and any missing parents.
    static RegistryKey Create(HKEY parent, const wchar_t *path, REGSAM access,
                              LSTATUS *status = nullptr) {
        HKEY key = nullptr;
        LSTATUS result =
            RegCreateKeyExW(parent, path, 0, nullptr, REG_OPTION_NON_VOLATILE,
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

private:
    void Reset() {
        if (_key != nullptr) {
            RegCloseKey(_key);
            _key = nullptr;
        }
    }

    HKEY _key = nullptr;
};

} // namespace MacishType::Windows
