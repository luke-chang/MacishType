// Self-test for the Traditional→Simplified conversion and the rule that
// offers it. Expectations stick to one-to-one character mappings that every
// supported ICU carries, not the rules that vary between CLDR releases.

#include <optional>
#include <string>

#include "Checks.h"
#include "MacishType/Intl.h"
#include "MacishType/TraditionalToSimplified.h"

using MacishType::IntlCache;
using MacishType::outputToSimplifiedRequested;
using MacishType::TraditionalToSimplified;

void testTraditionalToSimplified(Checks &checks) {
    checks.expect(outputToSimplifiedRequested(std::nullopt, "zh-Hant"),
                  "an undeclared zh-Hant engine asks for the toggle");
    checks.expect(outputToSimplifiedRequested(std::nullopt, "zh-Hant-TW"),
                  "the language gate matches a zh-Hant prefix");
    checks.expect(!outputToSimplifiedRequested(std::nullopt, "zh-TW"),
                  "a region tag does not pass the language gate");
    checks.expect(!outputToSimplifiedRequested(std::nullopt, ""),
                  "no language keeps the toggle off");
    checks.expect(outputToSimplifiedRequested(true, ""),
                  "a declared true needs no language");
    checks.expect(!outputToSimplifiedRequested(false, "zh-Hant"),
                  "a declared false overrides the language");

    IntlCache unusable;
    unusable.markIcuUnusable();
    TraditionalToSimplified withoutIcu(unusable);
    checks.expect(!withoutIcu.available() &&
                      withoutIcu.convert("國語") == "國語",
                  "unusable ICU leaves the conversion unavailable");

    IntlCache intl;
    TraditionalToSimplified converter(intl);
    checks.expect(converter.available(),
                  "before the first conversion the transform is assumed");
    checks.expect(converter.convert("國語") == "国语",
                  "Traditional characters convert");
    checks.expect(converter.available(),
                  "the system ICU carries the Hant-Hans transform");
    if (!converter.available()) {
        return;
    }
    checks.expect(converter.convert("abc頭髮123") == "abc头发123",
                  "ASCII around them is kept");
    checks.expect(converter.convert("国语") == "国语",
                  "Simplified text is left as it is");
    checks.expect(converter.convert("ascii only") == "ascii only",
                  "ASCII-only text is returned as is");
    checks.expect(converter.convert("") == "", "empty text stays empty");
    checks.expect(converter.convert("𠀀國") == "𠀀国",
                  "a supplementary character passes through");

    std::string run;
    std::string expected;
    for (int i = 0; i < 64; i++) {
        run += "國語";
        expected += "国语";
    }
    checks.expect(converter.convert(run) == expected,
                  "a long text converts whole");

    const std::string invalid = "\xE5\x9C\x8B\xFF";
    checks.expect(converter.convert(invalid) == invalid,
                  "invalid UTF-8 comes back unchanged");
}
