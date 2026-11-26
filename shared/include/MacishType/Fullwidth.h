#pragma once

#include <optional>
#include <string>

#include "MacishType/WebKeyEvent.h"

namespace MacishType {

// The full-width form of the character a key types, as UTF-8: U+0021…U+007E
// shift by 0xFEE0 and space becomes U+3000 (IDEOGRAPHIC SPACE). Keys held
// with Ctrl, Alt, or Meta are shortcuts and have none, as does any key whose
// `key` is not a single printable ASCII character. Shift is no exception:
// `key` already carries the shifted character.
inline std::optional<std::string> fullwidthTextFor(const WebKeyEvent &event) {
    if (event.ctrlKey || event.altKey || event.metaKey ||
        event.key.size() != 1) {
        return std::nullopt;
    }
    const auto ascii = static_cast<unsigned char>(event.key.front());
    if (ascii < 0x20 || ascii > 0x7E) {
        return std::nullopt;
    }
    const char32_t codePoint =
        ascii == 0x20 ? U'　' : static_cast<char32_t>(ascii + 0xFEE0);
    // Every result lies in U+3000…U+FF5E, so it is always three bytes.
    return std::string{
        static_cast<char>(0xE0 | (codePoint >> 12)),
        static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)),
        static_cast<char>(0x80 | (codePoint & 0x3F)),
    };
}

} // namespace MacishType
