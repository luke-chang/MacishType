import Testing

struct ByteRangeTableTests {
    /// Rows in the order given, or sorted by the table's own sort.
    private func makeTable(_ rows: [(code: String, value: String)], sorted: Bool = false) -> ByteRangeTable {
        var buf: [UInt8] = []
        var entries = rows.map { row in
            let start = buf.count
            buf += row.code.utf8
            let middle = buf.count
            buf += row.value.utf8
            return ByteRangeTable.Entry(code: start ..< middle, value: middle ..< buf.count)
        }
        if sorted {
            buf.withUnsafeBufferPointer { ByteRangeTable.sortByCode(&entries, in: $0) }
        }
        return ByteRangeTable(buf: buf, entries: entries)
    }

    @Test func sortingOrdersByCodeAndKeepsFileOrderWithinOne() {
        let table = makeTable(
            [("b", "一"), ("ab", "二"), ("a", "三"), ("ab", "四"), ("\u{E9}", "五"), ("B", "六")], sorted: true)
        var visited = [(String, [String])]()
        table.forEachMatchingCode(where: { _, _ in true }) { visited.append(($0, $1)) }
        #expect(visited.map(\.0) == ["B", "a", "ab", "b", "\u{E9}"])
        #expect(visited.map(\.1) == [["六"], ["三"], ["二", "四"], ["一"], ["五"]])
    }

    // MARK: Lookup

    @Test func anEmptyTableMatchesNothing() {
        let table = makeTable([])
        #expect(table.lookup("a").isEmpty)
        #expect(!table.hasCode(extendedBy: Array("a".utf8)))
        #expect(ByteRangeTable.ValueIndex(table).codes(for: "一").isEmpty)
    }

    @Test func exactLookupAtBothEndsOfTheEntryArray() {
        let table = makeTable([("a", "一"), ("ab", "二"), ("b", "三")])
        #expect(table.lookup("a") == ["一"])   // first entry
        #expect(table.lookup("b") == ["三"])   // last entry
    }

    @Test func missesBelowBetweenAndAboveTheRange() {
        let table = makeTable([("b", "一"), ("d", "二")])
        #expect(table.lookup("a").isEmpty)  // below the first code
        #expect(table.lookup("c").isEmpty)  // gap between codes
        #expect(table.lookup("e").isEmpty)  // above the last code
    }

    /// Length participates in ordering after shared bytes: a probe that
    /// is a prefix (or an extension) of a stored code must not match.
    @Test func prefixRelationsAreNotExactMatches() {
        let table = makeTable([("ab", "一")])
        #expect(table.lookup("a").isEmpty)
        #expect(table.lookup("abc").isEmpty)
        #expect(table.lookup("ab") == ["一"])
    }

    @Test func duplicateCodesReturnAllValuesInFileOrder() {
        let table = makeTable([("a", "一"), ("a", "二"), ("a", "三"), ("b", "四")])
        #expect(table.lookup("a") == ["一", "二", "三"])
    }

    @Test func aCodeIsExtendedByTheByteAfterIt() {
        let table = makeTable([("a", "一"), ("ab", "二"), ("acd", "三"), ("b", "四")])
        #expect(table.hasCode(extendedBy: Array("b".utf8)))    // a, ab
        #expect(table.hasCode(extendedBy: Array("xc".utf8)))   // a, acd
        #expect(!table.hasCode(extendedBy: Array("d".utf8)))   // ac is no code
        #expect(!table.hasCode(extendedBy: []))
    }

    @Test func valuesAreVisitedRowByRow() {
        var values = [String]()
        makeTable([("a", "一"), ("a", "二"), ("b", "一")]).forEachValue { values.append($0) }
        #expect(values == ["一", "二", "一"])
    }

    @Test func matchingEnumerationVisitsUniqueCodesInOrder() {
        let table = makeTable([("a", "一"), ("a", "二"), ("ab", "三"), ("b", "四")])
        var visited = [(String, [String])]()
        table.forEachMatchingCode(where: { _, range in range.count == 1 }) {
            visited.append(($0, $1))
        }
        #expect(visited.count == 2)
        #expect(visited[0].0 == "a")
        #expect(visited[0].1 == ["一", "二"])
        #expect(visited[1].0 == "b")
        #expect(visited[1].1 == ["四"])
    }

    // MARK: Value index

    @Test func valueIndexReturnsEveryCodeOfAValueInCodeOrder() {
        let index = ByteRangeTable.ValueIndex(
            makeTable([("a", "二"), ("b", "一"), ("c", "三"), ("d", "一"), ("d", "一")]))
        #expect(index.codes(for: "一") == ["b", "d", "d"])
        #expect(index.codes(for: "二") == ["a"])
        #expect(index.codes(for: "四").isEmpty)
        #expect(index.codes(for: "").isEmpty)
    }

    @Test func valueIndexMatchesWholeValuesOnly() {
        let index = ByteRangeTable.ValueIndex(makeTable([("a", "一二"), ("b", "一")]))
        #expect(index.codes(for: "一") == ["b"])
        #expect(index.codes(for: "一二") == ["a"])
        #expect(index.codes(for: "二").isEmpty)
    }

    /// Values agreeing in their first eight bytes are ordered by the rest.
    @Test func valueIndexOrdersPastTheEightBytePrefix() {
        let index = ByteRangeTable.ValueIndex(
            makeTable([("a", "一二三五"), ("b", "一二三四"), ("c", "一二三五")]))
        #expect(index.codes(for: "一二三四") == ["b"])
        #expect(index.codes(for: "一二三五") == ["a", "c"])
        #expect(index.codes(for: "一二三").isEmpty)
    }

    /// Canonically equivalent spellings are different values.
    @Test func valueIndexMatchesExactCodePoints() {
        let index = ByteRangeTable.ValueIndex(makeTable([("a", "\u{5140}"), ("b", "\u{FA0C}")]))
        #expect(index.codes(for: "\u{5140}") == ["a"])
        #expect(index.codes(for: "\u{FA0C}") == ["b"])
    }
}
