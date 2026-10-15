// Self-test for the index-label keystroke rule.

#include <optional>

#include "Checks.h"
#include "MacishType/IndexLabels.h"

using MacishType::indexLabelPositionForCharacter;
using MacishType::indexLabelPositionForKey;
using MacishType::WebKeyEvent;

namespace {

WebKeyEvent keyEvent(const char *key, const char *code, bool shift = false) {
    WebKeyEvent event;
    event.key = key;
    event.code = code;
    event.shiftKey = shift;
    return event;
}

} // namespace

void testIndexLabels(Checks &checks) {
    auto expect = [&checks](const WebKeyEvent &event, const char *labels,
                            int pageSize, bool requireShift,
                            std::optional<int> expected, const char *what) {
        checks.expect(indexLabelPositionForKey(event, labels, pageSize,
                                               requireShift) == expected,
                      what);
    };

    expect(keyEvent("d", "KeyD"), "asdfg", 5, false, 2,
           "a typed character selects its label");
    expect(keyEvent("g", "KeyG"), "asdfg", 3, false, std::nullopt,
           "labels past pageSize do not select");
    expect(keyEvent("x", "KeyX"), "asdfg", 5, false, std::nullopt,
           "a character with no label does not select");
    expect(keyEvent(" ", "Space"), "a sd", 4, false, std::nullopt,
           "space never selects a blank slot");
    expect(keyEvent("Enter", "Enter"), "asdfg", 5, false, std::nullopt,
           "named keys are not label characters");
    expect(keyEvent("\xC3\xA9", "KeyE"), "asdfg", 5, false, std::nullopt,
           "a multi-byte character is not a label character");

    WebKeyEvent ctrl = keyEvent("a", "KeyA");
    ctrl.ctrlKey = true;
    WebKeyEvent alt = keyEvent("a", "KeyA");
    alt.altKey = true;
    WebKeyEvent meta = keyEvent("a", "KeyA");
    meta.metaKey = true;
    expect(ctrl, "asdfg", 5, false, std::nullopt, "Ctrl keeps a key out");
    expect(alt, "asdfg", 5, false, std::nullopt, "Alt keeps a key out");
    expect(meta, "asdfg", 5, false, std::nullopt, "Meta keeps a key out");

    const char *digits = "1234567890";
    expect(keyEvent("1", "Digit1"), digits, 10, false, 0,
           "a plain digit selects without the requirement");
    expect(keyEvent("0", "Numpad0"), digits, 10, false, 9,
           "a keypad digit selects without the requirement");
    expect(keyEvent("1", "Digit1"), digits, 10, true, std::nullopt,
           "a plain digit key does not select under the requirement");
    expect(keyEvent("!", "Digit1", true), digits, 10, true, 0,
           "Shift + a digit key selects its digit under the requirement");
    expect(keyEvent("End", "Numpad1", true), digits, 10, true, 0,
           "Shift + a keypad key selects its digit whatever it types");
    expect(keyEvent("3", "Numpad3"), digits, 10, true, std::nullopt,
           "a plain keypad key does not select under the requirement");
    expect(keyEvent("1", ""), digits, 10, true, std::nullopt,
           "a typed digit never selects under the requirement");
    expect(keyEvent("a", "KeyA"), "12345asdf", 9, true, 5,
           "non-digit labels keep character matching under the requirement");
    expect(keyEvent("!", "Digit1", true), "!@#123", 6, true, 3,
           "Shift + a digit key selects its digit, not what it types");
    expect(keyEvent("!", "Slash"), "!@#123", 6, true, 0,
           "a symbol typed off the digit keys still selects its label");

    auto expectCharacter = [&checks](const char *character, bool requireShift,
                                     std::optional<int> expected,
                                     const char *what) {
        checks.expect(indexLabelPositionForCharacter(character, "a1b2 ", 5,
                                                     requireShift) == expected,
                      what);
    };
    expectCharacter("b", false, 2, "a character selects its label");
    expectCharacter("1", false, 1, "a digit character selects its label");
    expectCharacter("1", true, std::nullopt,
                    "a digit character never selects under the requirement");
    expectCharacter(" ", false, std::nullopt,
                    "a space character never selects a blank slot");
    expectCharacter("", false, std::nullopt,
                    "an empty character selects nothing");
    expectCharacter("ab", false, std::nullopt,
                    "more than one character selects nothing");
}
