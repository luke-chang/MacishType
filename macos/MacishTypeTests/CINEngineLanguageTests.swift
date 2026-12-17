import Foundation
import Testing

private final class StubCINEngine: CINEngine {
    override var engineID: String { "StubCIN" }
}

/// The loaded table's `%intended_language` decides what the engine offers by
/// language.
@MainActor
struct CINEngineLanguageTests {
    private func engine(language: String) throws -> StubCINEngine {
        let url = FileManager.default.temporaryDirectory
            .appendingPathComponent("cin-test-\(UUID().uuidString).cin")
        try Data("%chardef begin\na 一\n%chardef end\n%intended_language \(language)\n".utf8).write(to: url)
        defer { try? FileManager.default.removeItem(at: url) }
        let engine = StubCINEngine()
        engine.replaceTable(try #require(CINTable(contentsOf: url)))
        return engine
    }

    @Test func theTableNamesTheEngineLanguage() throws {
        let traditional = try engine(language: "zh-Hant")
        #expect(traditional.intendedLanguage == "zh-Hant")
        #expect(traditional.supportsSimplifiedConversion)

        let japanese = try engine(language: "ja")
        #expect(japanese.intendedLanguage == "ja")
        #expect(!japanese.supportsSimplifiedConversion)
    }

    /// The test bundle has no plist slot to fall back to.
    @Test func theLanguageGoesWithTheTable() throws {
        let engine = try engine(language: "ja")
        engine.replaceTable(nil)
        #expect(engine.intendedLanguage == nil)
    }
}
