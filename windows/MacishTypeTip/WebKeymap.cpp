#include "WebKeymap.h"

#include "../Common/StringConvert.h"

namespace MacishType::Windows {

namespace {

// Scan code -> W3C UI Events `code` (physical position). Base set (no E0
// prefix); the main writing block plus the keys the contract's "named
// keys" section cares about. Unmapped positions yield "" and the event
// still carries `key`.
const char *BaseCode(UINT scanCode) {
    switch (scanCode) {
    case 0x01: return "Escape";
    case 0x02: return "Digit1";
    case 0x03: return "Digit2";
    case 0x04: return "Digit3";
    case 0x05: return "Digit4";
    case 0x06: return "Digit5";
    case 0x07: return "Digit6";
    case 0x08: return "Digit7";
    case 0x09: return "Digit8";
    case 0x0A: return "Digit9";
    case 0x0B: return "Digit0";
    case 0x0C: return "Minus";
    case 0x0D: return "Equal";
    case 0x0E: return "Backspace";
    case 0x0F: return "Tab";
    case 0x10: return "KeyQ";
    case 0x11: return "KeyW";
    case 0x12: return "KeyE";
    case 0x13: return "KeyR";
    case 0x14: return "KeyT";
    case 0x15: return "KeyY";
    case 0x16: return "KeyU";
    case 0x17: return "KeyI";
    case 0x18: return "KeyO";
    case 0x19: return "KeyP";
    case 0x1A: return "BracketLeft";
    case 0x1B: return "BracketRight";
    case 0x1C: return "Enter";
    case 0x1D: return "ControlLeft";
    case 0x1E: return "KeyA";
    case 0x1F: return "KeyS";
    case 0x20: return "KeyD";
    case 0x21: return "KeyF";
    case 0x22: return "KeyG";
    case 0x23: return "KeyH";
    case 0x24: return "KeyJ";
    case 0x25: return "KeyK";
    case 0x26: return "KeyL";
    case 0x27: return "Semicolon";
    case 0x28: return "Quote";
    case 0x29: return "Backquote";
    case 0x2A: return "ShiftLeft";
    case 0x2B: return "Backslash";
    case 0x2C: return "KeyZ";
    case 0x2D: return "KeyX";
    case 0x2E: return "KeyC";
    case 0x2F: return "KeyV";
    case 0x30: return "KeyB";
    case 0x31: return "KeyN";
    case 0x32: return "KeyM";
    case 0x33: return "Comma";
    case 0x34: return "Period";
    case 0x35: return "Slash";
    case 0x36: return "ShiftRight";
    case 0x37: return "NumpadMultiply";
    case 0x38: return "AltLeft";
    case 0x39: return "Space";
    case 0x3A: return "CapsLock";
    case 0x3B: return "F1";
    case 0x3C: return "F2";
    case 0x3D: return "F3";
    case 0x3E: return "F4";
    case 0x3F: return "F5";
    case 0x40: return "F6";
    case 0x41: return "F7";
    case 0x42: return "F8";
    case 0x43: return "F9";
    case 0x44: return "F10";
    case 0x45: return "Pause";
    case 0x46: return "ScrollLock";
    case 0x47: return "Numpad7";
    case 0x48: return "Numpad8";
    case 0x49: return "Numpad9";
    case 0x4A: return "NumpadSubtract";
    case 0x4B: return "Numpad4";
    case 0x4C: return "Numpad5";
    case 0x4D: return "Numpad6";
    case 0x4E: return "NumpadAdd";
    case 0x4F: return "Numpad1";
    case 0x50: return "Numpad2";
    case 0x51: return "Numpad3";
    case 0x52: return "Numpad0";
    case 0x53: return "NumpadDecimal";
    case 0x56: return "IntlBackslash";
    case 0x57: return "F11";
    case 0x58: return "F12";
    case 0x64: return "F13";
    case 0x65: return "F14";
    case 0x66: return "F15";
    case 0x67: return "F16";
    case 0x68: return "F17";
    case 0x69: return "F18";
    case 0x6A: return "F19";
    case 0x6B: return "F20";
    case 0x6C: return "F21";
    case 0x6D: return "F22";
    case 0x6E: return "F23";
    case 0x76: return "F24";
    default: return "";
    }
}

// E0-prefixed (extended) scan codes.
const char *ExtendedCode(UINT scanCode) {
    switch (scanCode) {
    case 0x1C: return "NumpadEnter";
    case 0x1D: return "ControlRight";
    case 0x35: return "NumpadDivide";
    case 0x37: return "PrintScreen";
    case 0x38: return "AltRight";
    case 0x45: return "NumLock";
    case 0x47: return "Home";
    case 0x48: return "ArrowUp";
    case 0x49: return "PageUp";
    case 0x4B: return "ArrowLeft";
    case 0x4D: return "ArrowRight";
    case 0x4F: return "End";
    case 0x50: return "ArrowDown";
    case 0x51: return "PageDown";
    case 0x52: return "Insert";
    case 0x53: return "Delete";
    case 0x5B: return "MetaLeft";
    case 0x5C: return "MetaRight";
    case 0x5D: return "ContextMenu";
    default: return "";
    }
}

// Keys the layout mapping cannot recover, keyed by virtual key: for the
// E0 navigation cluster MapVirtualKey reports the numpad twin's position,
// and Pause's E1 sequence has no single-byte scan code.
const char *ExtendedVirtualKeyCode(UINT virtualKey) {
    switch (virtualKey) {
    case VK_LEFT: return "ArrowLeft";
    case VK_RIGHT: return "ArrowRight";
    case VK_UP: return "ArrowUp";
    case VK_DOWN: return "ArrowDown";
    case VK_HOME: return "Home";
    case VK_END: return "End";
    case VK_PRIOR: return "PageUp";
    case VK_NEXT: return "PageDown";
    case VK_INSERT: return "Insert";
    case VK_DELETE: return "Delete";
    case VK_DIVIDE: return "NumpadDivide";
    case VK_NUMLOCK: return "NumLock";
    case VK_SNAPSHOT: return "PrintScreen";
    case VK_PAUSE: return "Pause";
    case VK_RCONTROL: return "ControlRight";
    case VK_RMENU: return "AltRight";
    case VK_LWIN: return "MetaLeft";
    case VK_RWIN: return "MetaRight";
    case VK_APPS: return "ContextMenu";
    default: return nullptr;
    }
}

// VK -> named `key` for keys that never produce a character. Character
// keys stay unmapped here and go through the layout (ToUnicodeEx).
const char *NamedKey(UINT virtualKey) {
    switch (virtualKey) {
    case VK_RETURN: return "Enter";
    case VK_BACK: return "Backspace";
    case VK_TAB: return "Tab";
    case VK_ESCAPE: return "Escape";
    case VK_LEFT: return "ArrowLeft";
    case VK_RIGHT: return "ArrowRight";
    case VK_UP: return "ArrowUp";
    case VK_DOWN: return "ArrowDown";
    case VK_HOME: return "Home";
    case VK_END: return "End";
    case VK_PRIOR: return "PageUp";
    case VK_NEXT: return "PageDown";
    case VK_INSERT: return "Insert";
    case VK_DELETE: return "Delete";
    case VK_APPS: return "ContextMenu";
    case VK_SNAPSHOT: return "PrintScreen";
    case VK_PAUSE: return "Pause";
    // Numpad 5 with NumLock off (the contract keys this by `key`, not
    // `code`).
    case VK_CLEAR: return "Clear";
    case VK_F1: return "F1";
    case VK_F2: return "F2";
    case VK_F3: return "F3";
    case VK_F4: return "F4";
    case VK_F5: return "F5";
    case VK_F6: return "F6";
    case VK_F7: return "F7";
    case VK_F8: return "F8";
    case VK_F9: return "F9";
    case VK_F10: return "F10";
    case VK_F11: return "F11";
    case VK_F12: return "F12";
    case VK_F13: return "F13";
    case VK_F14: return "F14";
    case VK_F15: return "F15";
    case VK_F16: return "F16";
    case VK_F17: return "F17";
    case VK_F18: return "F18";
    case VK_F19: return "F19";
    case VK_F20: return "F20";
    case VK_F21: return "F21";
    case VK_F22: return "F22";
    case VK_F23: return "F23";
    case VK_F24: return "F24";
    default: return "";
    }
}

// The control character a named key's keyIgnoringModifiers carries, as the
// contract gives it; the other named keys carry their name there too.
const char *ControlCharacter(UINT virtualKey) {
    switch (virtualKey) {
    case VK_TAB: return "\t";
    case VK_RETURN: return "\r";
    case VK_ESCAPE: return "\x1b";
    case VK_BACK: return "\x7f";
    default: return nullptr;
    }
}

// ToUnicodeEx with bit 2 set: translate without touching the kernel's
// keyboard state, so a live dead-key sequence in the app is not consumed
// by our lookup (Windows 10 1607+).

constexpr UINT c_NoSideEffects = 0x4;

std::string LayoutCharacter(UINT virtualKey, UINT scanCode,
                            const BYTE *keyState, HKL layout,
                            bool *isDeadKey) {
    wchar_t buffer[8] = {};
    int produced = ToUnicodeEx(virtualKey, scanCode, keyState, buffer, 8,
                               c_NoSideEffects, layout);
    if (isDeadKey != nullptr) {
        *isDeadKey = produced < 0;
    }
    if (produced <= 0) {
        return {};
    }
    // Control characters come back for Ctrl+letter; the web `key` is the
    // layout character, so retranslate without Ctrl below instead — the
    // caller handles that. Filter the raw C0 output here.
    if (produced == 1 && buffer[0] < 0x20) {
        return {};
    }
    return Narrow(std::wstring_view(buffer, static_cast<size_t>(produced)));
}

} // namespace

WebKeyEvent TranslateKeyEvent(WPARAM wparam, LPARAM lparam) {
    WebKeyEvent event;
    const UINT virtualKey = static_cast<UINT>(wparam);
    UINT scanCode = (static_cast<UINT>(lparam) >> 16) & 0xFF;
    bool extended = (lparam & (1 << 24)) != 0;
    event.repeat = (lparam & (1 << 30)) != 0;

    // Some hosts hand TSF a key event with the virtual key alone and
    // leave the scan code zero; recover the physical position from the
    // virtual key so `code` still identifies the key.
    const char *recoveredCode = nullptr;
    if (scanCode == 0) {
        recoveredCode = ExtendedVirtualKeyCode(virtualKey);
        if (recoveredCode == nullptr) {
            scanCode = MapVirtualKeyW(virtualKey, MAPVK_VK_TO_VSC) & 0xFF;
        }
    }

    event.code = recoveredCode != nullptr ? recoveredCode
                 : extended               ? ExtendedCode(scanCode)
                                          : BaseCode(scanCode);

    event.shiftKey = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    event.ctrlKey = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    event.altKey = (GetKeyState(VK_MENU) & 0x8000) != 0;
    event.metaKey = ((GetKeyState(VK_LWIN) | GetKeyState(VK_RWIN)) & 0x8000) != 0;
    event.capsLock = (GetKeyState(VK_CAPITAL) & 0x1) != 0;
    event.numLock = (GetKeyState(VK_NUMLOCK) & 0x1) != 0;

    // W3C KeyboardEvent.location by physical position. The left/right
    // values belong to modifier keys, which never reach engines.
    event.location = event.code.starts_with("Numpad") ? 3 : 0;

    // `key`: named keys first, then the layout's character.
    if (const char *named = NamedKey(virtualKey); named[0] != '\0') {
        event.key = named;
        const char *control = ControlCharacter(virtualKey);
        event.keyIgnoringModifiers = control != nullptr ? control : named;
        return event;
    }

    HKL layout = GetKeyboardLayout(0);
    BYTE keyState[256] = {};
    GetKeyboardState(keyState);

    bool isDeadKey = false;
    event.key =
        LayoutCharacter(virtualKey, scanCode, keyState, layout, &isDeadKey);
    if (isDeadKey) {
        event.key = "Dead";
    }

    // keyIgnoringModifiers: Ctrl/Alt stripped, Shift preserved — the
    // contract semantics (Ctrl+A still reads as "a").
    if (event.ctrlKey || event.altKey) {
        BYTE plainState[256] = {};
        // Only Shift and the lock states carry over.
        plainState[VK_SHIFT] = keyState[VK_SHIFT];
        plainState[VK_LSHIFT] = keyState[VK_LSHIFT];
        plainState[VK_RSHIFT] = keyState[VK_RSHIFT];
        plainState[VK_CAPITAL] = keyState[VK_CAPITAL];
        plainState[VK_NUMLOCK] = keyState[VK_NUMLOCK];
        bool plainDead = false;
        event.keyIgnoringModifiers = LayoutCharacter(
            virtualKey, scanCode, plainState, layout, &plainDead);
        if (event.key.empty() && !plainDead) {
            // Ctrl combos yield no character above; the contract's `key`
            // still carries the base character (web behavior).
            event.key = event.keyIgnoringModifiers;
        }
    } else {
        event.keyIgnoringModifiers = event.key;
    }
    // A key with neither a name nor a character, such as an IME or media
    // key; keyIgnoringModifiers is empty then as well.
    if (event.key.empty()) {
        event.key = "Unidentified";
        event.keyIgnoringModifiers = event.key;
    }
    return event;
}

} // namespace MacishType::Windows
