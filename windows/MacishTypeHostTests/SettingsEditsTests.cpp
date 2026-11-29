#include "../MacishTypeSettings/SettingsEdits.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

void TestManifestSetting(Checks &checks) {
    checks.Expect(WithManifestSetting("", "a", "1") == R"({"a":1})",
                  "a first value makes the object");
    checks.Expect(WithManifestSetting(R"({"a":1,"b":2})", "a", "3") ==
                      R"({"a":3,"b":2})",
                  "a changed value keeps its place");
    checks.Expect(WithManifestSetting(R"({"a":1,"b":2})", "a", std::nullopt) ==
                      R"({"b":2})",
                  "a default takes the key out");
    checks.Expect(WithManifestSetting(R"({"a":1})", "a", std::nullopt) == "{}",
                  "the last key out leaves an empty object");
    checks.Expect(WithManifestSetting("nope", "a", "true") == R"({"a":true})",
                  "a stored text that is no object counts as empty");
    checks.Expect(WithManifestSetting(R"({"a":1,"a":2,"b":3})", "a", "4") ==
                      R"({"a":4,"b":3})",
                  "repeats of the key fold into one");
    checks.Expect(WithManifestSetting(R"({"s":"x\"y","n":[1,0.5,{"k":null}]})",
                                      "z", "false") ==
                      R"({"s":"x\"y","n":[1,0.5,{"k":null}],"z":false})",
                  "the other keys stay as they were");
    checks.Expect(WithManifestSetting(R"({"a":1})", "b", "{bad") ==
                      R"({"a":1})",
                  "a value that is no JSON changes nothing");
}

} // namespace

void TestSettingsEdits(Checks &checks) {
    TestManifestSetting(checks);
}

} // namespace MacishType::Windows
