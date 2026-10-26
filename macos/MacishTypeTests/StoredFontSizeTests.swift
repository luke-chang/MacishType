import Foundation
import Testing

private final class StubEngine: InputEngine {
    override var engineID: String { "StubStoredFontSize" }
}

@MainActor
struct StoredFontSizeTests {
    @Test func anOutOfRangeStoredFontSizeFallsBackToTheDefault() {
        let engine = StubEngine()
        let key = InputEngine.composedKey(engineID: engine.engineID, subKey: InputEngine.fontSizeSubKey)
        defer { UserDefaults.standard.removeObject(forKey: key) }
        for stored in [4, 37] {
            UserDefaults.standard.set(stored, forKey: key)
            engine.reloadConfig()
            #expect(engine.candidateWindowFontSize == InputEngine.defaultFontSize)
        }
        UserDefaults.standard.set(24, forKey: key)
        engine.reloadConfig()
        #expect(engine.candidateWindowFontSize == 24)
    }
}
