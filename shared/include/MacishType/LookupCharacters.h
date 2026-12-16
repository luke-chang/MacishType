#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "MacishType/GraphemeIndex.h"

namespace MacishType {

// One row per distinct character; the rest of a longer text is dropped.
inline constexpr size_t kMaxLookupCharacters = 200;

// The characters of a looked-up text that Find Input Code gives a row: each
// grapheme cluster once, where it first comes, without the ones that are
// nothing but what trimmedWhitespace trims. Compared code point for code
// point, as engines match them.
std::vector<std::string> lookupCharacters(const GraphemeIndex &index);

} // namespace MacishType
