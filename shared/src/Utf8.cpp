#include "MacishType/Utf8.h"

#include <algorithm>

namespace MacishType {

namespace {

bool isWhiteSpace(char32_t codePoint) {
    return (codePoint >= 0x09 && codePoint <= 0x0D) || codePoint == 0x20 ||
           codePoint == 0x85 || codePoint == 0xA0 || codePoint == 0x1680 ||
           (codePoint >= 0x2000 && codePoint <= 0x200B) ||
           codePoint == 0x2028 || codePoint == 0x2029 ||
           codePoint == 0x202F || codePoint == 0x205F || codePoint == 0x3000;
}

// The code point one complete sequence of valid UTF-8 encodes.
char32_t decodeSequence(std::string_view sequence) {
    auto byte = [&sequence](size_t index) {
        return static_cast<char32_t>(static_cast<uint8_t>(sequence[index]));
    };
    char32_t codePoint = sequence.size() == 1   ? byte(0)
                         : sequence.size() == 2 ? byte(0) & 0x1F
                         : sequence.size() == 3 ? byte(0) & 0x0F
                                                : byte(0) & 0x07;
    for (size_t index = 1; index < sequence.size(); ++index) {
        codePoint = (codePoint << 6) | (byte(index) & 0x3F);
    }
    return codePoint;
}

} // namespace

std::string_view trimmedWhitespace(std::string_view text) {
    size_t start = text.size();
    size_t end = 0;
    for (size_t index = 0; index < text.size();) {
        std::string_view sequence = text.substr(
            index, utf8SequenceLength(static_cast<uint8_t>(text[index])));
        if (!isWhiteSpace(decodeSequence(sequence))) {
            start = std::min(start, index);
            end = index + sequence.size();
        }
        index += sequence.size();
    }
    return start < end ? text.substr(start, end - start) : std::string_view();
}

bool isStrictUtf8(const uint8_t *data, size_t size) {
    size_t i = 0;
    while (i < size) {
        uint8_t byte = data[i];
        if (byte <= 0x7F) {
            i += 1;
            continue;
        }
        size_t continuations;
        uint8_t lower = 0x80;
        uint8_t upper = 0xBF;
        if (byte >= 0xC2 && byte <= 0xDF) {
            continuations = 1;
        } else if (byte == 0xE0) {
            continuations = 2;
            lower = 0xA0; // reject overlongs
        } else if (byte == 0xED) {
            continuations = 2;
            upper = 0x9F; // reject surrogates
        } else if (byte >= 0xE1 && byte <= 0xEF) {
            continuations = 2;
        } else if (byte == 0xF0) {
            continuations = 3;
            lower = 0x90; // reject overlongs
        } else if (byte == 0xF4) {
            continuations = 3;
            upper = 0x8F; // reject > U+10FFFF
        } else if (byte >= 0xF1 && byte <= 0xF3) {
            continuations = 3;
        } else {
            return false; // C0/C1, F5-FF, or a stray continuation byte
        }
        if (size - i - 1 < continuations) {
            return false;
        }
        if (data[i + 1] < lower || data[i + 1] > upper) {
            return false;
        }
        for (size_t k = 2; k <= continuations; ++k) {
            if (data[i + k] < 0x80 || data[i + k] > 0xBF) {
                return false;
            }
        }
        i += continuations + 1;
    }
    return true;
}

} // namespace MacishType
