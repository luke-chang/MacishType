#pragma once

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <string_view>

#include "MacishType/WebKeyEvent.h"

namespace MacishType {

// The most candidates a page holds, and so the most labels it shows.
inline constexpr int kMaxPageSize = 11;

// The labels digits give a page, in key order.
inline constexpr std::string_view kDigitIndexLabels = "1234567890";

// What a label may be: printable ASCII, a space for a blank slot.
inline bool isValidIndexLabel(char label) {
    return label >= 0x20 && label <= 0x7E;
}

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

// The page-relative position of `label` among the slots a page offers.
// Labels must be valid index labels, as isValidIndexLabels enforces on
// engine configuration, so a byte offset is a label position.
inline std::optional<int> indexLabelPosition(char label,
                                             std::string_view labels,
                                             int pageSize) {
    size_t position = shownIndexLabels(labels, pageSize).find(label);
    if (position == std::string_view::npos) {
        return std::nullopt;
    }
    return static_cast<int>(position);
}

// The label a typed character selects with no keystroke behind it. A " "
// label is a blank slot nothing selects.
inline std::optional<int>
indexLabelPositionForCharacter(std::string_view character,
                               std::string_view labels, int pageSize,
                               bool digitsRequireShift) {
    if (character.size() != 1 || character[0] == ' ' ||
        (digitsRequireShift && isDigitIndexLabel(character[0]))) {
        return std::nullopt;
    }
    return indexLabelPosition(character[0], labels, pageSize);
}

// The host's index-label keystroke rule: the page-relative position of the
// label a key selects.
inline std::optional<int> indexLabelPositionForKey(const WebKeyEvent &event,
                                                   std::string_view labels,
                                                   int pageSize,
                                                   bool digitsRequireShift) {
    if (event.ctrlKey || event.altKey || event.metaKey) {
        return std::nullopt;
    }
    if (digitsRequireShift) {
        if (std::optional<char> digit = digitForWebCode(event.code)) {
            return event.shiftKey ? indexLabelPosition(*digit, labels, pageSize)
                                  : std::nullopt;
        }
    }
    return indexLabelPositionForCharacter(event.key, labels, pageSize,
                                          digitsRequireShift);
}

// The host's associated-mode selection-keys setting.
enum class AssociatedSelectionKeys { FollowEngine, Numbers, ShiftNumbers };

// The value a setting is stored as.
inline std::string_view
associatedSelectionKeysName(AssociatedSelectionKeys setting) {
    switch (setting) {
    case AssociatedSelectionKeys::FollowEngine:
        return "followEngine";
    case AssociatedSelectionKeys::Numbers:
        return "numbers";
    case AssociatedSelectionKeys::ShiftNumbers:
        return "shiftNumbers";
    }
    return {};
}

// The setting a stored value names; nullopt for anything else.
inline std::optional<AssociatedSelectionKeys>
parseAssociatedSelectionKeys(std::string_view setting) {
    for (AssociatedSelectionKeys candidate :
         {AssociatedSelectionKeys::FollowEngine,
          AssociatedSelectionKeys::Numbers,
          AssociatedSelectionKeys::ShiftNumbers}) {
        if (associatedSelectionKeysName(candidate) == setting) {
            return candidate;
        }
    }
    return std::nullopt;
}

// An engine's associatedModeIndexLabels declaration.
enum class AssociatedIndexLabels { Numbers, ShiftNumbers, Inherit };

// The declaration a manifest value names; nullopt for anything else.
inline std::optional<AssociatedIndexLabels>
parseAssociatedIndexLabels(std::string_view declaration) {
    if (declaration == "numbers") {
        return AssociatedIndexLabels::Numbers;
    }
    if (declaration == "shiftNumbers") {
        return AssociatedIndexLabels::ShiftNumbers;
    }
    if (declaration == "inherit") {
        return AssociatedIndexLabels::Inherit;
    }
    return std::nullopt;
}

// The associated-mode window's configuration made from the ordinary one
// (any type with indexLabels, pageSize, indexLabelDigitsRequireShift, and
// handleNavigationKeys): a setting that forces digits wins, else the
// engine's declaration decides, numbers when it makes none. Digits cap the
// page at their ten labels; inherit leaves the engine's own labels.
//
// `leadingCodeKeys` are the characters that begin one of the engine's codes
// (empty for an engine without codes), which associated mode, starting
// afresh, must leave to typing: when the declaration follows numbers and a
// digit begins a code, digits take Shift, and when the shifted digits begin
// codes too, the labels go and the navigation keys pick. Table codes are
// ASCII written against the US layout, so the characters stand in for the
// physical keys.
template <typename Configuration>
Configuration
withAssociatedSelectionKeys(Configuration config,
                            AssociatedSelectionKeys setting,
                            std::optional<AssociatedIndexLabels> declaration,
                            std::string_view leadingCodeKeys) {
    auto beginsCode = [leadingCodeKeys](std::string_view keys) {
        return leadingCodeKeys.find_first_of(keys) != std::string_view::npos;
    };
    bool requireShift = false;
    switch (setting) {
    case AssociatedSelectionKeys::Numbers:
        break;
    case AssociatedSelectionKeys::ShiftNumbers:
        requireShift = true;
        break;
    case AssociatedSelectionKeys::FollowEngine: {
        AssociatedIndexLabels labels =
            declaration.value_or(AssociatedIndexLabels::Numbers);
        if (labels == AssociatedIndexLabels::Numbers &&
            beginsCode(kDigitIndexLabels)) {
            labels = AssociatedIndexLabels::ShiftNumbers;
        }
        if (labels == AssociatedIndexLabels::Inherit) {
            return config;
        }
        if (labels == AssociatedIndexLabels::ShiftNumbers &&
            beginsCode("!@#$%^&*()")) {
            config.indexLabels.clear();
            config.handleNavigationKeys = true;
            return config;
        }
        requireShift = labels == AssociatedIndexLabels::ShiftNumbers;
        break;
    }
    }
    config.indexLabels = kDigitIndexLabels;
    config.pageSize =
        std::min(config.pageSize, static_cast<int>(kDigitIndexLabels.size()));
    config.indexLabelDigitsRequireShift = requireShift;
    return config;
}

} // namespace MacishType
