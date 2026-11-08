#pragma once

#include <dwrite_1.h>

#include <string>
#include <vector>

namespace MacishType::Windows {

// The family candidates are drawn in, where the font fallback starts from.
inline constexpr wchar_t c_CandidateBaseFamily[] = L"Segoe UI";

// An installed font family and the code points the candidate window draws
// with it, which the system font fallback does not reach.
struct FontSupplementFamily {
    std::wstring family;
    std::vector<DWRITE_UNICODE_RANGE> ranges;
};

using FontSupplement = std::vector<FontSupplementFamily>;

} // namespace MacishType::Windows
