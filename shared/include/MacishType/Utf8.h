#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace MacishType {

// Strict WHATWG UTF-8 validation: rejects overlongs, surrogates, and
// anything past U+10FFFF, and scans embedded NULs like any other byte.
bool isStrictUtf8(const uint8_t *data, size_t size);

inline bool isStrictUtf8(std::string_view text) {
    return isStrictUtf8(reinterpret_cast<const uint8_t *>(text.data()),
                        text.size());
}

// 3 when the input starts with a UTF-8 BOM, otherwise 0.
inline size_t utf8BomLength(const uint8_t *data, size_t size) {
    return size >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF
               ? 3
               : 0;
}

inline size_t utf8BomLength(std::string_view text) {
    return utf8BomLength(reinterpret_cast<const uint8_t *>(text.data()),
                         text.size());
}

// The length of the sequence `lead` opens in valid UTF-8.
inline size_t utf8SequenceLength(uint8_t lead) {
    return lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
}

// `text`, valid UTF-8, without the whitespace at either end, as macOS's
// Foundation trims whitespacesAndNewlines: Unicode's White_Space plus U+200B,
// so U+3000 and U+200B go and U+FEFF stays.
std::string_view trimmedWhitespace(std::string_view text);

// A to Z lowered, every other byte kept: case folding for tags, names and
// codes that the user's locale (Turkish dotless i) must not change. Safe on
// UTF-8, whose multi-byte sequences use no ASCII bytes.
inline char asciiLower(char byte) {
    return byte >= 'A' && byte <= 'Z' ? static_cast<char>(byte - 'A' + 'a')
                                      : byte;
}

inline std::string asciiLowered(std::string_view text) {
    std::string lowered(text);
    for (char &byte : lowered) {
        byte = asciiLower(byte);
    }
    return lowered;
}

} // namespace MacishType
