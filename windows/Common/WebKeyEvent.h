#pragma once

#include <string>

namespace MacishType::Windows {

// One key event in the contract's web KeyboardEvent vocabulary
// (engines/README.md). Field names stay camelCase: they mirror the JSON
// wire format and the contract, not local style.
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
    bool repeat = false;
    // 0 standard, 1 left modifier, 2 right modifier, 3 numpad.
    int location = 0;
};

inline bool HasAnyModifier(const WebKeyEvent &event) {
    return event.ctrlKey || event.altKey || event.metaKey || event.shiftKey;
}

} // namespace MacishType::Windows
