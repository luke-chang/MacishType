#pragma once

#include <cstdio>
#include <string>
#include <string_view>

// Writer half of the pipe's JSON codec (JsonReader.h is the reader half).

namespace MacishType::Windows {

inline void AppendJsonEscaped(std::string &out, std::string_view text) {
    for (char ch : text) {
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(ch) < 0x20) {
                char buffer[8];
                _snprintf_s(buffer, _TRUNCATE, "\\u%04x",
                            static_cast<unsigned char>(ch));
                out += buffer;
            } else {
                out += ch;
            }
        }
    }
}

} // namespace MacishType::Windows
