#pragma once

#include <cstddef>

#include "MacishType/WebKeyEvent.h"

namespace MacishType::Windows {

// Ctrl, Alt or Win held: a shortcut rather than typing.
inline bool HasShortcutModifier(const WebKeyEvent &event) {
    return event.ctrlKey || event.altKey || event.metaKey;
}

inline bool HasAnyModifier(const WebKeyEvent &event) {
    return HasShortcutModifier(event) || event.shiftKey;
}

// Whether the key types one character rather than naming a key (ArrowUp,
// Clear, Enter): exactly the code point its lead byte opens.
inline bool IsCharacterKey(const WebKeyEvent &event) {
    if (event.key.empty()) {
        return false;
    }
    unsigned char lead = static_cast<unsigned char>(event.key.front());
    size_t length = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
    return event.key.size() == length;
}

// The key that turns full-width characters on and off: Shift + Space, with
// no other modifier held.
inline bool IsFullwidthToggle(const WebKeyEvent &event) {
    return event.shiftKey && !HasShortcutModifier(event) && event.key == " ";
}

} // namespace MacishType::Windows
