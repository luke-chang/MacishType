import Testing

/// `String` and `Character` treat canonically equivalent spellings as equal;
/// `ExactString` keeps every code point sequence its own key.
struct ExactStringTests {
    @Test func canonicallyEquivalentSpellingsStayDistinct() {
        #expect("\u{FA0C}" == "\u{5140}")   // String compares by canonical equivalence
        #expect(ExactString("\u{FA0C}") != ExactString("\u{5140}"))
        #expect(ExactString("e\u{301}") != ExactString("\u{E9}"))
        #expect(ExactString(Character("\u{FA0C}")) == ExactString("\u{FA0C}"))
    }

    @Test func dictionaryKeepsEquivalentKeysApart() {
        var table: [ExactString: Int] = [:]
        table[ExactString("\u{5140}")] = 1
        table[ExactString("\u{FA0C}")] = 2
        #expect(table.count == 2)
        #expect(table[ExactString("\u{5140}")] == 1)
        #expect(table[ExactString("\u{FA0C}")] == 2)
    }
}
