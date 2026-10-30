import Foundation
import Testing

/// The build step delivers code-sorted lines, so every fixture built into a
/// table is pre-sorted by code bytes; the table itself never sorts.
struct ArrayByteTableTests {
    private func makeTable(_ lines: [String]) -> ArrayByteTable {
        ArrayByteTable(bytes: Array(lines.joined(separator: "\n").utf8))
    }

    @Test func emptyInputYieldsNoMatches() {
        let table = ArrayByteTable(bytes: [])
        #expect(table.lookup("a").isEmpty)
    }

    @Test func exactLookupAtBothEndsOfTheEntryArray() {
        let table = makeTable(["a\t一", "ab\t二", "b\t三"])
        #expect(table.lookup("a") == ["一"])   // first entry
        #expect(table.lookup("b") == ["三"])   // last entry
    }

    @Test func missesBelowBetweenAndAboveTheRange() {
        let table = makeTable(["b\t一", "d\t二"])
        #expect(table.lookup("a").isEmpty)  // below the first code
        #expect(table.lookup("c").isEmpty)  // gap between codes
        #expect(table.lookup("e").isEmpty)  // above the last code
    }

    /// Length participates in ordering after shared bytes: a probe that
    /// is a prefix (or an extension) of a stored code must not match.
    @Test func prefixRelationsAreNotExactMatches() {
        let table = makeTable(["ab\t一"])
        #expect(table.lookup("a").isEmpty)
        #expect(table.lookup("abc").isEmpty)
        #expect(table.lookup("ab") == ["一"])
    }

    @Test func duplicateCodesReturnAllValuesInFileOrder() {
        let table = makeTable(["a\t一", "a\t二", "a\t三", "b\t四"])
        #expect(table.lookup("a") == ["一", "二", "三"])
    }

    @Test func parserSkipsNoiseAndHandlesCRLF() {
        let content = "\tv\r\n# comment\r\n\r\nnotab\r\na\t一\r\nb\t\r\nc\t二\tignored"
        let table = ArrayByteTable(bytes: Array(content.utf8))
        #expect(table.lookup("").isEmpty)       // empty code line dropped
        #expect(table.lookup("a") == ["一"])
        #expect(table.lookup("b").isEmpty)      // empty value line dropped
        #expect(table.lookup("c") == ["二"])    // third field ignored
        #expect(table.lookup("notab").isEmpty)  // tabless line dropped
    }

    @Test func lastLineWithoutTrailingNewlineIsParsed() {
        let table = ArrayByteTable(bytes: Array("a\t一\nb\t二".utf8))
        #expect(table.lookup("b") == ["二"])
    }

    @Test func keepingDropsRowsWhoseValueFails() {
        let content = "a\t一\na\t𠀀\nb\t𠀁\nc\t二"
        let table = ArrayByteTable(bytes: Array(content.utf8), keeping: { ["一", "二"].contains($0) })
        #expect(table.lookup("a") == ["一"])
        var codes = [String]()
        table.forEachMatchingCode(where: { _, _ in true }) { code, _ in codes.append(code) }
        #expect(codes == ["a", "c"])
    }

    @Test func rowEnumerationKeepsFileOrder() {
        var rows = [[String]]()
        ArrayByteTable.forEachRow(in: Array("b\t二\na\t一".utf8)) { rows.append([$0, $1]) }
        #expect(rows == [["b", "二"], ["a", "一"]])
    }

    @Test func matchingEnumerationVisitsUniqueCodesInOrder() {
        let table = makeTable(["a\t一", "a\t二", "ab\t三", "b\t四"])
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

    @Test func valueIndexReturnsEveryCodeOfAValueInCodeOrder() {
        let index = ArrayByteTable.ValueIndex(makeTable(["a\t二", "b\t一", "c\t三", "d\t一", "d\t一"]))
        #expect(index.codes(for: "一") == ["b", "d", "d"])
        #expect(index.codes(for: "二") == ["a"])
        #expect(index.codes(for: "四").isEmpty)
    }

    @Test func valueIndexMatchesWholeValuesOnly() {
        let index = ArrayByteTable.ValueIndex(makeTable(["a\t一二", "b\t一"]))
        #expect(index.codes(for: "一") == ["b"])
        #expect(index.codes(for: "一二") == ["a"])
        #expect(index.codes(for: "二").isEmpty)
    }

    /// Values agreeing in their first eight bytes are ordered by the rest.
    @Test func valueIndexOrdersPastTheEightBytePrefix() {
        let index = ArrayByteTable.ValueIndex(makeTable(["a\t一二三五", "b\t一二三四", "c\t一二三五"]))
        #expect(index.codes(for: "一二三四") == ["b"])
        #expect(index.codes(for: "一二三五") == ["a", "c"])
        #expect(index.codes(for: "一二三").isEmpty)
    }

    /// Canonically equivalent spellings are different values.
    @Test func valueIndexMatchesExactCodePoints() {
        let index = ArrayByteTable.ValueIndex(makeTable(["a\t\u{5140}", "b\t\u{FA0C}"]))
        #expect(index.codes(for: "\u{5140}") == ["a"])
        #expect(index.codes(for: "\u{FA0C}") == ["b"])
    }

    @Test func valueIndexOverAnEmptyTable() {
        #expect(ArrayByteTable.ValueIndex(ArrayByteTable(bytes: [])).codes(for: "一").isEmpty)
    }
}
