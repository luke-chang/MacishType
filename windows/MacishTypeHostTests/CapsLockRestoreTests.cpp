#include <optional>

#include "../MacishTypeTip/CapsLockRestore.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

using Key = CapsLockRestore::Key;

bool Is(const std::optional<CapsLockRestore::Plan> &plan, Key key, bool on) {
    return plan && plan->key == key && plan->on == on;
}

// Ours, toggling the thread's key state back or leaving it.
bool Ours(const CapsLockRestore::Verdict &verdict, bool toggleBack) {
    return verdict.ours && verdict.toggleBack == toggleBack;
}

void TestUndo(Checks &checks) {
    CapsLockRestore restore;
    restore.Pressed(true, true);
    checks.Expect(Is(restore.Undo(true, false), Key::CapsLock, false),
                  "Caps Lock turns it back off");
    checks.Expect(!restore.Undo(false, false),
                  "nothing to undo once it is back");
    restore.Pressed(false, true);
    checks.Expect(Is(restore.Undo(false, false), Key::CapsLock, true),
                  "and back on");
    restore.Pressed(true, true);
    checks.Expect(Is(restore.Undo(true, true), Key::Shift, false),
                  "where Shift turns it off, Shift does");
}

void TestScanCodes(Checks &checks) {
    CapsLockRestore restore;
    auto hear = [&restore](bool down, bool scanCode, uint64_t now) {
        return restore.Hear(Key::CapsLock, down, scanCode, now);
    };
    checks.Expect(!hear(true, false, 0).ours,
                  "nothing is ours before anything is sent");

    restore.Pressed(true, true);
    restore.Sent({Key::CapsLock, false}, 100);
    checks.Expect(!hear(false, true, 100).ours,
                  "the other phase of the user's release is the user's");
    checks.Expect(!restore.Hear(Key::Shift, true, false, 101).ours,
                  "another key is not ours");
    checks.Expect(Ours(hear(true, false, 101), false) &&
                      Ours(hear(true, false, 101), false),
                  "the sent press is ours in both phases, the state left");
    checks.Expect(Ours(hear(false, false, 102), true),
                  "its release toggles the key state back");
    checks.Expect(Ours(hear(false, false, 102), false),
                  "once: the other phase of the release leaves it");
    checks.Expect(!hear(true, true, 500).ours,
                  "the user's next press is the user's");
    checks.Expect(!hear(true, false, 600).ours && !hear(false, false, 600).ours,
                  "a later press with no scan code is someone else's");
}

void TestNoScanCodes(Checks &checks) {
    CapsLockRestore restore;
    auto hear = [&restore](bool down, uint64_t now) {
        return restore.Hear(Key::CapsLock, down, false, now);
    };
    restore.Pressed(false, false);
    restore.Sent({Key::CapsLock, true}, 0);
    checks.Expect(!hear(false, 1).ours,
                  "WPF: the other phase of the user's release is the user's");
    checks.Expect(hear(true, 2).ours && hear(true, 2).ours,
                  "WPF: the next press is ours in both phases");
    checks.Expect(Ours(hear(false, 3), true) && Ours(hear(false, 3), false),
                  "WPF: so is its release, toggling back once");
    checks.Expect(!hear(true, 800).ours && !hear(false, 900).ours,
                  "WPF: the user's next press and release are the user's");
}

void TestOverlap(Checks &checks) {
    CapsLockRestore restore;
    auto hear = [&restore](bool down, uint64_t now) {
        return restore.Hear(Key::CapsLock, down, false, now);
    };
    restore.Pressed(true, true);
    checks.Expect(restore.MaySend(0), "a first pair may go out");
    restore.Sent({Key::CapsLock, false}, 0);
    checks.Expect(restore.MaySend(1),
                  "so may a second before the first is back");
    restore.Sent({Key::CapsLock, true}, 1);
    checks.Expect(!restore.MaySend(2), "but no third");
    checks.Expect(hear(true, 3).ours && Ours(hear(false, 4), true),
                  "the first pair comes back first");
    checks.Expect(Ours(hear(false, 4), false),
                  "the other phase of its release is still the first's");
    checks.Expect(hear(true, 5).ours && Ours(hear(false, 6), true),
                  "then the second");
    checks.Expect(restore.MaySend(7), "with both back there is room again");
}

void TestShiftAndExpiry(Checks &checks) {
    CapsLockRestore restore;
    restore.Pressed(true, true);
    restore.Sent({Key::Shift, false}, 0);
    checks.Expect(!restore.Hear(Key::CapsLock, true, false, 1).ours,
                  "with Shift sent, Caps Lock is not ours");
    checks.Expect(restore.Hear(Key::Shift, true, false, 1).ours &&
                      Ours(restore.Hear(Key::Shift, false, false, 2), false),
                  "the sent Shift is ours and leaves the key state as set");

    restore.Sent({Key::CapsLock, false}, 10000);
    checks.Expect(!restore.Hear(Key::CapsLock, true, false, 12500).ours,
                  "a pair unseen for long is taken as lost");
    checks.Expect(restore.MaySend(12500), "and leaves room");
}

} // namespace

void TestCapsLockRestore(Checks &checks) {
    TestUndo(checks);
    TestScanCodes(checks);
    TestNoScanCodes(checks);
    TestOverlap(checks);
    TestShiftAndExpiry(checks);
}

} // namespace MacishType::Windows
