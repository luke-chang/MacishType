import AppKit
import Carbon.HIToolbox
import Testing

/// A built-in engine's typing is tested by its `index.test.mjs` in `engines/`.
@MainActor
struct BuiltInJavaScriptEngineTests {
    /// The test bundle stages no engine, so this load always fails.
    @Test func aFailedLoadSaysSoOnAPrintingKey() {
        let engine = BuiltInJavaScriptEngine(engineID: "array30")
        engine.load()
        defer { engine.unload() }
        #expect(!engine.isModuleLoaded)

        let context = engine.createContext()
        let key = KeyEventInput(
            keyCode: UInt16(kVK_ANSI_A), characters: "a", charactersIgnoringModifiers: "a",
            modifiers: [], isRepeat: false)
        let result = engine.handleKey(
            context: context, keyEvent: key, candidateWindow: hiddenCandidateWindow)
        #expect(result.isHandled)
        #expect(markedText(result.actions)?.text == JavaScriptEngine.loadFailedMessage)
    }
}
