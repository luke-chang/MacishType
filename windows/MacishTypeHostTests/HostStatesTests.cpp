#include "../MacishTypeSettings/HostStates.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

void TestReply(Checks &checks) {
    std::optional<HostStates> states = ParseHostStates(
        R"({"ok":true,"requests":{"js:broken":3,"JS:Other":1},)"
        R"("engines":[{"id":"example","state":"loaded"},)"
        R"({"id":"js:edited","state":"stale"},)"
        R"({"id":"js:broken","state":"failed","error":"bad\nat x"}]})");
    checks.Expect(states.has_value(), "a reply parses");
    if (!states) {
        return;
    }
    checks.Expect(states->requests.size() == 2 &&
                      states->requests.at(L"js:broken") == 3 &&
                      states->requests.at(L"JS:Other") == 1,
                  "the counters keep their names as stored");
    checks.Expect(states->requests.contains(L"js:other"),
                  "a counter's name matches whatever its case");
    checks.Expect(states->engines.at(L"example").state == LoadState::Loaded,
                  "a loaded engine");
    checks.Expect(states->engines.at(L"js:edited").state == LoadState::Stale,
                  "a stale engine");
    checks.Expect(states->engines.contains(L"JS:Edited"),
                  "an engine's id matches whatever its case");
    checks.Expect(states->engines.at(L"js:broken") ==
                      EngineLoad{LoadState::Failed, L"bad\nat x"},
                  "a failed engine and why");
}

void TestOddReplies(Checks &checks) {
    checks.Expect(!ParseHostStates(R"({"ok":false,"error":"denied"})"),
                  "a refusal is no reply");
    checks.Expect(!ParseHostStates("not json"), "nor is garbage");
    std::optional<HostStates> states = ParseHostStates(
        R"({"ok":true,"requests":{"a":-1,"b":"2","c":9007199254740992,)"
        R"("d":9007199254740991},"engines":[{"id":"x","state":"sleeping"},)"
        R"({"id":"y","state":"failed"},{"id":"z","state":"loaded",)"
        R"("error":"ignored"}]})");
    checks.Expect(states.has_value(), "odd entries still parse");
    if (!states) {
        return;
    }
    checks.Expect(states->requests.size() == 1 &&
                      states->requests.at(L"d") == 9007199254740991,
                  "only counters a JSON number holds exactly count");
    checks.Expect(!states->engines.contains(L"x"), "an unknown state is out");
    checks.Expect(states->engines.at(L"y") == EngineLoad{LoadState::Failed},
                  "a failure without a reason");
    checks.Expect(states->engines.at(L"z").error.empty(),
                  "only a failure carries a reason");
    std::optional<HostStates> empty = ParseHostStates(R"({"ok":true})");
    checks.Expect(empty && empty->engines.empty() && empty->requests.empty(),
                  "a reply with nothing in it");
}

} // namespace

void TestHostStates(Checks &checks) {
    TestReply(checks);
    TestOddReplies(checks);
}

} // namespace MacishType::Windows
