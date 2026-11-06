#include "../MacishTypeHost/EngineOrder.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

using Ids = std::vector<std::wstring>;

Ids Arranged(Ids engines, const Ids &order) {
    ArrangeByEngineOrder(engines, order,
                         [](const std::wstring &id) { return id; });
    return engines;
}

void TestRank(Checks &checks) {
    const Ids order = {L"js:array30", L"example", L"js:Array30"};
    checks.Expect(EngineOrderRank(order, L"example") == 1,
                  "an id ranks where the order names it");
    checks.Expect(EngineOrderRank(order, L"JS:ARRAY30") == 0,
                  "ids match without regard to case, at their first place");
    checks.Expect(EngineOrderRank(order, L"js:other") == order.size(),
                  "an id the order leaves out ranks past its end");
    checks.Expect(EngineOrderRank({}, L"example") == 0,
                  "an empty order ranks every id at its end");
}

void TestArrange(Checks &checks) {
    checks.Expect(Arranged({L"example", L"js:a", L"js:b"},
                           {L"js:b", L"example"}) ==
                      Ids({L"js:b", L"example", L"js:a"}),
                  "named engines lead, in the order's order");
    checks.Expect(Arranged({L"js:c", L"example", L"js:a", L"js:b"},
                           {L"js:a"}) ==
                      Ids({L"js:a", L"js:c", L"example", L"js:b"}),
                  "unnamed engines follow, keeping their order");
    checks.Expect(Arranged({L"example", L"js:a"},
                           {L"js:gone", L"JS:A", L"example", L"js:a"}) ==
                      Ids({L"js:a", L"example"}),
                  "unknown and repeated entries change nothing else");
    checks.Expect(Arranged({L"js:b", L"js:a"}, {}) == Ids({L"js:b", L"js:a"}),
                  "an empty order keeps the engines as they are");
}

void TestArrangedOrder(Checks &checks) {
    checks.Expect(ArrangedEngineOrder({L"js:a", L"js:gone", L"js:b"},
                                      {L"js:b", L"js:a", L"example"}) ==
                      Ids({L"js:b", L"js:gone", L"js:a", L"example"}),
                  "an id no engine has keeps its place");
    checks.Expect(ArrangedEngineOrder({L"JS:A", L"example"},
                                      {L"example", L"js:a"}) ==
                      Ids({L"example", L"js:a"}),
                  "ids match without regard to case");
    checks.Expect(
        ArrangedEngineOrder({L"js:a", L"js:a", L"js:x"}, {L"js:a"}) ==
            Ids({L"js:a", L"js:x"}),
        "a repeated id names one place");
    checks.Expect(ArrangedEngineOrder({}, {L"js:b", L"js:a"}) ==
                      Ids({L"js:b", L"js:a"}),
                  "an empty order takes the engines as shown");
    checks.Expect(ArrangedEngineOrder({L"js:x", L"js:y"}, {}) ==
                      Ids({L"js:x", L"js:y"}),
                  "no engines shown leaves the order as it was");
}

} // namespace

void TestEngineOrder(Checks &checks) {
    TestRank(checks);
    TestArrange(checks);
    TestArrangedOrder(checks);
}

} // namespace MacishType::Windows
