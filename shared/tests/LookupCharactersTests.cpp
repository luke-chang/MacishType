// Self-test for the choice of characters Find Input Code lists.

#include <cstdint>
#include <string>
#include <vector>

#include <unicode/utf8.h>

#include "Checks.h"
#include "MacishType/GraphemeIndex.h"
#include "MacishType/Intl.h"
#include "MacishType/LookupCharacters.h"

void testLookupCharacters(Checks &checks) {
    using Texts = std::vector<std::string>;
    MacishType::IntlCache cache;
    auto charactersOf = [&cache](const std::string &text) {
        return MacishType::lookupCharacters(
            MacishType::GraphemeIndex(cache, text));
    };

    checks.expect(charactersOf("\xE5\xAD\x97"
                               "a\xE5\xAD\x97"
                               "b") == Texts({"\xE5\xAD\x97", "a", "b"}),
                  "a repeated character gets one row, at its first place");
    // A space, line breaks, U+3000 and U+200B.
    checks.expect(charactersOf(" a\r\n\n\xE3\x80\x80"
                               "b\xE2\x80\x8B"
                               "c") == Texts({"a", "b", "c"}),
                  "what is blank gets no row, the zero width space included");
    // U+1F469 U+200D U+1F4BB.
    const std::string joined = "\xF0\x9F\x91\xA9\xE2\x80\x8D"
                               "\xF0\x9F\x92\xBB";
    checks.expect(charactersOf(joined) == Texts({joined}),
                  "a joined sequence is one character");
    // U+FA0C and U+5140, canonically equivalent.
    checks.expect(charactersOf("\xEF\xA8\x8C\xE5\x85\x80").size() == 2,
                  "equivalent characters of other code points stay apart");
    checks.expect(charactersOf("").empty(), "no text has no rows");

    // U+4E00 and on.
    Texts many;
    std::string text;
    for (size_t i = 0; i < MacishType::kMaxLookupCharacters + 5; i++) {
        char encoded[U8_MAX_LENGTH];
        int32_t length = 0;
        U8_APPEND_UNSAFE(encoded, length, 0x4E00 + static_cast<UChar32>(i));
        many.emplace_back(encoded, static_cast<size_t>(length));
        text += many.back();
    }
    many.resize(MacishType::kMaxLookupCharacters);
    checks.expect(charactersOf(text) == many,
                  "a text past the most characters loses its end");
}
