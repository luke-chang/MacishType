#pragma once

#include <cstdio>

namespace MacishType::Windows {

struct Checks {
    int failures = 0;

    void Expect(bool ok, const char *what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            ++failures;
        }
    }
};

void TestCapsLockRestore(Checks &checks);
void TestContextMenuRows(Checks &checks);
void TestEngineId(Checks &checks);
void TestEngineNoticePolicy(Checks &checks);
void TestEngineOrder(Checks &checks);
void TestFontCoverageScan(Checks &checks);
void TestFullwidthToggle(Checks &checks);
void TestHostStates(Checks &checks);
void TestJsonReader(Checks &checks);
void TestKeyTap(Checks &checks);
void TestLookupReplies(Checks &checks);
void TestLookupRows(Checks &checks);
void TestNumberDecimals(Checks &checks);
void TestReloadPolicy(Checks &checks);
void TestSettingsEdits(Checks &checks);
void TestTextServiceSettings(Checks &checks);

} // namespace MacishType::Windows
