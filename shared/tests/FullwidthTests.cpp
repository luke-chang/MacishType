// Self-test for the full-width form of a typed key.

#include <optional>
#include <string>
#include <utility>

#include "Checks.h"
#include "MacishType/Fullwidth.h"

using MacishType::fullwidthTextFor;
using MacishType::WebKeyEvent;

namespace {

WebKeyEvent keyEvent(std::string key) {
    WebKeyEvent event;
    event.key = std::move(key);
    return event;
}

} // namespace

void testFullwidth(Checks &checks) {
    auto expect = [&checks](const WebKeyEvent &event,
                            std::optional<std::string> expected,
                            const char *what) {
        checks.expect(fullwidthTextFor(event) == expected, what);
    };

    expect(keyEvent(" "), "　", "space becomes the ideographic space");
    expect(keyEvent("!"), "！", "U+0021 is the first shifted character");
    expect(keyEvent("~"), "～", "U+007E is the last shifted character");
    expect(keyEvent("a"), "ａ", "a letter shifts by 0xFEE0");
    expect(keyEvent("-"), "－", "hyphen-minus shifts like the rest");
    expect(keyEvent("."), "．", "full stop shifts like the rest");
    expect(keyEvent("\x1F"), std::nullopt, "U+001F has no full-width form");
    expect(keyEvent("\x7F"), std::nullopt, "DEL has no full-width form");

    WebKeyEvent shifted = keyEvent("A");
    shifted.shiftKey = true;
    expect(shifted, "Ａ", "Shift converts the shifted character");

    WebKeyEvent control = keyEvent("a");
    control.ctrlKey = true;
    expect(control, std::nullopt, "Ctrl makes a shortcut");
    WebKeyEvent alt = keyEvent("a");
    alt.altKey = true;
    expect(alt, std::nullopt, "Alt makes a shortcut");
    WebKeyEvent meta = keyEvent("a");
    meta.metaKey = true;
    expect(meta, std::nullopt, "Meta makes a shortcut");

    WebKeyEvent keypad = keyEvent("1");
    keypad.code = "Numpad1";
    keypad.location = 3;
    expect(keypad, "１", "a keypad digit converts like any digit");

    expect(keyEvent("Enter"), std::nullopt, "a named key has none");
    expect(keyEvent("é"), std::nullopt, "a non-ASCII character has none");
    expect(keyEvent(""), std::nullopt, "an empty key has none");
}
