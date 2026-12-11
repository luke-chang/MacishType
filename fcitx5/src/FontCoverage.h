#pragma once

#include <string_view>

#include <MacishType/HostSeams.h>

namespace MacishType::Fcitx5 {

enum class CoverageClass {
    // Some character has no installed font.
    None,
    // Every character has a font, and all sit in the BMP.
    Basic,
    // Every character has a font, and one lies past the BMP.
    Supplementary,
};

// FontCoverageProvider over fontconfig: unions the charsets of every
// installed font into the shared coverage bitmap format. Falls back to
// full coverage when fontconfig fails. Computed once, cached for the
// process lifetime.
class FontconfigCoverageProvider : public ::MacishType::FontCoverageProvider {
public:
    const std::string &coverageBitmapBase64() override;
    // `text` (UTF-8) against the same coverage.
    CoverageClass classify(std::string_view text);
};

} // namespace MacishType::Fcitx5
