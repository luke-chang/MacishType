#include "../MacishTypeHost/EngineNoticePolicy.h"
#include "Checks.h"

#include <string>

namespace MacishType::Windows {

namespace {

using Kind = EngineNoticeKind;
using Action = EngineNoticeAction;
using namespace std::chrono_literals;

void TestWanted(Checks &checks) {
    for (Kind kind : {Kind::Added, Kind::Updated, Kind::UpdateWaits,
                      Kind::LoadFailed, Kind::Removed}) {
        checks.Expect(EngineNoticeWanted(kind, true),
                      "every notification goes out for an engine turned on");
    }
    checks.Expect(EngineNoticeWanted(Kind::Added, false),
                  "an engine turned off is announced as it turns up");
    checks.Expect(EngineNoticeWanted(Kind::Removed, false),
                  "an engine turned off is announced as it goes");
    checks.Expect(!EngineNoticeWanted(Kind::Updated, false),
                  "the changes of an engine turned off are left out");
    checks.Expect(!EngineNoticeWanted(Kind::UpdateWaits, false),
                  "off: no wait for a reload is announced");
    checks.Expect(!EngineNoticeWanted(Kind::LoadFailed, false),
                  "off: no failure is announced");
}

void TestButtonsAndPresses(Checks &checks) {
    checks.Expect(EngineNoticeButton(Kind::Added, false) == Action::Enable,
                  "a new engine turned off offers to turn it on");
    checks.Expect(!EngineNoticeButton(Kind::Added, true),
                  "a new engine already on has no button");
    checks.Expect(EngineNoticeButton(Kind::UpdateWaits, true) ==
                      Action::Reload,
                  "a wait for a reload offers the reload");
    checks.Expect(!EngineNoticeButton(Kind::Updated, true) &&
                      !EngineNoticeButton(Kind::LoadFailed, true) &&
                      !EngineNoticeButton(Kind::Removed, true),
                  "the others have no button");
    checks.Expect(EngineNoticeOpensSettings(Kind::Added) &&
                      EngineNoticeOpensSettings(Kind::UpdateWaits) &&
                      EngineNoticeOpensSettings(Kind::LoadFailed),
                  "a press opens the settings where there is more to do");
    checks.Expect(!EngineNoticeOpensSettings(Kind::Updated) &&
                      !EngineNoticeOpensSettings(Kind::Removed),
                  "a press on news needing nothing only dismisses it");
}

void TestQuiet(Checks &checks) {
    checks.Expect(EngineNoticeQuiet(Kind::Updated, Kind::Updated, 1s),
                  "the same news again at once goes in quietly");
    checks.Expect(!EngineNoticeQuiet(Kind::Updated, Kind::Updated, 3s),
                  "the same news later shows again");
    checks.Expect(!EngineNoticeQuiet(Kind::LoadFailed, Kind::Updated, 0s),
                  "a failure right after an update shows");
}

void TestTags(Checks &checks) {
    std::wstring tag = EngineNoticeTag("js:example");
    checks.Expect(tag.size() == 16, "a tag is 16 characters");
    checks.Expect(tag == EngineNoticeTag("js:example"),
                  "an engine keeps its tag");
    checks.Expect(tag != EngineNoticeTag("js:example2"),
                  "engines have tags of their own");
    checks.Expect(EngineNoticeTag(std::string(255, 'x')).size() == 16,
                  "the longest id still makes a tag Windows reads back");
}

} // namespace

void TestEngineNoticePolicy(Checks &checks) {
    TestWanted(checks);
    TestButtonsAndPresses(checks);
    TestQuiet(checks);
    TestTags(checks);
}

} // namespace MacishType::Windows
