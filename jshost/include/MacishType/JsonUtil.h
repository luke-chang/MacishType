#pragma once

#include <cstdio>
#include <string>
#include <string_view>

namespace MacishType {

// Escapes text for embedding inside a JSON string literal.
inline std::string jsonEscape(std::string_view text) {
    std::string escaped;
    escaped.reserve(text.size() + 8);
    for (char ch : text) {
        switch (ch) {
        case '"':
            escaped += "\\\"";
            break;
        case '\\':
            escaped += "\\\\";
            break;
        case '\n':
            escaped += "\\n";
            break;
        case '\r':
            escaped += "\\r";
            break;
        case '\t':
            escaped += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(ch) < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x",
                              static_cast<unsigned char>(ch));
                escaped += buffer;
            } else {
                escaped += ch;
            }
        }
    }
    return escaped;
}

// An author's value as a log line may carry it: escaped as in JSON, so no
// control character below U+0020 reaches the log, and cut short at a
// character boundary.
inline std::string loggableValue(std::string_view value) {
    constexpr size_t kLimit = 64;
    if (value.size() <= kLimit) {
        return jsonEscape(value);
    }
    size_t cut = kLimit;
    while (cut > 0 && (static_cast<unsigned char>(value[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    return jsonEscape(value.substr(0, cut)) + "\u2026";
}

} // namespace MacishType
