#pragma once

#include <algorithm>
#include <optional>
#include <string_view>

#include "MacishType/WebKeyEvent.h"

namespace MacishType {

// The label class indexLabelDigitsRequireShift governs.
inline bool isDigitIndexLabel(char label) {
    return label >= '0' && label <= '9';
}

// The digit a physical digit key names — main row (`Digit1`…`Digit0`) or
// keypad (`Numpad1`…`Numpad0`) — whatever character the layout types for it.
inline std::optional<char> digitForWebCode(std::string_view code) {
    for (std::string_view prefix : {"Digit", "Numpad"}) {
        if (code.size() == prefix.size() + 1 && code.starts_with(prefix) &&
            isDigitIndexLabel(code.back())) {
            return code.back();
        }
    }
    return std::nullopt;
}

// The label slots a page of `pageSize` candidates offers.
inline std::string_view shownIndexLabels(std::string_view labels,
                                         int pageSize) {
    return labels.substr(0, static_cast<size_t>(std::max(pageSize, 0)));
}

// The host's index-label keystroke rule: the page-relative position of the
// label a key selects. A " " label is a blank slot no key selects. Labels
// must be ASCII printable, as isValidIndexLabels enforces on engine
// configuration, so a byte offset is a label position.
inline std::optional<int> indexLabelPositionForKey(const WebKeyEvent &event,
                                                   std::string_view labels,
                                                   int pageSize,
                                                   bool digitsRequireShift) {
    if (event.ctrlKey || event.altKey || event.metaKey) {
        return std::nullopt;
    }
    char label = 0;
    std::optional<char> digit = digitForWebCode(event.code);
    if (digitsRequireShift && digit) {
        if (!event.shiftKey) {
            return std::nullopt;
        }
        label = *digit;
    } else if (event.key.size() == 1 && event.key[0] != ' ' &&
               !(digitsRequireShift && isDigitIndexLabel(event.key[0]))) {
        label = event.key[0];
    } else {
        return std::nullopt;
    }
    size_t position = shownIndexLabels(labels, pageSize).find(label);
    if (position == std::string_view::npos) {
        return std::nullopt;
    }
    return static_cast<int>(position);
}

} // namespace MacishType
