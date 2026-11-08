#include <string>
#include <vector>

#include "../MacishTypeHost/FontCoverageScan.h"
#include "Checks.h"

namespace MacishType::Windows {

namespace {

// Covered: A B C E, and U+20000-20001. Drawn by the system: A C. Family 0
// supplies B, family 1 the rest.
FontCoverageSnapshot SampleSnapshot() {
    std::vector<uint16_t> owners(c_CodePointCount, c_NoFamily);
    std::vector<bool> drawn(c_CodePointCount);
    for (uint32_t codePoint : {0x41u, 0x42u, 0x43u, 0x45u, 0x20000u, 0x20001u}) {
        owners[codePoint] = 1;
    }
    owners[0x42] = 0;
    drawn[0x41] = true;
    drawn[0x43] = true;
    return MakeFontCoverageSnapshot(owners, drawn, {L"First", L"Second"});
}

void TestCoverage(Checks &checks) {
    FontCoverageSnapshot snapshot = SampleSnapshot();
    checks.Expect(snapshot.codePoints == 6, "counts the covered code points");
    checks.Expect(snapshot.Covers(0x41), "covers what the system draws");
    checks.Expect(snapshot.Covers(0x42), "covers what only a supplement draws");
    checks.Expect(!snapshot.Covers(0x44), "a gap is not covered");
    checks.Expect(snapshot.Covers(0x20001), "covers a supplementary plane");
    checks.Expect(!snapshot.Covers(0x30000), "a plane no font has is not covered");
}

// The bytes jshost's serializeCoveragePlanes takes as they are.
void TestBitmapFormat(Checks &checks) {
    FontCoverageSnapshot snapshot = SampleSnapshot();
    checks.Expect(snapshot.planes.size() == 2, "one bitmap per covered plane");
    checks.Expect(snapshot.planes.at(0).size() == 8192 &&
                      snapshot.planes.at(2).size() == 8192,
                  "a plane's bitmap is 8192 bytes");
    // A is 0x41: byte 8, bit 1, least significant first.
    checks.Expect((snapshot.planes.at(0)[8] & 0x02) != 0, "bits run LSB first");
    checks.Expect((snapshot.planes.at(2)[0] & 0x03) == 0x03,
                  "a plane's bits count from its own start");
}

void TestSupplement(Checks &checks) {
    FontCoverageSnapshot snapshot = SampleSnapshot();
    const FontSupplement &supplement = *snapshot.supplement;
    checks.Expect(supplement.size() == 2, "one entry per supplying family");
    if (supplement.size() != 2) {
        return;
    }
    checks.Expect(supplement[0].family == L"First" &&
                      supplement[0].ranges.size() == 1 &&
                      supplement[0].ranges[0].first == 0x42 &&
                      supplement[0].ranges[0].last == 0x42,
                  "a family supplies only what the system does not draw");
    checks.Expect(supplement[1].family == L"Second" &&
                      supplement[1].ranges.size() == 2 &&
                      supplement[1].ranges[0].first == 0x45 &&
                      supplement[1].ranges[0].last == 0x45 &&
                      supplement[1].ranges[1].first == 0x20000 &&
                      supplement[1].ranges[1].last == 0x20001,
                  "consecutive code points merge into one range");
}

void TestNothingToSupplement(Checks &checks) {
    std::vector<uint16_t> owners(c_CodePointCount, c_NoFamily);
    std::vector<bool> drawn(c_CodePointCount);
    owners[0x41] = 0;
    drawn[0x41] = true;
    // Drawn but not covered stays out: coverage is the union alone.
    drawn[0x42] = true;
    FontCoverageSnapshot snapshot =
        MakeFontCoverageSnapshot(owners, drawn, {L"Only"});
    checks.Expect(snapshot.supplement != nullptr &&
                      snapshot.supplement->empty(),
                  "no supplement when the system draws everything");
    checks.Expect(!snapshot.Covers(0x42), "coverage comes from the fonts alone");
}

void TestSameSupplement(Checks &checks) {
    FontSupplement base = {{L"First", {{0x41, 0x42}}},
                           {L"Second", {{0x50, 0x50}, {0x60, 0x61}}}};
    FontSupplement renamed = base;
    renamed[0].family = L"Other";
    FontSupplement moved = base;
    moved[1].ranges[1].last = 0x62;
    FontSupplement shorter = base;
    shorter.pop_back();
    FontSupplement fewerRanges = base;
    fewerRanges[1].ranges.pop_back();
    FontSupplement reordered = {base[1], base[0]};
    checks.Expect(SameFontSupplement(base, base), "equal supplements match");
    checks.Expect(!SameFontSupplement(base, renamed), "a family name counts");
    checks.Expect(!SameFontSupplement(base, moved), "a range's end counts");
    checks.Expect(!SameFontSupplement(base, shorter), "a missing family counts");
    checks.Expect(!SameFontSupplement(base, fewerRanges), "a missing range counts");
    checks.Expect(!SameFontSupplement(base, reordered), "family order counts");
    checks.Expect(SameFontSupplement({}, {}), "empty supplements match");
}

void TestFailedScanCoversEverything(Checks &checks) {
    FontCoverageSnapshot snapshot;
    checks.Expect(snapshot.Failed(), "a snapshot starts out failed");
    checks.Expect(snapshot.Covers(0x10FFFF),
                  "a failed scan answers that everything is covered");
}

// Against the fonts on this machine; any Windows install has these.
void TestInstalledFonts(Checks &checks) {
    FontCoverageSnapshot snapshot = ScanFontCoverage();
    checks.Expect(!snapshot.Failed(), "the installed fonts can be read");
    checks.Expect(snapshot.Covers('A'), "ASCII is covered");
    checks.Expect(snapshot.Covers(0x4E00), "CJK is covered");
    checks.Expect(!snapshot.Covers(0xD800), "surrogates are not code points");
    if (snapshot.Failed()) {
        return;
    }
    bool supplementInUnion = true;
    bool asciiSupplemented = false;
    for (const FontSupplementFamily &family : *snapshot.supplement) {
        for (const DWRITE_UNICODE_RANGE &range : family.ranges) {
            supplementInUnion = supplementInUnion && snapshot.Covers(range.first) &&
                                snapshot.Covers(range.last);
            asciiSupplemented =
                asciiSupplemented || (range.first <= 'A' && 'A' <= range.last);
        }
    }
    checks.Expect(supplementInUnion, "the supplement stays within the union");
    checks.Expect(!asciiSupplemented, "the system draws ASCII itself");
}

} // namespace

void TestFontCoverageScan(Checks &checks) {
    TestCoverage(checks);
    TestBitmapFormat(checks);
    TestSupplement(checks);
    TestNothingToSupplement(checks);
    TestSameSupplement(checks);
    TestFailedScanCoversEverything(checks);
    TestInstalledFonts(checks);
}

} // namespace MacishType::Windows
