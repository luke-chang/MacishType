#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Minimal JSON reader for pipe messages. The TIP carries no third-party
// dependencies, so this is a small strict recursive-descent parser:
// bounded depth, numbers as doubles, \uXXXX escapes including surrogate
// pairs.

namespace MacishType::Windows {

struct JsonValue {
    enum class Type { Null, Boolean, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0;
    std::string text;
    std::vector<JsonValue> items;
    // Parse order; protocol objects are small, so lookups scan linearly.
    std::vector<std::pair<std::string, JsonValue>> fields;

    bool IsObject() const { return type == Type::Object; }
    bool IsArray() const { return type == Type::Array; }

    const JsonValue *Field(std::string_view name) const {
        for (const auto &field : fields) {
            if (field.first == name) {
                return &field.second;
            }
        }
        return nullptr;
    }
    const std::string &StringField(std::string_view name) const {
        static const std::string empty;
        const JsonValue *value = Field(name);
        return value != nullptr && value->type == Type::String ? value->text
                                                               : empty;
    }
    bool BoolField(std::string_view name, bool fallback = false) const {
        const JsonValue *value = Field(name);
        return value != nullptr && value->type == Type::Boolean
                   ? value->boolean
                   : fallback;
    }
    int IntField(std::string_view name, int fallback = 0) const {
        const JsonValue *value = Field(name);
        return value != nullptr && value->type == Type::Number
                   ? static_cast<int>(value->number)
                   : fallback;
    }
    // For 32-bit-significant values (renderId, window handles) that can
    // exceed INT_MAX; double->int would be undefined for those.
    uint32_t Uint32Field(std::string_view name,
                         uint32_t fallback = 0) const {
        const JsonValue *value = Field(name);
        return value != nullptr && value->type == Type::Number
                   ? static_cast<uint32_t>(value->number)
                   : fallback;
    }
};

namespace Detail {

struct JsonParser {
    const char *cursor;
    const char *end;
    int depth = 0;
    static constexpr int c_MaxDepth = 32;

    void SkipSpace() {
        while (cursor < end &&
               (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' ||
                *cursor == '\r')) {
            cursor++;
        }
    }

    bool Literal(const char *word) {
        size_t length = strlen(word);
        if (static_cast<size_t>(end - cursor) < length ||
            strncmp(cursor, word, length) != 0) {
            return false;
        }
        cursor += length;
        return true;
    }

    void AppendCodepoint(std::string &out, unsigned int codepoint) {
        if (codepoint < 0x80) {
            out += static_cast<char>(codepoint);
        } else if (codepoint < 0x800) {
            out += static_cast<char>(0xC0 | (codepoint >> 6));
            out += static_cast<char>(0x80 | (codepoint & 0x3F));
        } else if (codepoint < 0x10000) {
            out += static_cast<char>(0xE0 | (codepoint >> 12));
            out += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (codepoint & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (codepoint >> 18));
            out += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (codepoint & 0x3F));
        }
    }

    bool Hex4(unsigned int *value) {
        if (end - cursor < 4) {
            return false;
        }
        *value = 0;
        for (int i = 0; i < 4; i++) {
            char digit = *cursor++;
            *value <<= 4;
            if (digit >= '0' && digit <= '9') {
                *value |= static_cast<unsigned int>(digit - '0');
            } else if (digit >= 'a' && digit <= 'f') {
                *value |= static_cast<unsigned int>(digit - 'a' + 10);
            } else if (digit >= 'A' && digit <= 'F') {
                *value |= static_cast<unsigned int>(digit - 'A' + 10);
            } else {
                return false;
            }
        }
        return true;
    }

