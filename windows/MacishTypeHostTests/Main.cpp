// Unit tests for the host's logic that runs without the system: no pipe,
// no windows, no engines loaded.

#include <cstdio>

#include "Checks.h"

int main() {
    MacishType::Windows::Checks checks;

    MacishType::Windows::TestCapsLockRestore(checks);
    MacishType::Windows::TestContextMenuRows(checks);
    MacishType::Windows::TestEngineId(checks);
    MacishType::Windows::TestEngineNoticePolicy(checks);
    MacishType::Windows::TestEngineOrder(checks);
    MacishType::Windows::TestFontCoverageScan(checks);
    MacishType::Windows::TestFullwidthToggle(checks);
    MacishType::Windows::TestHostStates(checks);
    MacishType::Windows::TestJsonReader(checks);
    MacishType::Windows::TestKeyTap(checks);
    MacishType::Windows::TestLookupReplies(checks);
    MacishType::Windows::TestLookupRows(checks);
    MacishType::Windows::TestNumberDecimals(checks);
    MacishType::Windows::TestReloadPolicy(checks);
    MacishType::Windows::TestSettingsEdits(checks);
    MacishType::Windows::TestTextServiceSettings(checks);

    if (checks.failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", checks.failures);
        return 1;
    }
    std::printf("all checks passed\n");
    return 0;
}
