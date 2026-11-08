#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "FontSupplement.h"

namespace MacishType::Windows {

inline constexpr uint32_t c_CodePointCount = 0x110000;
inline constexpr uint16_t c_NoFamily = 0xFFFF;

struct FontCoverageSnapshot {
    // The bitmap of each plane any installed font reaches: 8192 bytes, LSB
    // first within a byte.
    std::map<uint32_t, std::vector<uint8_t>> planes;
    // Null when the installed fonts could not be read, and every code point
    // then counts as covered.
    std::shared_ptr<const FontSupplement> supplement;
    size_t codePoints = 0;

    bool Failed() const { return supplement == nullptr; }
    bool Covers(uint32_t codePoint) const;
};

// `owners` gives, by code point, the index in `families` of a family that
// covers it, or c_NoFamily; `drawn` holds what the system font fallback
// reaches.
FontCoverageSnapshot
MakeFontCoverageSnapshot(const std::vector<uint16_t> &owners,
                         const std::vector<bool> &drawn,
                         const std::vector<std::wstring> &families);

bool SameFontSupplement(const FontSupplement &first,
                        const FontSupplement &second);

// Reads the fonts installed now. Safe on any thread; takes on the order of
// 100 ms.
FontCoverageSnapshot ScanFontCoverage();

} // namespace MacishType::Windows
