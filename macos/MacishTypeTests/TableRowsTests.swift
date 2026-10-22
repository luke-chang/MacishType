import Testing

struct TableRowsTests {
    private func rows(_ table: String) -> [[Substring]] {
        table.tableRows.map { [$0.key, $0.value] }
    }

    @Test func crlfReadsLikeLF() {
        let lf = "# header\n\n一\t一個 一些\n二\t二十\n\n"
        let crlf = lf.replacingOccurrences(of: "\n", with: "\r\n")
        #expect(rows(lf) == [["一", "一個 一些"], ["二", "二十"]])
        #expect(rows(crlf) == rows(lf))
    }

    @Test func onlyTheTrailingCRIsDropped() {
        #expect(rows("k\ta\rb\r\r\n") == [["k", "a\rb\r"]])
    }

    @Test func rowsSplitOnTheFirstTab() {
        #expect(rows("a\tb\tc\nno-tab\n\tempty-key\n") == [["a", "b\tc"], ["", "empty-key"]])
    }

    @Test func aHashFollowedByATabIsARowNotAComment() {
        #expect(rows("# header\n#＠\tcommented\n#\t井字號\n") == [["#", "井字號"]])
    }
}
