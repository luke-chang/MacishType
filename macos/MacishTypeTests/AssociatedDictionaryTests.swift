import Testing

struct AssociatedDictionaryTests {
    @Test func phrasesSplitOnSpacesAndControls() {
        let entries = AssociatedDictionary.parse("一\t一個 一些\n二\t二十\t二月\n")
        #expect(entries[ExactString("一")] == ["一個", "一些"])
        #expect(entries[ExactString("二")] == ["二十", "二月"])
    }

    @Test func keysAreTheExactCharacter() {
        let entries = AssociatedDictionary.parse("\u{5140}\t兀立\n\u{FA0C}\t兀者\n")
        #expect(entries.count == 2)
        #expect(entries[ExactString("\u{5140}")] == ["兀立"])
        #expect(entries[ExactString("\u{FA0C}")] == ["兀者"])
    }
}
