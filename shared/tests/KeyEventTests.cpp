// Self-test for the key event helpers.

#include <optional>
#include <string_view>

#include "Checks.h"
#include "MacishType/WebKeyEvent.h"

using MacishType::isEscapeLikeKey;
using MacishType::navigationDirection;
using MacishType::navigationKeyName;
using MacishType::WebKeyEvent;

namespace {

WebKeyEvent keyEvent(const char *key, const char *code) {
    WebKeyEvent event;
    event.key = key;
    event.code = code;
    return event;
}

} // namespace

void testKeyEvents(Checks &checks) {
    checks.expect(isEscapeLikeKey(keyEvent("Escape", "Escape")),
                  "Escape is Escape-like");
    checks.expect(isEscapeLikeKey(keyEvent("Clear", "NumLock")) &&
                      isEscapeLikeKey(keyEvent("Clear", "Numpad5")),
                  "keypad Clear is Escape-like wherever it sits");
    checks.expect(!isEscapeLikeKey(keyEvent("5", "Numpad5")),
                  "keypad 5 with NumLock on is no Clear");

    auto expect = [&checks](const char *key, const char *code,
                            std::optional<std::string_view> expected,
                            const char *what) {
        checks.expect(navigationDirection(keyEvent(key, code)) == expected,
                      what);
    };
    expect("PageDown", "PageDown", "pageDown",
           "a navigation key goes by its key");
    expect("PageDown", "Numpad3", "pageDown",
           "a keypad key with NumLock off goes by the key it names");
    expect("Home", "Numpad7", "home", "keypad Home with NumLock off");
    expect("3", "Numpad3", std::nullopt, "a keypad digit does not navigate");
    expect("Enter", "NumpadEnter", std::nullopt,
           "keypad Enter does not navigate");
    expect("Clear", "Numpad5", std::nullopt, "keypad Clear does not navigate");
    expect("ArrowLeft", "KeyH", "left",
           "a key remapped to a navigation key navigates");
    expect("a", "ArrowUp", std::nullopt,
           "a navigation key remapped away does not navigate");
    expect("", "ArrowDown", "down", "without a key, the code decides");
    expect("Unidentified", "ArrowDown", "down",
           "an unidentified key leaves it to the code");
    checks.expect(navigationKeyName(keyEvent("Tab", "KeyT")) == "Tab" &&
                      navigationKeyName(keyEvent("", "Tab")) == "Tab",
                  "a key names a navigation key, or its code without one");
}
