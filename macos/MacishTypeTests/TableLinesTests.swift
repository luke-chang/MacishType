import Testing

struct TableLinesTests {
    @Test func crlfReadsLikeLF() {
        let lf = "# header\n一\t一個 一些\n二\t二十\n"
        let crlf = lf.replacingOccurrences(of: "\n", with: "\r\n")
        #expect(crlf.tableLines == lf.tableLines)
        #expect(lf.tableLines == ["# header", "一\t一個 一些", "二\t二十"])
    }

    @Test func blankLinesAreOmitted() {
        #expect("a\n\n\r\nb\r\n\r\n".tableLines == ["a", "b"])
    }

    @Test func onlyTheTrailingCRIsDropped() {
        #expect("a\rb\r\r\n".tableLines == ["a\rb\r"])
    }

    @Test func rowsSplitOnTheFirstTab() {
        let rows = "a\tb\tc\nno-tab\n\tempty-key\n".tableRows
        #expect(rows.map { [$0.key, $0.value] } == [["a", "b\tc"], ["", "empty-key"]])
    }

    @Test func aHashFollowedByATabIsARowNotAComment() {
        let rows = "# header\n#＠\tcommented\n#\t井字號\n".tableRows
        #expect(rows.map { [$0.key, $0.value] } == [["#", "井字號"]])
    }

    @Test func associatedPhrasesSplitOnSpacesAndControls() {
        let entries = AssociatedDictionary.parse(
            "# header\r\n一\t一個 一些\r\n二\t二十\t二月\r\n")
        #expect(entries["一"] == ["一個", "一些"])
        #expect(entries["二"] == ["二十", "二月"])
    }
}
