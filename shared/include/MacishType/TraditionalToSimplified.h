#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace MacishType {

class IntlCache;

// Whether an engine asks for the `outputToSimplified` toggle: its declared
// capability, or without one an intendedLanguage starting with zh-Hant (the
// macOS gate). A host offers the toggle only where it can also deliver the
// conversion.
bool outputToSimplifiedRequested(std::optional<bool> declared,
                                 std::string_view intendedLanguage);

// ICU's Hant-Hans transform (CLDR's Traditional-Simplified), the conversion
// behind the `outputToSimplified` capability. Compiling its rules keeps a few
// MB for the life of the process, so it opens on the first convert() that has
// something to convert, not when a host decides whether to offer the toggle.
class TraditionalToSimplified {
public:
    // `intl` says whether ICU is usable at all; it must outlive this.
    explicit TraditionalToSimplified(const IntlCache &intl) : intl_(intl) {}

    // False when ICU is unusable, or once an attempt to open the transform
    // has failed; until the first attempt it assumes the transform is there.
    bool available() const;
    // `text` converted, as UTF-8. Text the transform cannot take (invalid
    // UTF-8, or the transform unavailable) comes back unchanged.
    std::string convert(std::string_view text);

private:
    bool open();

    // Closes a UTransliterator, kept opaque so this header stays free of ICU.
    struct Closer {
        void operator()(void *transliterator) const;
    };
    const IntlCache &intl_;
    std::unique_ptr<void, Closer> transliterator_;
    bool openFailed_ = false;
};

} // namespace MacishType
