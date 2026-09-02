#pragma once

#include <string>
#include <vector>

#include "MacishType/Intl.h"

namespace MacishType::Windows {

// Character indices in the engine contract count extended grapheme
// clusters; this resolves one string's boundaries once up front
// (Utf16Offset still walks the byte prefix per call).
//
// Degradation ladder: valid UTF-8 without usable ICU falls back to code
// points (continuation bytes are never split, but combining marks and ZWJ
// sequences separate); raw byte indices are reserved for invalid UTF-8.
class GraphemeIndex {
public:
    // Borrows `utf8`, which must outlive this index.
    GraphemeIndex(IntlCache &cache, const std::string &utf8);
    GraphemeIndex(const GraphemeIndex &) = delete;
    GraphemeIndex &operator=(const GraphemeIndex &) = delete;

    int Count() const { return static_cast<int>(_boundaries.size()) - 1; }
    // Both clamp `index` to [0, Count()].
    size_t ByteOffset(int index) const;
    int Utf16Offset(int index) const;

private:
    const std::string &_text;
    std::vector<size_t> _boundaries;
};

// True when `text` is exactly one extended grapheme cluster; empty text is
// never one.
bool IsSingleGrapheme(IntlCache &cache, const std::string &text);

// Probes the delay-loaded system ICU once at startup. The answer is
// cached process-wide and gates every ICU call in this module: a failed
// delay-load import raises again on every call, not just the first, so
// callers must never reach ICU after a failed probe.
bool ProbeGraphemeSegmenter(IntlCache &cache);
bool GraphemeSegmenterAvailable();

} // namespace MacishType::Windows