    bool ParseString(std::string *out) {
        if (cursor >= end || *cursor != '"') {
            return false;
        }
        cursor++;
        while (cursor < end && *cursor != '"') {
            char ch = *cursor;
            if (ch == '\\') {
                cursor++;
                if (cursor >= end) {
                    return false;
                }
                switch (*cursor) {
                case '"': *out += '"'; break;
                case '\\': *out += '\\'; break;
                case '/': *out += '/'; break;
                case 'b': *out += '\b'; break;
                case 'f': *out += '\f'; break;
                case 'n': *out += '\n'; break;
                case 'r': *out += '\r'; break;
                case 't': *out += '\t'; break;
                case 'u': {
                    cursor++;
                    unsigned int unit = 0;
                    if (!Hex4(&unit)) {
                        return false;
                    }
                    if (unit >= 0xD800 && unit <= 0xDBFF &&
                        end - cursor >= 6 && cursor[0] == '\\' &&
                        cursor[1] == 'u') {
                        cursor += 2;
                        unsigned int low = 0;
                        if (!Hex4(&low) || low < 0xDC00 || low > 0xDFFF) {
                            return false;
                        }
                        AppendCodepoint(*out, 0x10000 +
                                                  ((unit - 0xD800) << 10) +
                                                  (low - 0xDC00));
                    } else {
                        AppendCodepoint(*out, unit);
                    }
                    continue; // Hex4 already advanced the cursor
                }
                default:
                    return false;
                }
                cursor++;
            } else {
                *out += ch;
                cursor++;
            }
        }
        if (cursor >= end) {
            return false;
        }
        cursor++;
        return true;
    }

    bool ParseValue(JsonValue *out) {
        if (++depth > c_MaxDepth) {
            return false;
        }
        SkipSpace();
        if (cursor >= end) {
            return false;
        }
        bool ok = false;
        switch (*cursor) {
        case '{': {
            cursor++;
            out->type = JsonValue::Type::Object;
            SkipSpace();
            if (cursor < end && *cursor == '}') {
                cursor++;
                ok = true;
                break;
            }
            for (;;) {
                SkipSpace();
                std::string key;
                if (!ParseString(&key)) {
                    break;
                }
                SkipSpace();
                if (cursor >= end || *cursor != ':') {
                    break;
                }
                cursor++;
                JsonValue child;
                if (!ParseValue(&child)) {
                    break;
                }
                out->fields.emplace_back(std::move(key), std::move(child));
                SkipSpace();
                if (cursor < end && *cursor == ',') {
                    cursor++;
                    continue;
                }
                if (cursor < end && *cursor == '}') {
                    cursor++;
                    ok = true;
                }
                break;
            }
            break;
        }
        case '[': {
            cursor++;
            out->type = JsonValue::Type::Array;
            SkipSpace();
            if (cursor < end && *cursor == ']') {
                cursor++;
                ok = true;
                break;
            }
            for (;;) {
                JsonValue child;
                if (!ParseValue(&child)) {
                    break;
                }
                out->items.push_back(std::move(child));
                SkipSpace();
                if (cursor < end && *cursor == ',') {
                    cursor++;
                    continue;
                }
                if (cursor < end && *cursor == ']') {
                    cursor++;
                    ok = true;
                }
                break;
            }
            break;
        }
        case '"':
            out->type = JsonValue::Type::String;
            ok = ParseString(&out->text);
            break;
        case 't':
            out->type = JsonValue::Type::Boolean;
            out->boolean = true;
            ok = Literal("true");
            break;
        case 'f':
            out->type = JsonValue::Type::Boolean;
            out->boolean = false;
            ok = Literal("false");
            break;
        case 'n':
            out->type = JsonValue::Type::Null;
            ok = Literal("null");
            break;
        default: {
            out->type = JsonValue::Type::Number;
            char *parsedEnd = nullptr;
            out->number = strtod(cursor, &parsedEnd);
            ok = parsedEnd != cursor;
            cursor = parsedEnd;
            break;
        }
        }
        depth--;
        return ok;
    }
};

} // namespace Detail

inline bool ParseJson(const std::string &text, JsonValue *out) {
    Detail::JsonParser parser{text.data(), text.data() + text.size()};
    if (!parser.ParseValue(out)) {
        return false;
    }
    parser.SkipSpace();
    return parser.cursor == parser.end;
}

} // namespace MacishType::Windows
