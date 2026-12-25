#include "../MacishTypeUI/Controls/NumberDecimals.h"

#include <cmath>
#include <limits>

#include "Checks.h"

namespace MacishType::Windows {

namespace {

void TestDecimalsShowing(Checks &checks) {
    constexpr double c_Unbounded = std::numeric_limits<double>::max();
    checks.Expect(DecimalsShowing({9, 4, 10, 1}) == 0,
                  "whole numbers show no decimals");
    checks.Expect(DecimalsShowing({0, 1.25, 0.5}) == 2,
                  "the longest number sets the decimals");
    checks.Expect(DecimalsShowing({1, -0.125}) == 3,
                  "a minus sign is not counted");
    checks.Expect(DecimalsShowing({12, -c_Unbounded, c_Unbounded, 1}) == 0,
                  "the widest bounds add no decimals");
    checks.Expect(DecimalsShowing({0.0000001}) == 7,
                  "a number JSON writes with an exponent counts in full");
    checks.Expect(DecimalsShowing({2.0 / 3}) == c_MaxDecimals,
                  "the decimals stop at the most a box shows");
    checks.Expect(
        DecimalsShowing({std::numeric_limits<double>::denorm_min()}) ==
            c_MaxDecimals,
        "the smallest number fits");
}

void TestRounding(Checks &checks) {
    checks.Expect(RoundedTo(1.26, 1) == 1.3, "a longer number rounds");
    checks.Expect(RoundedTo(2.5, 0) == 3 && RoundedTo(-2.5, 0) == -3,
                  "a half rounds away from zero");
    checks.Expect(!std::signbit(RoundedTo(-0.4, 0)) &&
                      !std::signbit(RoundedTo(-0.0, 1)),
                  "a zero is never negative");
    constexpr double c_Largest = std::numeric_limits<double>::max();
    checks.Expect(RoundedTo(c_Largest, c_MaxDecimals) == c_Largest,
                  "the largest number stays");
}

void TestFixedText(Checks &checks) {
    checks.Expect(FixedText(9, 0) == "9", "no decimals show no point");
    checks.Expect(FixedText(1, 2) == "1.00", "zeros fill up the decimals");
    checks.Expect(FixedText(0.123, 1) == "0.1", "a longer number is cut");
    checks.Expect(FixedText(-0.04, 1) == "0.0", "no minus before a zero");
    checks.Expect(FixedText(2.0 / 3, c_MaxDecimals) == "0.666666666666667",
                  "a number with more than the most decimals rounds");
    checks.Expect(FixedText(9.3, c_MaxDecimals) == "9.300000000000000",
                  "the most decimals show no more than the number has");
}

void TestStepped(Checks &checks) {
    checks.Expect(Stepped(0.5, 1, 1) == 1.5, "a whole step keeps a fraction");
    checks.Expect(Stepped(6.1, 1, 0.1) == 6.2 && Stepped(0.3, -3, 0.1) == 0,
                  "a step leaves no error behind");
    double number = 9;
    for (int i = 0; i < 1000; ++i) {
        number = Stepped(number, 1, 0.1);
    }
    checks.Expect(number == 109, "a thousand steps add up");
    checks.Expect(Stepped(3.14159265358979, -1, 0.1) == 3.04159265358979,
                  "a long number keeps its decimals");
}

} // namespace

void TestNumberDecimals(Checks &checks) {
    TestDecimalsShowing(checks);
    TestRounding(checks);
    TestFixedText(checks);
    TestStepped(checks);
}

} // namespace MacishType::Windows
