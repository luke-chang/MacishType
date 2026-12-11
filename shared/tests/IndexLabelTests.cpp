// Self-test for the index-label keystroke rule and the associated-mode
// selection keys.

#include <optional>
#include <string>

#include "Checks.h"
#include "MacishType/IndexLabels.h"

using MacishType::indexLabelPositionForCharacter;
using MacishType::indexLabelPositionForKey;
using MacishType::WebKeyEvent;

namespace {

// The fields withAssociatedSelectionKeys touches, as hosts name them.
struct Configuration {
    std::string indexLabels;
    int pageSize;
    bool indexLabelDigitsRequireShift;
    bool handleNavigationKeys;
};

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

    using MacishType::AssociatedIndexLabels;
    using MacishType::AssociatedSelectionKeys;
    using MacishType::associatedSelectionKeysName;
    using MacishType::parseAssociatedIndexLabels;
    using MacishType::parseAssociatedSelectionKeys;
    checks.expect(parseAssociatedSelectionKeys("followEngine") ==
                      AssociatedSelectionKeys::FollowEngine,
                  "followEngine parses");
    checks.expect(parseAssociatedSelectionKeys("shiftNumbers") ==
                      AssociatedSelectionKeys::ShiftNumbers,
                  "shiftNumbers parses as a setting");
    checks.expect(!parseAssociatedSelectionKeys("Numbers"),
                  "a setting matches case-sensitively");
    checks.expect(associatedSelectionKeysName(
                      AssociatedSelectionKeys::ShiftNumbers) == "shiftNumbers",
                  "shiftNumbers is stored by its name");
    for (AssociatedSelectionKeys setting :
         {AssociatedSelectionKeys::FollowEngine,
          AssociatedSelectionKeys::Numbers,
          AssociatedSelectionKeys::ShiftNumbers}) {
        checks.expect(parseAssociatedSelectionKeys(
                          associatedSelectionKeysName(setting)) == setting,
                      "a setting's stored name parses back to it");
    }
    checks.expect(parseAssociatedIndexLabels("numbers") ==
                      AssociatedIndexLabels::Numbers,
                  "numbers parses as a declaration");
    checks.expect(parseAssociatedIndexLabels("inherit") ==
                      AssociatedIndexLabels::Inherit,
                  "inherit parses");
    checks.expect(!parseAssociatedIndexLabels("followEngine"),
                  "a setting is no declaration");

    auto expectAssociated =
        [&checks](AssociatedSelectionKeys setting,
                  std::optional<AssociatedIndexLabels> declaration,
                  int pageSize, bool engineRequiresShift, const char *labels,
                  int expectedPageSize, bool requireShift, const char *what) {
            Configuration config = MacishType::withAssociatedSelectionKeys(
                Configuration{"asdfghjkl;", pageSize, engineRequiresShift,
                              false},
                setting, declaration, "");
            checks.expect(config.indexLabels == labels &&
                              config.pageSize == expectedPageSize &&
                              config.indexLabelDigitsRequireShift ==
                                  requireShift,
                          what);
        };
    expectAssociated(AssociatedSelectionKeys::Numbers,
                     AssociatedIndexLabels::Inherit, 12, true, "1234567890",
                     10, false,
                     "a setting of numbers overrides inherit and Shift");
    expectAssociated(AssociatedSelectionKeys::ShiftNumbers,
                     AssociatedIndexLabels::Numbers, 6, false, "1234567890",
                     6, true,
                     "a setting of Shift + numbers overrides numbers");
    expectAssociated(AssociatedSelectionKeys::FollowEngine,
                     AssociatedIndexLabels::Numbers, 12, true, "1234567890",
                     10, false, "following numbers caps the page at ten");
    expectAssociated(AssociatedSelectionKeys::FollowEngine,
                     AssociatedIndexLabels::ShiftNumbers, 9, false,
                     "1234567890", 9, true,
                     "following shiftNumbers takes Shift");
    expectAssociated(AssociatedSelectionKeys::FollowEngine,
                     AssociatedIndexLabels::Inherit, 12, true, "asdfghjkl;",
                     12, true,
                     "following inherit keeps the engine's labels and Shift");
    expectAssociated(AssociatedSelectionKeys::FollowEngine, std::nullopt, 12,
                     true, "1234567890", 10, false,
                     "an engine declaring nothing gets numbers");

    // A table's leading code characters keep the keys that type them.
    auto conflicted = [](AssociatedSelectionKeys setting,
                         std::optional<AssociatedIndexLabels> declaration,
                         const char *leadingCodeKeys) {
        return MacishType::withAssociatedSelectionKeys(
            Configuration{"asdfghjkl;'", 11, false, false}, setting,
            declaration, leadingCodeKeys);
    };
    Configuration letters = conflicted(AssociatedSelectionKeys::FollowEngine,
                                       std::nullopt, "fan");
    checks.expect(letters.indexLabels == "1234567890" &&
                      !letters.indexLabelDigitsRequireShift,
                  "codes that begin with letters leave the digits plain");
    Configuration digit = conflicted(AssociatedSelectionKeys::FollowEngine,
                                     AssociatedIndexLabels::Numbers, "1a");
    checks.expect(digit.indexLabels == "1234567890" && digit.pageSize == 10 &&
                      digit.indexLabelDigitsRequireShift,
                  "a code that begins with a digit puts the digits on Shift");
    Configuration both = conflicted(AssociatedSelectionKeys::FollowEngine,
                                    std::nullopt, "1!");
    checks.expect(both.indexLabels.empty() && both.pageSize == 11 &&
                      both.handleNavigationKeys &&
                      !both.indexLabelDigitsRequireShift,
                  "codes on both digit rows leave the window without labels");
    Configuration shifted = conflicted(AssociatedSelectionKeys::FollowEngine,
                                       AssociatedIndexLabels::ShiftNumbers,
                                       "!");
    checks.expect(shifted.indexLabels.empty() && shifted.handleNavigationKeys,
                  "a declared Shift row that begins codes drops the labels");
    Configuration inherited = conflicted(
        AssociatedSelectionKeys::FollowEngine, AssociatedIndexLabels::Inherit,
        "1!");
    checks.expect(inherited.indexLabels == "asdfghjkl;'" &&
                      inherited.pageSize == 11 &&
                      !inherited.handleNavigationKeys,
                  "inherit keeps the engine's labels whatever codes begin");
    Configuration forcedNumbers =
        conflicted(AssociatedSelectionKeys::Numbers, std::nullopt, "1!");
    checks.expect(forcedNumbers.indexLabels == "1234567890" &&
                      !forcedNumbers.indexLabelDigitsRequireShift,
                  "a setting of numbers ignores the codes");
    Configuration forcedShift =
        conflicted(AssociatedSelectionKeys::ShiftNumbers, std::nullopt, "1!");
    checks.expect(forcedShift.indexLabels == "1234567890" &&
                      forcedShift.indexLabelDigitsRequireShift,
                  "a setting of Shift + numbers ignores the codes");
}
