#include <optional>

#include "../MacishTypeTip/KeyTap.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

// Autorepeat every 33 ms from `start` until before `end`; WPF leaves the
// repeat flag clear.
void Repeat(KeyTap &tap, uint64_t start, uint64_t end, bool flagged) {
    for (uint64_t at = start; at < end; at += 33) {
        tap.Press(flagged, at);
    }
}

void TestTaps(Checks &checks) {
    KeyTap tap;
    checks.Expect(tap.Press(false, 0) && tap.Armed(),
                  "a fresh press starts a tap");
    checks.Expect(tap.Lift(60) == std::optional<uint64_t>(60),
                  "its release reports how long it was held");
    checks.Expect(!tap.Armed() && !tap.Down() && !tap.Lift(80),
                  "a release ends the press");

    tap.Press(false, 1000);
    Repeat(tap, 1500, 3000, true);
    checks.Expect(tap.Lift(3000) == std::optional<uint64_t>(2000),
                  "flagged repeats do not restart the hold");
    tap.Press(false, 5000);
    Repeat(tap, 5500, 7000, false);
    checks.Expect(tap.Lift(7000) == std::optional<uint64_t>(2000),
                  "unflagged repeats (WPF) do not either");

    checks.Expect(!tap.Press(true, 9000) && !tap.Lift(9060),
                  "a key already down when first heard starts nothing");
}

void TestInterruptions(Checks &checks) {
    KeyTap tap;
    checks.Expect(!tap.Interrupt(), "with no tap under way nothing spoils");
    tap.Press(false, 0);
    checks.Expect(tap.Interrupt() && !tap.Armed() && tap.Down(),
                  "an interruption spoils a tap under way, the key still down");
    checks.Expect(!tap.Lift(100), "a spoiled press releases as no tap");

    tap.Press(false, 1000);
    tap.Interrupt();
    Repeat(tap, 1500, 1800, false);
    checks.Expect(!tap.Lift(1800),
                  "repeats after an interruption start no new tap");

    tap.Press(false, 3000);
    tap.Interrupt();
    // Its release never arrives.
    checks.Expect(tap.Press(false, 5000) && tap.Lift(5060),
                  "a press long after a lost release is a new one");

    tap.Reset(true, 7000);
    Repeat(tap, 7033, 7300, false);
    checks.Expect(!tap.Lift(7300),
                  "a key down across a reset starts no tap with its repeats");
    tap.Press(false, 8000);
    tap.Reset(false, 8040);
    checks.Expect(!tap.Lift(8060) && tap.Press(false, 8100),
                  "a reset with the key up starts clean");
    tap.Lift(8160);
}

} // namespace

void TestKeyTap(Checks &checks) {
    TestTaps(checks);
    TestInterruptions(checks);
}

} // namespace MacishType::Windows
