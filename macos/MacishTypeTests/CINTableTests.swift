import Foundation
import Testing

struct CINTableTests {
    private func write(_ content: String) throws -> URL {
        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent("cin-test-\(UUID().uuidString).cin")
        try content.write(to: url, atomically: true, encoding: .utf8)
        return url
    }

    private func makeTable(_ content: String) throws -> CINTable {
        let url = try write(content)
        defer { try? FileManager.default.removeItem(at: url) }
        return try #require(CINTable(contentsOf: url))
    }

    // MARK: Directive matrix

    @Test func directivesPopulateTableMetadata() throws {
        let table = try makeTable("""
            # leading comment
            %ename Alpha
            %cname 甲表
            %selkey asdf
            %endkey ;'
            %keyname begin
            a 日
            b 月
            %keyname end
            %chardef begin
            a 一
            ab 二
            %chardef end
            """)
        #expect(table.ename == "Alpha")
        #expect(table.cname == "甲表")
        #expect(table.selkey == "asdf")
        #expect(table.indexLabels == "asdf")
        #expect(table.pageSize == 4)
        #expect(table.isEndKey(";") && table.isEndKey("'"))
        #expect(!table.isEndKey("a"))
        #expect(table.rootDisplay("ab") == "日月")
        #expect(table.rootDisplay("ax") == "日x")  // unmapped key falls back raw
        #expect(table.maxCodeLength == 2)
        #expect(table.isCodeKey("a") && table.isCodeKey("b"))
        #expect(!table.isCodeKey("z"))
    }

    @Test func selkeyDefaultsWhenAbsent() throws {
        let table = try makeTable("%chardef begin\na 一\n%chardef end")
        #expect(table.selkey == "123456789")
        #expect(table.pageSize == 9)
    }

    /// Leading code characters are tracked separately from the full input
    /// alphabet: tone-style digits at the code tail are code keys but can
    /// never begin a composition.
    @Test func leadingCodeKeysTrackOnlyCodeHeads() throws {
        let table = try makeTable("""
            %chardef begin
            fan1 分
            fan2 焚
            Ba 八
            %chardef end
            """)
        #expect(table.leadingCodeKeys == ["f", "b"])  // "Ba" normalized to lowercase
        #expect(table.isCodeKey("1") && table.isCodeKey("2"))
    }

    /// Directives are only honored between sections; the same tokens
    /// inside a chardef block are noise, not entries or settings.
    @Test func directivesInsideChardefAreIgnored() throws {
        let table = try makeTable("""
            %chardef begin
            %selkey asdf
            a 一
            %chardef end
            """)
        #expect(table.selkey == "123456789")
        #expect(table.lookup("%selkey").isEmpty)
    }

    @Test func unknownDirectivesAreIgnored() throws {
        let table = try makeTable("""
            %gen_inp
            %space_style 4
            %chardef begin
            a 一
            %chardef end
            """)
        #expect(table.lookup("a") == ["一"])
    }

    @Test func caseFoldsUnlessKeepKeyCase() throws {
        let folded = try makeTable("%chardef begin\nAB 一\n%chardef end")
        #expect(!folded.keepKeyCase)
        #expect(folded.lookup("ab") == ["一"])
        #expect(folded.lookup("AB") == ["一"])  // input normalized too

        let kept = try makeTable("%keep_key_case\n%chardef begin\nAb 一\nab 二\n%chardef end")
        #expect(kept.keepKeyCase)
        #expect(kept.lookup("Ab") == ["一"])
        #expect(kept.lookup("ab") == ["二"])
    }

    @Test func multilingualEnameResolvesToTraditionalChinese() throws {
        let table = try makeTable("%ename Alpha:en;甲:zh;\n%chardef begin\na 一\n%chardef end")
        #expect(table.ename == "甲")
    }

    @Test func duplicateCodesKeepFileOrder() throws {
        let table = try makeTable("%chardef begin\naa 一\naa 二\nab 三\n%chardef end")
        #expect(table.lookup("aa") == ["一", "二"])
        #expect(table.lookup("ac").isEmpty)
    }

    @Test func representativeMarkerIsStripped() throws {
        let table = try makeTable("%chardef begin\naa *一\n%chardef end")
        #expect(table.lookup("aa") == ["一"])
    }

    @Test func fullWidthSpaceSurvivesAsCandidate() throws {
        let table = try makeTable("%chardef begin\nsp \u{3000}\n%chardef end")
        #expect(table.lookup("sp") == ["\u{3000}"])
    }

