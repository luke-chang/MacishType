#include "../Common/JsonReader.h"
#include "../MacishTypeLookup/LookupReplies.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

using State = LookupAnswer::State;

void TestEngines(Checks &checks) {
    std::optional<LookupEngines> list = ParseLookupEngines(
        R"({"ok":true,"lastUsed":"js:b","engines":[)"
        R"({"id":"js:a","name":"甲","label":"A"},)"
        R"({"id":"js:b","name":"乙","label":"B"}]})");
    checks.Expect(list && list->engines.size() == 2 &&
                      list->lastUsed == L"js:b",
                  "the engine list reads whole");
    checks.Expect(list && list->engines[0] ==
                              LookupEngine{L"js:a", L"甲", L"A"},
                  "an engine reads with its name and badge");
    std::optional<LookupEngines> none =
        ParseLookupEngines(R"({"ok":true,"lastUsed":"","engines":[]})");
    checks.Expect(none && none->engines.empty(), "a list may be empty");
    checks.Expect(!ParseLookupEngines(R"({"ok":false,"error":"denied"})") &&
                      !ParseLookupEngines("nonsense"),
                  "a refusal is no engine list");
}

std::wstring OpenedOn(const std::string &text) {
    std::optional<LookupEngines> list = ParseLookupEngines(
        R"({"ok":true,"lastUsed":"","engines":[],"open":{"engine":"js:a",)"
        R"("text":")" + text + R"("}})");
    return list && list->open && list->open->engineId == L"js:a"
               ? list->open->text
               : L"(no opening)";
}

void TestOpening(Checks &checks) {
    std::optional<LookupEngines> none =
        ParseLookupEngines(R"({"ok":true,"lastUsed":"","engines":[]})");
    checks.Expect(none && !none->open,
                  "a window opened by hand has no opening");
    checks.Expect(OpenedOn("").empty(), "an opening may have no text");
    checks.Expect(OpenedOn("𠮷a👨\u200d👩") == L"𠮷a👨\x200D👩",
                  "characters outside the BMP and joined ones stay whole");
    checks.Expect(OpenedOn("甲\r\n乙\t丙") == L"甲  乙 丙",
                  "line breaks and tabs become spaces");
    checks.Expect(OpenedOn("\n 　甲　乙\ufffc \u2029") == L"甲　乙",
                  "what is blank at either end goes, an inner one stays");
    checks.Expect(OpenedOn(" \r\n　").empty(), "blank text is no text");
}

void TestAnswers(Checks &checks) {
    std::optional<LookupAnswer> ready = ParseLookupAnswer(
        R"({"ok":true,"state":"ready","rows":[{"text":"字","codes":[)"
        R"({"code":"6v5-4-"},{"code":"6v+5","annotation":"簡碼"}]},)"
        R"({"text":"a","codes":[]}],"next":12})");
    checks.Expect(ready && ready->state == State::Ready &&
                      ready->next == 12u && ready->rows.size() == 2,
                  "a ready answer reads its rows and where they go on");
    checks.Expect(ready && ready->rows[0].text == L"字" &&
                      ready->rows[0].codes ==
                          std::vector<LookupCode>{{L"6v5-4-", L""},
                                                  {L"6v+5", L"簡碼"}} &&
                      ready->rows[1].codes.empty(),
                  "a row reads its codes, annotated or not");
    std::optional<LookupAnswer> last =
        ParseLookupAnswer(R"({"ok":true,"state":"ready","rows":[]})");
    checks.Expect(last && !last->next && last->rows.empty(),
                  "the last page names no next");
    auto state = [](const char *json) {
        std::optional<LookupAnswer> answer = ParseLookupAnswer(json);
        return answer ? std::optional(answer->state) : std::nullopt;
    };
    checks.Expect(state(R"({"ok":true,"state":"preparing"})") ==
                          State::Preparing &&
                      state(R"({"ok":true,"state":"failed"})") ==
                          State::Failed &&
                      state(R"({"ok":false,"error":"unavailable"})") ==
                          State::Unavailable,
                  "the states without rows are told apart");
    checks.Expect(!state(R"({"ok":false,"error":"denied"})") &&
                      !state(R"({"ok":true,"state":"other"})") && !state("{"),
                  "anything else is no answer");
}

void TestRequest(Checks &checks) {
    auto textOf = [&checks](const std::wstring &text) {
        JsonValue request;
        checks.Expect(ParseJson(LookupRequest(nullptr, L"js:a", text, 7),
                                &request) &&
                          request.StringField("method") == "lookup" &&
                          request.StringField("engine") == "js:a" &&
                          request.Uint32Field("from") == 7,
                      "a request reads back as JSON");
        return request.StringField("text");
    };
    checks.Expect(textOf(L"字\"\n") == "字\"\n",
                  "a short text goes along as it is");
    // 4095 units, then a pair the limit would split.
    std::wstring longText(4095, L'a');
    longText += L"\xD83D\xDE00";
    checks.Expect(textOf(longText) == std::string(4095, 'a'),
                  "a long text is cut between characters");
}

} // namespace

void TestLookupReplies(Checks &checks) {
    TestEngines(checks);
    TestOpening(checks);
    TestAnswers(checks);
    TestRequest(checks);
}

} // namespace MacishType::Windows
