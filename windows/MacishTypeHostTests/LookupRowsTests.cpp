#include "../Common/JsonReader.h"
#include "../MacishTypeHost/LookupRows.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

using Texts = std::vector<std::string>;

constexpr size_t c_Plenty = 64 * 1024;

// The reply's fields as an object, from the rows `codesOf` gives.
JsonValue Rows(
    Checks &checks, const Texts &characters, size_t from, size_t limit,
    const std::function<std::vector<ReverseCode>(const std::string &)> &codesOf,
    const std::function<bool()> &timeUp = [] { return false; }) {
    std::string json = "{";
    AppendLookupRows(json, characters, from, codesOf, limit, timeUp);
    json += '}';
    JsonValue parsed;
    checks.Expect(ParseJson(json, &parsed) && parsed.Field("rows") != nullptr,
                  "the rows read back as JSON");
    return parsed;
}

void TestRows(Checks &checks) {
    auto codesOf = [](const std::string &character) {
        return character == "a" ? std::vector<ReverseCode>()
                                : std::vector<ReverseCode>{
                                      {"6v\"", ""}, {"6v+5", "簡碼"}};
    };
    JsonValue reply = Rows(checks, {"字", "a"}, 0, c_Plenty, codesOf);
    const std::vector<JsonValue> &rows = reply.Field("rows")->items;
    checks.Expect(rows.size() == 2 && rows[0].StringField("text") == "字" &&
                      rows[1].StringField("text") == "a",
                  "each character gets its row, in order");
    const std::vector<JsonValue> &codes = rows[0].Field("codes")->items;
    checks.Expect(codes.size() == 2 && codes[0].StringField("code") == "6v\"" &&
                      codes[0].Field("annotation") == nullptr &&
                      codes[1].StringField("annotation") == "簡碼",
                  "a code comes as the engine gave it, its annotation only "
                  "where there is one");
    checks.Expect(rows[1].Field("codes")->items.empty(),
                  "a character without codes keeps its row");
    checks.Expect(reply.Field("next") == nullptr,
                  "a reply with room for every row has no next");
    checks.Expect(Rows(checks, {"字"}, 5, c_Plenty, codesOf)
                      .Field("rows")
                      ->items.empty(),
                  "nothing is left past the end");
}

void TestPaging(Checks &checks) {
    const Texts characters = {"a", "b", "c", "d", "e"};
    auto codesOf = [](const std::string &character) {
        return std::vector<ReverseCode>(4, {character + "-code", ""});
    };
    Texts seen;
    size_t replies = 0;
    size_t from = 0;
    for (;;) {
        JsonValue reply = Rows(checks, characters, from, 260, codesOf);
        ++replies;
        for (const JsonValue &row : reply.Field("rows")->items) {
            seen.push_back(row.StringField("text"));
            checks.Expect(row.Field("codes")->items.size() == 4,
                          "a row that moves on takes all its codes along");
        }
        if (reply.Field("next") == nullptr || replies > characters.size()) {
            break;
        }
        from = reply.Uint32Field("next");
    }
    checks.Expect(seen == characters && replies > 1,
                  "pages carry every row once, in order");
}

void TestTimeUp(Checks &checks) {
    const Texts characters = {"a", "b", "c"};
    auto codesOf = [](const std::string &character) {
        return std::vector<ReverseCode>{{character, ""}};
    };
    JsonValue late =
        Rows(checks, characters, 0, c_Plenty, codesOf, [] { return true; });
    checks.Expect(late.Field("rows")->items.size() == 1 &&
                      late.Uint32Field("next") == 1,
                  "a reply out of time still moves on by a row");
    int asked = 0;
    JsonValue reply = Rows(checks, characters, 1, c_Plenty, codesOf,
                           [&asked] { return ++asked > 1; });
    checks.Expect(reply.Field("rows")->items.size() == 2 &&
                      reply.Field("next") == nullptr,
                  "a reply in time carries every row");
}

void TestOversizeRow(Checks &checks) {
    auto codesOf = [](const std::string &) {
        return std::vector<ReverseCode>(50, {"0123456789", ""});
    };
    JsonValue reply = Rows(checks, {"a", "b"}, 0, 300, codesOf);
    const std::vector<JsonValue> &rows = reply.Field("rows")->items;
    checks.Expect(rows.size() == 1 && reply.Uint32Field("next") == 1,
                  "a row too large for a reply still moves it on");
    size_t codes = rows.empty() ? 0 : rows[0].Field("codes")->items.size();
    checks.Expect(codes > 0 && codes < 50,
                  "a row too large for a reply keeps its first codes");
}

} // namespace

void TestLookupRows(Checks &checks) {
    TestRows(checks);
    TestPaging(checks);
    TestTimeUp(checks);
    TestOversizeRow(checks);
}

} // namespace MacishType::Windows
