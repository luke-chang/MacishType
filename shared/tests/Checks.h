#pragma once

#include <cstdio>

struct Checks {
    int failures = 0;

    void expect(bool ok, const char *what) {
        if (!ok) {
            std::fprintf(stderr, "FAIL: %s\n", what);
            ++failures;
        }
    }
};

void testCinTables(Checks &checks);
void testDictionaries(Checks &checks);
void testFullwidth(Checks &checks);
void testGraphemeIndex(Checks &checks);
void testIndexLabels(Checks &checks);
void testKeyEvents(Checks &checks);
void testLanguageTags(Checks &checks);
void testLookupCharacters(Checks &checks);
void testTraditionalToSimplified(Checks &checks);
void testUtf8Validation(Checks &checks);
