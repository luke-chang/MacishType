import Testing

struct AssociatedDictionaryTests {
    @Test func phrasesSplitOnSpacesAndControls() {
        let entries = AssociatedDictionary.parse("一\t一個 一些\n二\t二十\t二月\n")
        #expect(entries["一"] == ["一個", "一些"])
        #expect(entries["二"] == ["二十", "二月"])
    }
}
