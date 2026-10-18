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

// Escape or keypad Clear, matched by key: Clear's code is that of the key it
// sits on ("NumLock" or "Numpad5").
inline bool isEscapeLikeKey(const WebKeyEvent &event) {
    return event.code == "Escape" || event.key == "Clear";
}

// The name a navigation key goes by: its key, so that the keypad's keys
// with NumLock off and remapped keys count as the keys they name, or its
// code when the key is empty or "Unidentified".
inline std::string_view navigationKeyName(const WebKeyEvent &event) {
    return event.key.empty() || event.key == "Unidentified" ? event.code
                                                             : event.key;
}

// The navigateCandidates direction a navigation key stands for. Modifiers
// and Tab are each host's to decide.
inline std::optional<std::string_view>
navigationDirection(const WebKeyEvent &event) {
    static constexpr std::pair<std::string_view, std::string_view> keys[] = {
        {"ArrowUp", "up"},       {"ArrowDown", "down"},
        {"ArrowLeft", "left"},   {"ArrowRight", "right"},
        {"PageUp", "pageUp"},    {"PageDown", "pageDown"},
        {"Home", "home"},        {"End", "end"},
    };
    std::string_view keyName = navigationKeyName(event);
    for (const auto &[name, direction] : keys) {
        if (name == keyName) {
            return direction;
        }
    }
    return std::nullopt;
}

} // namespace MacishType
