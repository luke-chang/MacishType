#include <climits>
#include <cstdint>
#include <string>

#include "../Common/JsonReader.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

bool Parses(const std::string &text) {
    JsonValue value;
    return ParseJson(text, &value);
}

bool NumberIs(const std::string &text, double expected) {
    JsonValue value;
    return ParseJson(text, &value) && value.type == JsonValue::Type::Number &&
           value.number == expected;
}

int IntOf(const std::string &number, int fallback = 7) {
    JsonValue value;
    ParseJson("{\"x\":" + number + "}", &value);
    return value.IntField("x", fallback);
}

uint32_t Uint32Of(const std::string &number, uint32_t fallback = 7) {
    JsonValue value;
    ParseJson("{\"x\":" + number + "}", &value);
    return value.Uint32Field("x", fallback);
}

void TestNumberGrammar(Checks &checks) {
    checks.Expect(NumberIs("0", 0) && NumberIs("-0", 0), "zero");
    checks.Expect(NumberIs("12", 12) && NumberIs("-12", -12), "integers");
    checks.Expect(NumberIs("1.5", 1.5) && NumberIs("-0.25", -0.25),
                  "fractions");
    checks.Expect(NumberIs("1e3", 1000) && NumberIs("1E-2", 0.01) &&
                      NumberIs("-1.25e+2", -125),
                  "exponents");
    checks.Expect(Parses("[1,-2.5,3e1]"), "numbers inside an array");
    checks.Expect(Parses("{\"x\": 4 }"), "a number before a space");

    checks.Expect(!Parses("+1"), "no leading plus");
    checks.Expect(!Parses(".5") && !Parses("-.5"), "no leading point");
    checks.Expect(!Parses("1.") && !Parses("1.e3"), "no empty fraction");
    checks.Expect(!Parses("1e") && !Parses("1e+") && !Parses("-"),
                  "no empty exponent or lone minus");
    checks.Expect(!Parses("01") && !Parses("-01"), "no leading zero");
    checks.Expect(!Parses("0x10"), "no hexadecimal");
    checks.Expect(!Parses("nan") && !Parses("NaN") && !Parses("-nan"),
                  "no NaN");
    checks.Expect(!Parses("inf") && !Parses("-inf") && !Parses("Infinity"),
                  "no infinity");
    checks.Expect(!Parses("1e999") && !Parses("-1e999"),
                  "no number past what a double holds");
    checks.Expect(!Parses("{\"x\":+1}") && !Parses("{\"x\":nan}"),
                  "the same inside an object");
}

void TestIntegerFields(Checks &checks) {
    checks.Expect(IntOf("3.9") == 3 && IntOf("-3.9") == -3,
                  "a fraction truncates");
    checks.Expect(IntOf("2147483647") == INT_MAX &&
                      IntOf("-2147483648") == INT_MIN,
                  "int takes its own range");
    checks.Expect(IntOf("2147483648") == 7 && IntOf("-2147483649") == 7 &&
                      IntOf("1e300") == 7,
                  "int falls back past its range");
    checks.Expect(IntOf("\"3\"") == 7 && IntOf("true") == 7 &&
                      IntOf("null") == 7,
                  "int falls back on other types");

    checks.Expect(Uint32Of("4294967295") == UINT32_MAX && Uint32Of("0") == 0,
                  "uint32 takes its own range");
    checks.Expect(Uint32Of("-0.5") == 0,
                  "a fraction above -1 truncates to zero");
    checks.Expect(Uint32Of("4294967296") == 7 && Uint32Of("-1") == 7,
                  "uint32 falls back past its range");

    JsonValue value;
    ParseJson("{}", &value);
    checks.Expect(value.IntField("x", 5) == 5 && value.Uint32Field("x", 6) == 6,
                  "a missing field falls back");
}

} // namespace

void TestJsonReader(Checks &checks) {
    TestNumberGrammar(checks);
    TestIntegerFields(checks);
}

} // namespace MacishType::Windows
