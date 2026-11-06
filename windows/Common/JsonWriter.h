#pragma once

#include <charconv>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>
#include <string_view>

#include "JsonReader.h"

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

inline void AppendJsonString(std::string &out, std::string_view text) {
    out += '"';
    AppendJsonEscaped(out, text);
    out += '"';
}

// The shortest form that reads back as `value`; null for a number JSON
// cannot hold, as JSON.stringify writes one.
inline void AppendJsonNumber(std::string &out, double value) {
    if (!std::isfinite(value)) {
        out += "null";
        return;
    }
    char text[32];
    out.append(text,
               std::to_chars(std::begin(text), std::end(text), value).ptr);
}

inline void AppendJson(std::string &out, const JsonValue &value) {
    using Type = JsonValue::Type;
    switch (value.type) {
    case Type::Null:
        out += "null";
        break;
    case Type::Boolean:
        out += value.boolean ? "true" : "false";
        break;
    case Type::Number:
        AppendJsonNumber(out, value.number);
        break;
    case Type::String:
        AppendJsonString(out, value.text);
        break;
    case Type::Array:
        out += '[';
        for (size_t i = 0; i < value.items.size(); i++) {
            if (i > 0) {
                out += ',';
            }
            AppendJson(out, value.items[i]);
        }
        out += ']';
        break;
    case Type::Object:
        out += '{';
        for (size_t i = 0; i < value.fields.size(); i++) {
            if (i > 0) {
                out += ',';
            }
            AppendJsonString(out, value.fields[i].first);
            out += ':';
            AppendJson(out, value.fields[i].second);
        }
        out += '}';
        break;
    }
}

} // namespace MacishType::Windows
