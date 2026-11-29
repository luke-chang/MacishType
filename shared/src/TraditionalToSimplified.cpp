#include "MacishType/TraditionalToSimplified.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <limits>
#include <vector>

#include "MacishType/Intl.h"
#include "MacishType/IntlIcu.h"
#include "MacishType/Log.h"

namespace MacishType {

bool outputToSimplifiedRequested(std::optional<bool> declared,
                                 std::string_view intendedLanguage) {
    return declared.value_or(intendedLanguage.starts_with("zh-Hant"));
}

void TraditionalToSimplified::Closer::operator()(void *transliterator) const {
    utrans_close(static_cast<UTransliterator *>(transliterator));
}

bool TraditionalToSimplified::available() const {
    return intl_.icuUsable() && !openFailed_;
}

bool TraditionalToSimplified::open() {
    if (transliterator_ != nullptr) {
        return true;
    }
    if (!available()) {
        return false;
    }
    // Spelled out so it matches UChar whatever type the platform's ICU gives
    // it.
    const UChar id[] = {'H', 'a', 'n', 't', '-', 'H', 'a', 'n', 's'};
    UErrorCode status = U_ZERO_ERROR;
    UTransliterator *transliterator =
        utrans_openU(id, static_cast<int32_t>(std::size(id)), UTRANS_FORWARD,
                     nullptr, 0, nullptr, &status);
    if (U_FAILURE(status)) {
        openFailed_ = true;
        MACISHTYPE_NOTICE() << "ICU has no Hant-Hans transform ("
                            << u_errorName(status)
                            << "); Traditional-to-Simplified conversion is "
                               "unavailable";
        return false;
    }
    transliterator_.reset(transliterator);
    return true;
}

std::string TraditionalToSimplified::convert(std::string_view text) {
    if (std::all_of(text.begin(), text.end(), [](char byte) {
            return static_cast<unsigned char>(byte) < 0x80;
        })) {
        return std::string(text);
    }
    // Twice the byte count in UTF-16 units, each of which can take three
    // UTF-8 bytes on the way back: both lengths must fit an int32_t.
    if (text.size() >
        static_cast<size_t>(std::numeric_limits<int32_t>::max() / 6)) {
        return std::string(text);
    }
    if (!open()) {
        return std::string(text);
    }
    const auto size = static_cast<int32_t>(text.size());
    // The transform rewrites UTF-16 in place. UTF-16 never takes more units
    // than UTF-8 takes bytes, and Hant-Hans maps a character to one
    // character, a BMP one at most to a supplementary one, so twice the byte
    // count holds the result; should the system's rules ever need more, ICU
    // reports how much and the second pass uses that.
    auto *transliterator =
        static_cast<UTransliterator *>(transliterator_.get());
    int32_t capacity = size * 2;
    for (int attempt = 0; attempt < 2; attempt++) {
        std::vector<UChar> buffer(capacity);
        int32_t length = 0;
        UErrorCode status = U_ZERO_ERROR;
        u_strFromUTF8(buffer.data(), capacity, &length, text.data(), size,
                      &status);
        if (U_FAILURE(status)) {
            break;
        }
        int32_t limit = length;
        utrans_transUChars(transliterator, buffer.data(), &length, capacity, 0,
                           &limit, &status);
        if (status == U_BUFFER_OVERFLOW_ERROR && length > capacity) {
            capacity = length;
            continue;
        }
        if (U_FAILURE(status)) {
            break;
        }
        // A UTF-16 unit takes at most three UTF-8 bytes.
        std::string result(static_cast<size_t>(length) * 3, '\0');
        int32_t resultLength = 0;
        u_strToUTF8(result.data(), static_cast<int32_t>(result.size()),
                    &resultLength, buffer.data(), length, &status);
        if (U_FAILURE(status)) {
            break;
        }
        result.resize(resultLength);
        return result;
    }
    return std::string(text);
}

} // namespace MacishType
