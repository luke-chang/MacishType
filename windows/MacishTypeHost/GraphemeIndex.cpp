#include "GraphemeIndex.h"

#include <windows.h>

#include <delayimp.h>

#include <algorithm>
#include <numeric>

#include "MacishType/Utf8.h"

namespace MacishType::Windows {

namespace {

bool g_segmenterAvailable = false;

// Delay-load import failures arrive as SEH exceptions, not C++ ones;
// anything but the two delay-load codes keeps propagating.
int DelayLoadFilter(unsigned long code) {
    return code == VcppException(ERROR_SEVERITY_ERROR, ERROR_MOD_NOT_FOUND) ||
                   code == VcppException(ERROR_SEVERITY_ERROR,
                                         ERROR_PROC_NOT_FOUND)
               ? EXCEPTION_EXECUTE_HANDLER
               : EXCEPTION_CONTINUE_SEARCH;
}

// No C++ objects in this frame: __try cannot share a frame with unwinding.
bool ProbeIcuGuarded(IntlCache &cache) {
    __try {
        return warmGraphemeSegmenter(cache);
    } __except (DelayLoadFilter(GetExceptionCode())) {
        return false;
    }
}

bool IsValidUtf8(const std::string &text) {
    return isStrictUtf8(reinterpret_cast<const uint8_t *>(text.data()),
                        text.size());
}

// The no-ICU approximation: code points, not clusters.
std::vector<size_t> CodePointBoundaries(const std::string &utf8) {
    std::vector<size_t> boundaries;
    boundaries.push_back(0);
    for (size_t i = 1; i <= utf8.size(); ++i) {
        if (i == utf8.size() ||
            (static_cast<unsigned char>(utf8[i]) & 0xC0) != 0x80) {
            boundaries.push_back(i);
        }
    }
    return boundaries;
}

} // namespace

GraphemeIndex::GraphemeIndex(IntlCache &cache, const std::string &utf8)
    : _text(utf8) {
    if (IsValidUtf8(utf8)) {
        if (GraphemeSegmenterAvailable()) {
            _boundaries = graphemeBoundariesUtf8(cache, utf8);
        }
        if (_boundaries.empty()) {
            _boundaries = CodePointBoundaries(utf8);
        }
    } else {
        _boundaries.resize(utf8.size() + 1);
        std::iota(_boundaries.begin(), _boundaries.end(), size_t{0});
    }
}

size_t GraphemeIndex::ByteOffset(int index) const {
    return _boundaries[static_cast<size_t>(std::clamp(index, 0, Count()))];
}

int GraphemeIndex::Utf16Offset(int index) const {
    size_t end = ByteOffset(index);
    int units = 0;
    for (size_t i = 0; i < end;) {
        // Lead-byte arithmetic is enough here: the constructor already
        // steered invalid UTF-8 onto byte boundaries, and a four-byte
        // sequence is the only one that widens to a surrogate pair.
        unsigned char lead = static_cast<unsigned char>(_text[i]);
        size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        units += length == 4 ? 2 : 1;
        i += length;
    }
    return units;
}

bool IsSingleGrapheme(IntlCache &cache, const std::string &text) {
    // The all-ASCII path keeps per-keystroke gates (including named keys
    // like "Enter") off the segmenter.
    bool allAscii = std::all_of(text.begin(), text.end(), [](char byte) {
        return static_cast<unsigned char>(byte) <= 0x7F;
    });
    if (allAscii) {
        return text.size() == 1;
    }
    return GraphemeIndex(cache, text).Count() == 1;
}

bool ProbeGraphemeSegmenter(IntlCache &cache) {
    g_segmenterAvailable = ProbeIcuGuarded(cache);
    return g_segmenterAvailable;
}

bool GraphemeSegmenterAvailable() { return g_segmenterAvailable; }

} // namespace MacishType::Windows
