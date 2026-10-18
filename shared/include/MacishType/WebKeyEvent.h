#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace MacishType {

// One key event in the contract's web KeyboardEvent vocabulary
// (engines/README.md).
struct WebKeyEvent {
    std::string key;
    std::string code;
    std::string keyIgnoringModifiers;
    bool shiftKey = false;
    bool ctrlKey = false;
    bool altKey = false;
    bool metaKey = false;
    bool capsLock = false;
    bool numLock = false;
    bool altGraph = false;
    bool repeat = false;
    // 0 standard, 1 left modifier, 2 right modifier, 3 numpad.
    int location = 0;
};

// The name a named key (Enter, Escape, an arrow) goes by: its key, so that
// the keypad's keys with NumLock off and remapped keys count as the keys
// they name, or its code when the key is empty or "Unidentified".
inline std::string_view keyName(const WebKeyEvent &event) {
    return event.key.empty() || event.key == "Unidentified" ? event.code
                                                             : event.key;
}

// Escape or keypad Clear.
inline bool isEscapeLikeKey(const WebKeyEvent &event) {
    std::string_view name = keyName(event);
    return name == "Escape" || name == "Clear";
}

// The navigateCandidates direction an arrow, PageUp, PageDown, Home, or End
// key stands for, whatever the modifiers.
inline std::optional<std::string_view>
navigationDirection(const WebKeyEvent &event) {
    static constexpr std::pair<std::string_view, std::string_view> keys[] = {
        {"ArrowUp", "up"},       {"ArrowDown", "down"},
        {"ArrowLeft", "left"},   {"ArrowRight", "right"},
        {"PageUp", "pageUp"},    {"PageDown", "pageDown"},
        {"Home", "home"},        {"End", "end"},
    };
    std::string_view named = keyName(event);
    for (const auto &[name, direction] : keys) {
        if (name == named) {
            return direction;
        }
    }
    return std::nullopt;
}

struct NavigationIntent {
    std::string_view direction;
    bool wrapping = false;
};

// The candidate window navigation a key asks for. Ctrl, Alt, or Meta
// disqualifies any key; Tab moves by item, backward with Shift, and wraps;
// Shift disqualifies the other navigation keys.
inline std::optional<NavigationIntent>
navigationIntent(const WebKeyEvent &event) {
    if (event.ctrlKey || event.altKey || event.metaKey) {
        return std::nullopt;
    }
    if (keyName(event) == "Tab") {
        return NavigationIntent{
            event.shiftKey ? "itemBackward" : "itemForward", true};
    }
    if (event.shiftKey) {
        return std::nullopt;
    }
    if (std::optional<std::string_view> direction =
            navigationDirection(event)) {
        return NavigationIntent{*direction, false};
    }
    return std::nullopt;
}

} // namespace MacishType
