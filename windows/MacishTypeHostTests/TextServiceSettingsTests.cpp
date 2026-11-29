#include "../Common/TextServiceSettings.h"
#include "Checks.h"

namespace MacishType::Windows {

void TestTextServiceSettings(Checks &checks) {
    checks.Expect(ParseAlphanumericModeKey(L"none") ==
                      AlphanumericModeKey::None,
                  "none turns the key off");
    checks.Expect(ParseAlphanumericModeKey(L"shift") ==
                      AlphanumericModeKey::Shift,
                  "shift picks Shift");
    checks.Expect(ParseAlphanumericModeKey(L"leftShift") ==
                          AlphanumericModeKey::LeftShift &&
                      ParseAlphanumericModeKey(L"rightShift") ==
                          AlphanumericModeKey::RightShift,
                  "leftShift and rightShift pick one side");
    checks.Expect(ParseAlphanumericModeKey(L"capsLock") ==
                      AlphanumericModeKey::CapsLock,
                  "capsLock picks Caps Lock");
    for (AlphanumericModeKey choice :
         {AlphanumericModeKey::None, AlphanumericModeKey::Shift,
          AlphanumericModeKey::LeftShift, AlphanumericModeKey::RightShift,
          AlphanumericModeKey::CapsLock}) {
        checks.Expect(ParseAlphanumericModeKey(AlphanumericModeKeyName(
                          choice)) == choice,
                      "every choice is written as a name that reads back");
    }

    using Key = AlphanumericModeKey;
    checks.Expect(ShiftTapSwitches(Key::Shift, ShiftSide::Left) &&
                      ShiftTapSwitches(Key::Shift, ShiftSide::Right),
                  "shift takes either Shift key");
    checks.Expect(ShiftTapSwitches(Key::LeftShift, ShiftSide::Left) &&
                      !ShiftTapSwitches(Key::LeftShift, ShiftSide::Right),
                  "leftShift takes the left one only");
    checks.Expect(ShiftTapSwitches(Key::RightShift, ShiftSide::Right) &&
                      !ShiftTapSwitches(Key::RightShift, ShiftSide::Left),
                  "rightShift takes the right one only");
    checks.Expect(ShiftTapSwitches(Key::LeftShift, ShiftSide::Unknown) &&
                      ShiftTapSwitches(Key::RightShift, ShiftSide::Unknown),
                  "a key of unknown side counts as either");
    checks.Expect(!ShiftTapSwitches(Key::None, ShiftSide::Left) &&
                      !ShiftTapSwitches(Key::None, ShiftSide::Unknown),
                  "none takes no key");
    checks.Expect(!ShiftTapSwitches(Key::CapsLock, ShiftSide::Left) &&
                      !ShiftTapSwitches(Key::CapsLock, ShiftSide::Unknown),
                  "capsLock takes no Shift key");
    checks.Expect(!ParseAlphanumericModeKey(L"Shift") &&
                      !ParseAlphanumericModeKey(L"capslock") &&
                      !ParseAlphanumericModeKey(L""),
                  "other spellings name no choice");
    checks.Expect(TextServiceSettings().alphanumericModeKey ==
                      AlphanumericModeKey::Shift,
                  "Shift is the default");
    checks.Expect(TextServiceSettings().shiftSpaceTogglesFullwidth,
                  "Shift + Space toggles full-width by default");
    checks.Expect(!TextServiceSettings().ctrlShiftCyclesEngines,
                  "Ctrl+Shift switches engines only once turned on");
}

} // namespace MacishType::Windows
