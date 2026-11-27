#include "../Common/WebKeyEvent.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

WebKeyEvent Space() {
    WebKeyEvent event;
    event.key = " ";
    event.code = "Space";
    event.keyIgnoringModifiers = " ";
    event.shiftKey = true;
    return event;
}

} // namespace

void TestFullwidthToggle(Checks &checks) {
    checks.Expect(IsFullwidthToggle(Space()), "Shift + Space toggles");

    WebKeyEvent plain = Space();
    plain.shiftKey = false;
    checks.Expect(!IsFullwidthToggle(plain), "Space alone does not");

    WebKeyEvent withCtrl = Space();
    withCtrl.ctrlKey = true;
    WebKeyEvent withAlt = Space();
    withAlt.altKey = true;
    WebKeyEvent withMeta = Space();
    withMeta.metaKey = true;
    checks.Expect(!IsFullwidthToggle(withCtrl) &&
                      !IsFullwidthToggle(withAlt) &&
                      !IsFullwidthToggle(withMeta),
                  "nor does it with Ctrl, Alt, or Meta also held");

    WebKeyEvent letter = Space();
    letter.key = "A";
    letter.code = "KeyA";
    letter.keyIgnoringModifiers = "A";
    checks.Expect(!IsFullwidthToggle(letter), "Shift with another key does not");
}

} // namespace MacishType::Windows
