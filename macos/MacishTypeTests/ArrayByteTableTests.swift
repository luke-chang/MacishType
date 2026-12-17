import Foundation
import Testing

/// The build step delivers code-sorted lines, so every fixture built into a
/// table is pre-sorted by code bytes; the table itself never sorts.
struct ArrayByteTableTests {
    @Test func emptyInputYieldsNoMatches() {
        let table = ArrayByteTable(bytes: [])
        #expect(table.rows.lookup("a").isEmpty)
    }

    @Test func parserSkipsNoiseAndHandlesCRLF() {
        let content = "\tv\r\n# comment\r\n\r\nnotab\r\na\t一\r\nb\t\r\nc\t二\tignored"
        let table = ArrayByteTable(bytes: Array(content.utf8))
        #expect(table.rows.lookup("").isEmpty)       // empty code line dropped
        #expect(table.rows.lookup("a") == ["一"])
        #expect(table.rows.lookup("b").isEmpty)      // empty value line dropped
        #expect(table.rows.lookup("c") == ["二"])    // third field ignored
        #expect(table.rows.lookup("notab").isEmpty)  // tabless line dropped
    }

    @Test func lastLineWithoutTrailingNewlineIsParsed() {
        let table = ArrayByteTable(bytes: Array("a\t一\nb\t二".utf8))
        #expect(table.rows.lookup("b") == ["二"])
    }

    @Test func keepingDropsRowsWhoseValueFails() {
        let content = "a\t一\na\t𠀀\nb\t𠀁\nc\t二"
        let table = ArrayByteTable(bytes: Array(content.utf8), keeping: { ["一", "二"].contains($0) })
        #expect(table.rows.lookup("a") == ["一"])
        var codes = [String]()
        table.rows.forEachMatchingCode(where: { _, _ in true }) { code, _ in codes.append(code) }
        #expect(codes == ["a", "c"])
    }

    @Test func rowEnumerationKeepsFileOrder() {
        var rows = [[String]]()
        ArrayByteTable.forEachRow(in: Array("b\t二\na\t一".utf8)) { rows.append([$0, $1]) }
        #expect(rows == [["b", "二"], ["a", "一"]])
    }
}