    @Test func tableWithoutChardefFailsInit() throws {
        let url = try write("%ename Alpha\n%keyname begin\na 日\n%keyname end\n")
        defer { try? FileManager.default.removeItem(at: url) }
        #expect(CINTable(contentsOf: url) == nil)
    }

    @Test func missingFileFailsInit() {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent("cin-test-\(UUID().uuidString).cin")
        #expect(CINTable(contentsOf: url) == nil)
    }

    // MARK: Line endings

    @Test func crlfParsesIdenticallyToLF() throws {
        let lines = [
            "%ename Alpha", "%selkey asdf",
            "%chardef begin", "a 一", "ab 二", "%chardef end",
        ]
        let lf = try makeTable(lines.joined(separator: "\n"))
        let crlf = try makeTable(lines.joined(separator: "\r\n"))
        #expect(crlf.ename == lf.ename)
        #expect(crlf.selkey == lf.selkey)
        #expect(crlf.lookup("a") == lf.lookup("a"))
        #expect(crlf.lookup("ab") == lf.lookup("ab"))
        #expect(crlf.maxCodeLength == lf.maxCodeLength)
    }

    // MARK: Previewability

    @Test func extensionViaNonSelkeyStaysPreviewable() throws {
        let table = try makeTable("%chardef begin\na 一\nab 二\n%chardef end")
        #expect(table.isPreviewable)
    }

    @Test func selkeyExtensionOfACompleteCodeBreaksPreview() throws {
        let table = try makeTable("%chardef begin\na 一\na1 二\n%chardef end")
        #expect(!table.isPreviewable)
    }

    /// The ambiguous continuation only needs the selkey char as a code
    /// prefix, not a complete code.
    @Test func selkeyPrefixExtensionAlsoBreaksPreview() throws {
        let table = try makeTable("%chardef begin\na 一\na12 二\n%chardef end")
        #expect(!table.isPreviewable)
    }

    /// Same codes, opposite verdicts — only the selkey decides.
    @Test func previewabilityFollowsTheSelkey() throws {
        let chardef = "%chardef begin\na 一\nax 二\n%chardef end"
        let ambiguous = try makeTable("%selkey xyz\n" + chardef)
        #expect(!ambiguous.isPreviewable)
        let safe = try makeTable("%selkey 123\n" + chardef)
        #expect(safe.isPreviewable)
    }

    // MARK: Value index

    private func valueIndex(_ chardef: String) throws -> CINTable.ValueIndex {
        CINTable.ValueIndex(try makeTable("%chardef begin\n\(chardef)\n%chardef end"))
    }

    @Test func valueIndexReturnsEveryCodeOfAValueInCodeOrder() throws {
        let index = try valueIndex("d 一\na 二\nb 一\nc 三\nd 一")
        #expect(index.codes(for: "一") == ["b", "d", "d"])
        #expect(index.codes(for: "二") == ["a"])
        #expect(index.codes(for: "四").isEmpty)
    }

    @Test func valueIndexMatchesWholeValuesOnly() throws {
        let index = try valueIndex("a 一二\nb 一")
        #expect(index.codes(for: "一") == ["b"])
        #expect(index.codes(for: "一二") == ["a"])
        #expect(index.codes(for: "二").isEmpty)
    }

    /// Values agreeing in their first eight bytes are ordered by the rest.
    @Test func valueIndexOrdersPastTheEightBytePrefix() throws {
        let index = try valueIndex("a 一二三五\nb 一二三四\nc 一二三五")
        #expect(index.codes(for: "一二三四") == ["b"])
        #expect(index.codes(for: "一二三五") == ["a", "c"])
        #expect(index.codes(for: "一二三").isEmpty)
    }

    /// Canonically equivalent spellings are different values.
    @Test func valueIndexMatchesExactCodePoints() throws {
        let index = try valueIndex("a \u{5140}\nb \u{FA0C}")
        #expect(index.codes(for: "\u{5140}") == ["a"])
        #expect(index.codes(for: "\u{FA0C}") == ["b"])
    }

    /// Codes come back as the table stores them: case-folded, marker stripped.
    @Test func valueIndexReturnsNormalizedCodes() throws {
        let index = try valueIndex("AB *一")
        #expect(index.codes(for: "一") == ["ab"])
    }
}
